#ifndef P2V_GOOGLE_MOTION_H
#define P2V_GOOGLE_MOTION_H
#include <stdio.h>
#include <string.h>
#include <time.h>
#define MOTION_SENSOR_ID "plug2view-motion-active"
#define HOMEGRAPH_KEY "/mnt/sif/owrt/homegraph.enc"
#define HOMEGRAPH_BIN "/media/sda1/plug2view/.certificates/p2v-report"
#define HOMEGRAPH_LINK "/mnt/sif/owrt/google.conf.state.report"
#define HOMEGRAPH_CA "/mnt/sif/owrt/certificates/ca.pem"
#define HOMEGRAPH_USER "plug2view-owner"

/* Only hkctl writes this fixed-format snapshot. A stalled detector must not
 * leave an active event asserted indefinitely. */
static inline int motion_sample(const char *path, long long now) {
    char buf[400], enabled[6], active[6], suppressed[6];
    long long stamp;
    FILE *f=fopen(path,"r");
    if(!f) return -1;
    int ok=fgets(buf,sizeof buf,f)!=NULL;
    fclose(f);
    if(!ok || sscanf(buf,"{\"enabled\":%5[a-z],\"active\":%5[a-z],",enabled,active)!=2) return -1;
    const char *tail=strstr(buf,"\"suppressed\":");
    if(!tail || sscanf(tail,"\"suppressed\":%5[a-z],\"sample_ms\":%lld",suppressed,&stamp)!=2 ||
       stamp<=0 || now<stamp || now-stamp>5000) return -1;
    return !strcmp(enabled,"true") && !strcmp(active,"true") && !strcmp(suppressed,"false");
}
static inline long long google_motion_clock_ms(void) {
    struct timespec ts;
    if(clock_gettime(CLOCK_MONOTONIC,&ts)) return -1;
    return 1000LL*ts.tv_sec+ts.tv_nsec/1000000;
}

static inline int google_motion_active(void) {
    long long now=google_motion_clock_ms();
    return now<0 ? -1 : motion_sample("/tmp/motion.state",now);
}
#endif
