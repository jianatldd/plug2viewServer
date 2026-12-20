/* Separate on-camera process. Never block capture, recording, or the detector
 * on DNS, TLS or an OAuth refresh. No credentials in argv, logs or the SD card. */
#define _GNU_SOURCE
#include "google-motion.h"
#include "google-json.h"
#include <unistd.h>
#include <signal.h>
#include <sys/file.h>
#include <fcntl.h>
#include <stdlib.h>
#include <curl/curl.h>
#include <mbedtls/base64.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/gcm.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>

#define TOKEN_URL "https://oauth2.googleapis.com/token"
#define REPORT_URL "https://homegraph.googleapis.com/v1/devices:reportStateAndNotification"
#define CONFIG "/mnt/sif/owrt/google.conf"
static mbedtls_pk_context key;
static mbedtls_ctr_drbg_context rng;
static mbedtls_entropy_context entropy;
static char email[256], bearer[4096];
static time_t expiry;

static int parse(struct jp *p,const char *data) {
    *p=(struct jp){.s=data};
    if(value(p,0)<0 || p->t[0].type!='{') return 0;
    ws(p);
    return !data[p->pos];
}

/* tools/homegraph-key.js seals the minimal credentials before TFTP transfer. */
static int credentials(const char *config,const char *path) {
    char line[512],project[128]="",secret[65]="",id[128],pem[4096];
    FILE *f=fopen(config,"r");
    if(!f) return 0;
    while(fgets(line,sizeof line,f)) {
        line[strcspn(line,"\r\n")]=0;
        if(!strncmp(line,"TOKEN_KEY=",10) && strlen(line+10)==64) strcpy(secret,line+10);
        if(!strncmp(line,"PROJECT_ID=",11) && strlen(line+11)<sizeof project) strcpy(project,line+11);
    }
    fclose(f);
    if(!*secret || !*project || !(f=fopen(path,"rb"))) return 0;
    unsigned char blob[6144],plain[6144],wrap[32];
    size_t n=fread(blob,1,sizeof blob,f);
    int valid=feof(f) && n>28 && !ferror(f);
    fclose(f);
    const char label[]="plug2view-homegraph-v1";
    if(!valid || mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
            (unsigned char *)secret,64,(const unsigned char *)label,strlen(label),wrap)) return 0;
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    int rc=mbedtls_gcm_setkey(&ctx,MBEDTLS_CIPHER_ID_AES,wrap,256);
    if(!rc) rc=mbedtls_gcm_auth_decrypt(&ctx,n-28,blob,12,NULL,0,blob+12,16,blob+28,plain);
    mbedtls_gcm_free(&ctx);
    if(rc) return 0;
    plain[n-28]=0;
    struct jp p;
    if(!parse(&p,(char *)plain) || !jtext(&p,field(&p,0,"project_id"),id,sizeof id) ||
       strcmp(id,project) || !jtext(&p,field(&p,0,"client_email"),email,sizeof email) ||
       !*email || email[strspn(email,"abcdefghijklmnopqrstuvwxyz0123456789-@._")] ||
       !jtext(&p,field(&p,0,"private_key"),pem,sizeof pem)) return 0;
    return !mbedtls_pk_parse_key(&key,(unsigned char *)pem,strlen(pem)+1,NULL,0,mbedtls_ctr_drbg_random,&rng)
        && mbedtls_pk_can_do(&key,MBEDTLS_PK_RSA) && mbedtls_pk_get_bitlen(&key)==2048;
}

