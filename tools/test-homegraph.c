#define HOMEGRAPH_TEST
#undef NDEBUG
#include <assert.h>
#include "../camera/src/homegraph.c"

int main(void) {
    mbedtls_entropy_init(&entropy); mbedtls_ctr_drbg_init(&rng); mbedtls_pk_init(&key);
    assert(!mbedtls_ctr_drbg_seed(&rng,mbedtls_entropy_func,&entropy,(unsigned char *)"test",4));
    assert(!credentials("fixture.conf","bad.enc"));
    assert(credentials("fixture.conf","fixture.enc"));
    char jwt[1600],body[512];
    assert(assertion(jwt,sizeof jwt,1800000000));
    puts(jwt); /* Ephemeral synthetic test key only. */
    assert(token_response("{\"access_token\":\"sample\",\"expires_in\":3600}",100));
    assert(expiry==3640 && !strcmp(bearer,"sample"));
    assert(!token_response("{\"access_token\":\"a\\r\\nb\",\"expires_in\":3600}",100));
    assert(!token_response("{\"access_token\":\"abc\",\"expires_in\":0}",100));
    for(int i=-1;i<2;i++) {
        payload(body,i,42); puts(body);
        struct jp p; assert(parse(&p,body));
    }
    for(int i=0;i<4;i++) {
        FILE *f=fopen("sample","w"); assert(f);
        fprintf(f,"{\"enabled\":%s,\"active\":%s,\"mask\":1,\"suppressed\":%s,\"sample_ms\":500}",
            i==2?"false":"true",i?"true":"false",i==3?"true":"false");
        assert(!fclose(f));
        assert(motion_sample("sample",600)==(i==1));
        assert(motion_sample("sample",6000)==-1);
    }
    int wait_for_idle=1;
    assert(notification_state(1,0,&wait_for_idle)==0);
    assert(notification_state(-1,0,&wait_for_idle)==-1);
    assert(notification_state(1,0,&wait_for_idle)==0);
    assert(notification_state(0,0,&wait_for_idle)==0);
    assert(notification_state(1,0,&wait_for_idle)==1);
    assert(notification_state(1,1,&wait_for_idle)==0);
    assert(notification_state(0,1,&wait_for_idle)==0);
    assert(notification_state(1,0,&wait_for_idle)==0);
    assert(notification_state(0,0,&wait_for_idle)==0);
    assert(notification_state(1,0,&wait_for_idle)==1);
    FILE *marker=fopen("sample","w");
    assert(marker && fputs("25\n",marker)>=0 && !fclose(marker));
    assert(!recent_wifi_change("sample",24999));
    assert(recent_wifi_change("sample",25000));
    assert(recent_wifi_change("sample",39999));
    assert(!recent_wifi_change("sample",40000));
    puts("PASS: homegraph");
    return 0;
}
