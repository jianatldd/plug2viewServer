/* HTTPS for camd. The poll loop owns each connection until a download or
 * control proxy forks and takes over its established session in blocking mode. */
#include "tls.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "mbedtls/asn1.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/ssl.h"
#include "mbedtls/ssl_cache.h"
#include "psa/crypto.h"

struct tls_config {
    unsigned refs;
    mbedtls_ssl_config server;
    mbedtls_x509_crt chain;
    mbedtls_pk_context key;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context rng;
    mbedtls_ssl_cache_context cache;
};
static struct tls_config *active;

static void config_release(struct tls_config *c) {
    if (!c || --c->refs) return;
    mbedtls_ssl_config_free(&c->server);
    mbedtls_ssl_cache_free(&c->cache);
    mbedtls_x509_crt_free(&c->chain);
    mbedtls_pk_free(&c->key);
    mbedtls_ctr_drbg_free(&c->rng);
    mbedtls_entropy_free(&c->entropy);
    free(c);
}

static unsigned char *read_der(const char *path, size_t *len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    off_t size = lseek(fd, 0, SEEK_END);
    unsigned char *data = NULL;
    if (size > 0 && size <= 65536 && lseek(fd, 0, SEEK_SET) == 0) {
        data = malloc(size);
        size_t pos = 0;
        while (data && pos < (size_t)size) {
            ssize_t n = read(fd, data + pos, size - pos);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) { mbedtls_platform_zeroize(data, size); free(data); data = NULL; break; }
            pos += n;
        }
        *len = size;
    }
    close(fd);
    return data;
}

/* The install and renewal tools store up to five concatenated DER certificates. */
static int load_identity(struct tls_config *c, const char *cert_path, const char *key_path) {
    size_t len = 0;
    unsigned char *data = read_der(key_path, &len);
    if (!data) return -1;
    int ret = mbedtls_pk_parse_key(&c->key, data, len, NULL, 0, mbedtls_ctr_drbg_random, &c->rng);
    mbedtls_platform_zeroize(data, len);
    free(data);
    if (ret) return ret;
    if (!mbedtls_pk_can_do(&c->key, MBEDTLS_PK_ECDSA) ||
        mbedtls_ecp_keypair_get_group_id(mbedtls_pk_ec(c->key)) != MBEDTLS_ECP_DP_SECP256R1) return -1;
    data = read_der(cert_path, &len);
    if (!data) return -1;
    unsigned char *pos = data, *end = data + len;
    unsigned count = 0;
    while (pos < end) {
        unsigned char *start = pos;
        size_t content;
        ret = mbedtls_asn1_get_tag(&pos, end, &content, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE);
        if (ret || ++count > 5) { ret = -1; break; }
        pos += content;
        ret = mbedtls_x509_crt_parse_der(&c->chain, start, pos - start);
        if (ret) break;
    }
    free(data);
    if (ret) return ret;
    return mbedtls_pk_check_pair(&c->chain.pk, &c->key, mbedtls_ctr_drbg_random, &c->rng);
}

