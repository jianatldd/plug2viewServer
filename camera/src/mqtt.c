/* Optional, publish-only MQTT 3.1.1 client for a trusted private LAN.
 * Separate from capture, controls and Google. No queue, video or incoming
 * commands. One outstanding QoS 1 publish at a time, bounded I/O deadlines.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include "google-motion.h"

#define CONFIG "/mnt/sif/owrt/mqtt.conf"
#define STATE "/tmp/motion.state"
static struct sockaddr_in broker;
static char id[24], user[65], password[129], availability[80], state[80];
static char discovery[100], payload[620];
static volatile sig_atomic_t stopping;

static void stop(int sig) { (void)sig; stopping=1; }
static long long ms(void) {
    struct timespec ts;
    if(clock_gettime(CLOCK_MONOTONIC,&ts)) exit(2);
    return 1000LL*ts.tv_sec+ts.tv_nsec/1000000;
}

/* Fixed-order data, never evaluated by a shell. */
static int field(FILE *f, char *s, size_t cap) {
    char buf[132];
    if(!fgets(buf,sizeof buf,f)) return 0;
    size_t n=strcspn(buf,"\r\n");
    if(buf[n]!='\n' || n>=cap) return 0;
    for(size_t i=0;i<n;i++) if((unsigned char)buf[i]<32 || buf[i]==127) return 0;
    memcpy(s,buf,n); s[n]=0;
    return 1;
}
static int configure(const char *path) {
    FILE *f=fopen(path,"r");
    if(!f) return 0;
    char ip[16], port[6];
    int ok=field(f,ip,sizeof ip) && field(f,port,sizeof port) &&
           field(f,id,sizeof id) && field(f,user,sizeof user) &&
           field(f,password,sizeof password) && fgetc(f)==EOF && !ferror(f);
    fclose(f);
    if(!ok || !inet_pton(AF_INET,ip,&broker.sin_addr) || !*port ||
       port[strspn(port,"0123456789")] || atoi(port)<1 || atoi(port)>65535 ||
       id[0]<'a' || id[0]>'z' || id[strspn(id,"abcdefghijklmnopqrstuvwxyz0123456789_")] ||
       !*user!=!*password) return 0;
    uint32_t addr=ntohl(broker.sin_addr.s_addr);
    if((addr>>24)!=10 && (addr>>20)!=0xac1 && (addr>>16)!=0xc0a8) return 0;
    broker.sin_family=AF_INET;
    broker.sin_port=htons(atoi(port));
    snprintf(availability,sizeof availability,"plug2view/%s/availability",id);
    snprintf(state,sizeof state,"plug2view/%s/motion",id);
    snprintf(discovery,sizeof discovery,"homeassistant/binary_sensor/%s/motion/config",id);
    int n=snprintf(payload,sizeof payload,
        "{\"name\":\"Motion\",\"device_class\":\"motion\",\"unique_id\":\"%s_motion\","
        "\"state_topic\":\"%s\",\"availability_topic\":\"%s\",\"expire_after\":45,"
        "\"qos\":1,\"device\":{\"identifiers\":[\"plug2view_%s\"],"
        "\"name\":\"Plug2View\",\"manufacturer\":\"Plug2View\",\"model\":\"HK camera\"}}",
        id,state,availability,id);
    return n>0 && (size_t)n<sizeof payload;
}
static int ready(int fd,short event,long long deadline) {
    struct pollfd p={.fd=fd,.events=event};
    long long left=deadline-ms();
    return left>0 && poll(&p,1,(int)left)>0 && (p.revents&event);
}
static int transfer(int fd,void *buf,size_t n,int writing) {
    unsigned char *p=buf;
    long long deadline=ms()+3000;
    while(n) {
        if(!ready(fd,writing?POLLOUT:POLLIN,deadline)) return 0;
        ssize_t k=writing?send(fd,p,n,0):recv(fd,p,n,0);
        if(k<0 && (errno==EAGAIN || errno==EINTR)) continue;
        if(k<=0) return 0;
        p+=k; n-=k;
    }
    return 1;
}
struct packet { unsigned char data[1024]; size_t len; };
static int append(struct packet *p,const char *s,int prefix) {
    size_t n=strlen(s);
    if(n+(prefix?2:0)>sizeof p->data-p->len) return 0;
    if(prefix) { p->data[p->len++]=n>>8; p->data[p->len++]=n; }
    memcpy(p->data+p->len,s,n); p->len+=n;
    return 1;
}
/* Reserve three header bytes. Only CONNACK and matching PUBACK are legal
 * replies to this client, which never subscribes or has multiple requests. */