static int encode(char *out,size_t cap,const unsigned char *data,size_t len) {
    size_t n;
    if(mbedtls_base64_encode((unsigned char *)out,cap,&n,data,len) || n>=cap) return 0;
    for(size_t i=0;i<n;i++) {
        if(out[i]=='+') out[i]='-';
        else if(out[i]=='/') out[i]='_';
        else if(out[i]=='=') { n=i; break; }
    }
    out[n]=0;
    return 1;
}
static int assertion(char *out,size_t cap,time_t now) {
    char claims[768],payload[1100],sig[400];
    unsigned char hash[32],signature[MBEDTLS_PK_SIGNATURE_MAX_SIZE];
    size_t len;
    int n=snprintf(claims,sizeof claims,"{\"iss\":\"%s\",\"scope\":\"https://www.googleapis.com/auth/homegraph\","
        "\"aud\":\"" TOKEN_URL "\",\"iat\":%lld,\"exp\":%lld}",email,(long long)now,(long long)now+3600);
    if(n<0 || n>=(int)sizeof claims || !encode(payload,sizeof payload,(unsigned char *)claims,n)) return 0;
    n=snprintf(out,cap,"eyJhbGciOiJSUzI1NiIsInR5cCI6IkpXVCJ9.%s",payload);
    if(n<0 || (size_t)n>=cap || mbedtls_sha256((unsigned char *)out,n,hash,0) ||
       mbedtls_pk_sign(&key,MBEDTLS_MD_SHA256,hash,sizeof hash,signature,sizeof signature,&len,
                       mbedtls_ctr_drbg_random,&rng) || !encode(sig,sizeof sig,signature,len) ||
       n+strlen(sig)+2>cap) return 0;
    out[n]='.'; strcpy(out+n+1,sig);
    return 1;
}
struct reply { char data[8192]; size_t used; };
static size_t receive(char *data,size_t size,size_t count,void *arg) {
    struct reply *r=arg;
    size_t n=size*count;
    if(n>=sizeof r->data-r->used) return 0;
    memcpy(r->data+r->used,data,n); r->used+=n; r->data[r->used]=0;
    return n;
}
static long post(int report,const char *body,struct reply *r) {
    CURL *c=curl_easy_init();
    if(!c) return 0;
    struct curl_slist *headers=NULL;
    if(report) {
        headers=curl_slist_append(NULL,"Content-Type: application/json");
        if(!headers) { curl_easy_cleanup(c); return 0; }
        curl_easy_setopt(c,CURLOPT_HTTPHEADER,headers);
        curl_easy_setopt(c,CURLOPT_HTTPAUTH,CURLAUTH_BEARER);
        curl_easy_setopt(c,CURLOPT_XOAUTH2_BEARER,bearer);
    }
    curl_easy_setopt(c,CURLOPT_URL,report?REPORT_URL:TOKEN_URL);
    curl_easy_setopt(c,CURLOPT_CAINFO,HOMEGRAPH_CA);
    curl_easy_setopt(c,CURLOPT_SSL_VERIFYPEER,1L);
    curl_easy_setopt(c,CURLOPT_SSL_VERIFYHOST,2L);
    curl_easy_setopt(c,CURLOPT_IPRESOLVE,CURL_IPRESOLVE_V4);
    curl_easy_setopt(c,CURLOPT_TIMEOUT,15L);
    curl_easy_setopt(c,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(c,CURLOPT_POSTFIELDS,body);
    curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,receive);
    curl_easy_setopt(c,CURLOPT_WRITEDATA,r);
    long status=0;
    alarm(25); /* Bound even a blocked synchronous resolver on the stock kernel. */
    CURLcode err=curl_easy_perform(c);
    alarm(0);
    if(!err) curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&status);
    else fprintf(stderr,"homegraph: transport error %d\n",(int)err);
    curl_easy_cleanup(c); curl_slist_free_all(headers);
    return status;
}
static int token_response(const char *data,time_t now) {
    struct jp p;
    if(!parse(&p,data)) return 0;
    int i=field(&p,0,"expires_in");
    if(i<0 || !isdigit((unsigned char)p.t[i].type)) return 0;
    char *end;
    long sec=strtol(data+p.t[i].start,&end,10);
    if(end!=data+p.t[i].end || sec<=60 || sec>3600 ||
       !jtext(&p,field(&p,0,"access_token"),bearer,sizeof bearer) ||
       !*bearer || strpbrk(bearer,"\r\n\t ")) return 0;
    expiry=now+sec-60;
    return 1;
}
static int authorize(time_t now) {
    if(now<expiry && expiry-now<=3600) return 1;
    char jwt[1600],body[1800];
    struct reply r={0};
    if(!assertion(jwt,sizeof jwt,now)) return 0;
    snprintf(body,sizeof body,"grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Ajwt-bearer&assertion=%s",jwt);
    long status=post(0,body,&r);
    if(status==200 && token_response(r.data,now)) return 1;
    fprintf(stderr,"homegraph: OAuth HTTP %ld\n",status);
    return 0;
}
static void payload(char body[512],int state,unsigned long long id) {
    snprintf(body,512,"{\"requestId\":\"motion-%016llx\",\"agentUserId\":\"" HOMEGRAPH_USER "\","
        "\"payload\":{\"devices\":{\"states\":{\"" MOTION_SENSOR_ID "\":{%s}}}}}",id,
        state<0?"\"online\":false":state?"\"online\":true,\"on\":true":"\"online\":true,\"on\":false");
}
static int send_state(int state) {
    char body[512];
    unsigned long long id;
    struct reply r={0};
    if(mbedtls_ctr_drbg_random(&rng,(unsigned char *)&id,sizeof id)) return 0;
    payload(body,state,id);
    long status=post(1,body,&r);
    if(status==401) expiry=0;
    if(status!=200) fprintf(stderr,"homegraph: report HTTP %ld\n",status);
    /* Bounded diagnostics in RAM distinguish an accepted report from a
     * matching QUERY response during initial device discovery. */
    FILE *f=fopen("/tmp/homegraph.status.next","w");
    if(f) {
        int ok=fprintf(f,"time=%lld http=%ld online=%d on=%d\n",
            (long long)time(NULL),status,state>=0,state>0)>0;
        if(!fclose(f) && ok) rename("/tmp/homegraph.status.next","/tmp/homegraph.status");
    }
    return status==200;
}