int tls_init(const char *cert_path, const char *key_path) {
    if (psa_crypto_init() != PSA_SUCCESS) return -1;
    struct tls_config *c = calloc(1, sizeof *c);
    if (!c) return -1;
    c->refs = 1;
    mbedtls_ssl_config_init(&c->server);
    mbedtls_x509_crt_init(&c->chain);
    mbedtls_pk_init(&c->key);
    mbedtls_entropy_init(&c->entropy);
    mbedtls_ctr_drbg_init(&c->rng);
    mbedtls_ssl_cache_init(&c->cache);
    int ret = mbedtls_ctr_drbg_seed(&c->rng, mbedtls_entropy_func, &c->entropy,
                                    (const unsigned char *)"camd-https", 10);
    if (!ret) ret = load_identity(c, cert_path, key_path);
    if (!ret) ret = mbedtls_ssl_config_defaults(&c->server, MBEDTLS_SSL_IS_SERVER,
                                                MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (!ret) ret = mbedtls_ssl_conf_own_cert(&c->server, &c->chain, &c->key);
    if (ret) {
        fprintf(stderr, "tls: HTTPS configuration failed (-0x%x)\n", -ret);
        config_release(c);
        return -1;
    }
    mbedtls_ssl_conf_rng(&c->server, mbedtls_ctr_drbg_random, &c->rng);
    mbedtls_ssl_conf_authmode(&c->server, MBEDTLS_SSL_VERIFY_NONE); /* HTTP authenticates viewers. */
    mbedtls_ssl_conf_min_tls_version(&c->server, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&c->server, MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_cache_set_max_entries(&c->cache, 16);
    mbedtls_ssl_conf_session_cache(&c->server, &c->cache, mbedtls_ssl_cache_get, mbedtls_ssl_cache_set);
    struct tls_config *old = active;
    active = c;
    config_release(old);
    return 0;
}

int tls_ready(void) { return active != NULL; }

struct tlsconn {
    mbedtls_ssl_context ssl;
    struct tls_config *config;
    int fd, ready, closing, flushed, wait;
    /* Mbed TLS requires identical write arguments on retry. Live video buffers
     * can be recycled between poll events, so own the outstanding plaintext. */
    unsigned char pending[4096];
    size_t offset, length;
};

static int socket_send(void *ctx, const unsigned char *data, size_t len) {
    int fd = *(int *)ctx;
    ssize_t r;
    do { r = write(fd, data, len); } while (r < 0 && errno == EINTR);
    if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return MBEDTLS_ERR_SSL_WANT_WRITE;
    return r > 0 ? (int)r : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

static int socket_recv(void *ctx, unsigned char *data, size_t len) {
    int fd = *(int *)ctx;
    ssize_t r;
    do { r = read(fd, data, len); } while (r < 0 && errno == EINTR);
    if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return MBEDTLS_ERR_SSL_WANT_READ;
    return r >= 0 ? (int)r : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

struct tlsconn *tls_accept(int fd) {
    if (!active) return NULL;
    struct tlsconn *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    mbedtls_ssl_init(&t->ssl);
    if (mbedtls_ssl_setup(&t->ssl, &active->server)) { tls_free(t); return NULL; }
    t->fd = fd;
    t->config = active;
    active->refs++;
    t->wait = POLLIN;
    mbedtls_ssl_set_bio(&t->ssl, &t->fd, socket_send, socket_recv, NULL);
    return t;
}

void tls_free(struct tlsconn *t) {
    if (!t) return;
    mbedtls_ssl_free(&t->ssl);
    config_release(t->config);
    free(t);
}

static int wait_for_io(struct tlsconn *t, int ret) {
    if (ret == MBEDTLS_ERR_SSL_WANT_READ) t->wait = POLLIN;
    else if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) t->wait = POLLOUT;
    else return -1;
    return 0;
}

int tls_pump(struct tlsconn *t, int can_read, int can_write) {
    if ((t->wait == POLLIN && !can_read) || (t->wait == POLLOUT && !can_write)) return 0;
    t->wait = 0;
    if (!t->ready) {
        int ret = mbedtls_ssl_handshake(&t->ssl);
        if (ret) return wait_for_io(t, ret);
        t->ready = 1;
    }
    while (t->offset < t->length) {
        int ret = mbedtls_ssl_write(&t->ssl, t->pending + t->offset, t->length - t->offset);
        if (ret <= 0) return wait_for_io(t, ret);
        t->offset += ret;
    }
    t->offset = t->length = 0;
    if (t->closing && !t->flushed) {
        int ret = mbedtls_ssl_close_notify(&t->ssl);
        if (ret) return wait_for_io(t, ret);
        t->flushed = 1;
    }
    return 0;
}

int tls_want_events(struct tlsconn *t) { return t->wait; }
int tls_has_input(struct tlsconn *t) { return t->ready && mbedtls_ssl_check_pending(&t->ssl); }
void tls_close(struct tlsconn *t) { t->closing = 1; }
int tls_flushed(struct tlsconn *t) { return t->flushed; }

int tls_recv(struct tlsconn *t, void *buf, size_t n) {
    if (!t->ready) return 0;
    int ret = mbedtls_ssl_read(&t->ssl, buf, n);
    return ret > 0 ? ret : wait_for_io(t, ret);
}

int tls_send(struct tlsconn *t, const void *buf, size_t n) {
    if (!t->ready || t->length || !n) return 0;
    if (n > sizeof t->pending) n = sizeof t->pending;
    memcpy(t->pending, buf, n);
    t->length = n;
    return tls_pump(t, 0, 1) < 0 ? -1 : (int)n;
}

/* Forked children switch their socket to blocking I/O after the request is read. */
int tls_blocking_write(struct tlsconn *t, const void *buf, size_t n) {
    const unsigned char *p = buf;
    while (n) {
        int ret = mbedtls_ssl_write(&t->ssl, p, n);
        if (ret <= 0) return -1;
        p += ret;
        n -= ret;
    }
    return 0;
}
int tls_blocking_read(struct tlsconn *t, void *buf, size_t n) { return mbedtls_ssl_read(&t->ssl, buf, n); }
void tls_blocking_finish(struct tlsconn *t) { mbedtls_ssl_close_notify(&t->ssl); }