static int exchange(int fd,struct packet *p,unsigned char type,unsigned seq) {
    size_t n=p->len-3, start=n<128;
    p->data[start]=type;
    if(start) p->data[2]=n;
    else { p->data[1]=128|(n&127); p->data[2]=n>>7; }
    unsigned char ack[4];
    return transfer(fd,p->data+start,p->len-start,1) && transfer(fd,ack,4,0) &&
        ack[0]==(seq?0x40:0x20) && ack[1]==2 && ack[2]==(seq>>8) && ack[3]==(seq&255);
}
static int login(int fd) {
    /* Clean session, retained QoS 1 offline will, 30 second keepalive. */
    struct packet p={.data={0,0,0,0,4,'M','Q','T','T',4,0x2e,0,30},.len=13};
    if(*user) p.data[10]|=0xc0;
    return append(&p,id,1) && append(&p,availability,1) && append(&p,"offline",1) &&
        (!*user || (append(&p,user,1) && append(&p,password,1))) && exchange(fd,&p,0x10,0);
}
static int publish(int fd,const char *topic,const char *value,int retain) {
    static uint16_t seq;
    struct packet p={.len=3};
    if(!append(&p,topic,1) || p.len+2>sizeof p.data) return 0;
    if(!++seq) ++seq;
    p.data[p.len++]=seq>>8; p.data[p.len++]=seq;
    return append(&p,value,0) && exchange(fd,&p,retain?0x33:0x32,seq);
}
static void session(int fd,const char *sample) {
    if(fcntl(fd,F_SETFL,O_NONBLOCK)<0) return;
    if(connect(fd,(struct sockaddr *)&broker,sizeof broker)<0) {
        int err; socklen_t len=sizeof err;
        if(errno!=EINPROGRESS || !ready(fd,POLLOUT,ms()+4000) ||
           getsockopt(fd,SOL_SOCKET,SO_ERROR,&err,&len)<0 || err) return;
    }
    if(!login(fd) || !publish(fd,discovery,payload,1)) return;
    int last=-2;
    long long next=0;
    while(!stopping) {
        long long now=ms();
        int current=motion_sample(sample,now);
        if(current!=last || now>=next) {
            /* Retain availability and discovery, never a stale motion event.
             * Fresh samples also serve as heartbeats for new HA subscribers. */
            if(current>=0 && !publish(fd,state,current?"ON":"OFF",0)) return;
            if((last<0 || current<0) && !publish(fd,availability,current<0?"offline":"online",1)) return;
            last=current; next=now+15000;
        }
        struct pollfd p={.fd=fd,.events=POLLIN};
        if(poll(&p,1,500)!=0) return; /* EOF, unsolicited data or signal */
    }
    /* Closing without DISCONNECT makes the broker publish the offline will. */
}
int main(int argc,char **argv) {
    if(argc!=1 && argc!=3) return 2;
    if(!configure(argc==3?argv[1]:CONFIG)) return 2;
    signal(SIGPIPE,SIG_IGN); signal(SIGTERM,stop); signal(SIGINT,stop);
    int delay=1;
    while(!stopping) {
        long long start=ms();
        int fd=socket(AF_INET,SOCK_STREAM,0);
        if(fd>=0) { session(fd,argc==3?argv[2]:STATE); close(fd); }
        if(ms()-start>=30000) delay=1;
        if(!stopping) sleep(delay);
        if(delay<60) delay=delay>=30?60:delay*2;
    }
    return 0;
}