#define MOTION_QUIET_SECONDS 15
#define WIFI_MOTION_QUIET "/tmp/plug2view-wifi/google-motion-quiet"

static int recent_wifi_change(const char *path,long long now_ms) {
    FILE *f=fopen(path,"r");
    if(!f) return 0;
    long long changed;
    int ok=fscanf(f,"%lld",&changed)==1;
    fclose(f);
    return ok && changed>=0 && changed<=now_ms/1000 &&
        now_ms/1000-changed<MOTION_QUIET_SECONDS;
}

/* An event that overlaps startup or a reconnect should clear before another
 * motion alert can fire. The next confirmed event can then report normally. */
static int notification_state(int sampled,int quiet,int *wait_for_idle) {
    if(quiet) *wait_for_idle=1;
    else if(sampled==0) *wait_for_idle=0;
    return sampled>0 && *wait_for_idle ? 0 : sampled;
}

#ifndef HOMEGRAPH_TEST
static int read_notification_state(long long started,int *wait_for_idle) {
    long long now=google_motion_clock_ms();
    if(now<0) return -1;
    int quiet=now-started<1000LL*MOTION_QUIET_SECONDS ||
        recent_wifi_change(WIFI_MOTION_QUIET,now);
    return notification_state(motion_sample("/tmp/motion.state",now),quiet,wait_for_idle);
}

int main(int argc,char **argv) {
    signal(SIGPIPE,SIG_IGN); signal(SIGALRM,SIG_DFL);
    mbedtls_entropy_init(&entropy); mbedtls_ctr_drbg_init(&rng); mbedtls_pk_init(&key);
    if(mbedtls_ctr_drbg_seed(&rng,mbedtls_entropy_func,&entropy,(unsigned char *)"homegraph",9) ||
       !credentials(CONFIG,argc==2?argv[1]:HOMEGRAPH_KEY) || curl_global_init(CURL_GLOBAL_DEFAULT)) {
        fprintf(stderr,"homegraph: check credentials and configuration\n"); return 1;
    }
    if(argc==2) return authorize(time(NULL))?0:1; /* provisioning check, no reports */
    int fd=open("/tmp/p2v-report.lock",O_CREAT|O_RDWR,0600);
    if(fd<0 || flock(fd,LOCK_EX|LOCK_NB)) return 1;
    int last=-2,delay=1,wait_for_idle=1;
    long long started=google_motion_clock_ms();
    for(;;) {
        if(access(HOMEGRAPH_LINK,F_OK)) { last=-2; wait_for_idle=1; sleep(1); continue; }
        time_t now=time(NULL);
        if(now<1700000000) { sleep(5); continue; }
        int current=read_notification_state(started,&wait_for_idle);
        if(last==current && expiry>now && expiry-now<=3600) { usleep(250000); continue; }
        if(authorize(now)) {
            if(access(HOMEGRAPH_LINK,F_OK)) continue;
            current=read_notification_state(started,&wait_for_idle);
            if(last==current || send_state(current)) { last=current; delay=1; continue; }
            /* A lost response may have applied the change. Reconcile the latest
             * state even if the detector returns to the previous value. */
            last=-2;
        }
        wait_for_idle=1;
        sleep(delay);
        if(delay<60) delay=delay<30?delay*2:60;
    }
}
#endif
