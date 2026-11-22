/* TLS layer for camd. See tls.c. */
#ifndef CAMD_TLS_H
#define CAMD_TLS_H
#include <stddef.h>

struct tlsconn;

int  tls_init(const char *cert_der_path, const char *key_der_path);   /* 0 on success */
int  tls_ready(void);
struct tlsconn *tls_accept(int fd);                                   /* new server-side session on an accepted socket */
void tls_free(struct tlsconn *t);
int  tls_pump(struct tlsconn *t, int can_read, int can_write);        /* -1 when finished */
int  tls_want_events(struct tlsconn *t);                              /* POLLIN/POLLOUT the engine needs */
int  tls_has_input(struct tlsconn *t);                                /* decrypted bytes already buffered */
int  tls_recv(struct tlsconn *t, void *buf, size_t n);                /* plaintext in, 0 = none yet */
int  tls_send(struct tlsconn *t, const void *buf, size_t n);          /* plaintext out, bytes accepted */
void tls_close(struct tlsconn *t);                                    /* start close_notify; keep pumping until tls_flushed() */
int  tls_flushed(struct tlsconn *t);

/* blocking wrapper for forked children */
int  tls_blocking_write(struct tlsconn *t, const void *p, size_t n);
int  tls_blocking_read(struct tlsconn *t, void *p, size_t n);
void tls_blocking_finish(struct tlsconn *t);

#endif
