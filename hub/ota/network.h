// RAM-only device host. No formation, key access or broadcast.
#include "radio.h"
#include <sys/file.h>
static void success(const uint8_t *p) {
    if(!p || *p) {
        printf("status=%d\n",p?*p:-1);
        fail("command");
    }
}

static unsigned node=0xffff;

static void identify_device(const uint8_t target[8]) {
    const uint8_t *p=call(0x60,target,8,2);
    if(!p || !le16(p) || le16(p)>=0xfff8) fail("no unicast endpoint");
    unsigned addr=le16(p);
    p=call(0x61,(uint8_t[]){addr,addr>>8},2,9);
    success(p);
    if(memcmp(p+1,target,8)) fail("reverse lookup");
    if(node!=0xffff && node!=addr) fail("changed address");
    node=addr;
}

static inline void send_device(unsigned cluster,const uint8_t *msg,unsigned size) {
    if(!node || node>=0xfff8 || size>100) fail("unicast");
    uint8_t args[116]={0,node,node>>8,1,0xc0,cluster,cluster>>8,1,1,
                      0x40,0x09,0,0,0,0x41,size};
    memcpy(args+16,msg,size);
    success(call(0x34,args,16+size,2));
}

static void start_network(const uint8_t network[8]) {
    int lock=open("/run/resume.lock",O_CREAT|O_RDWR,0600);
    if(lock<0 || flock(lock,LOCK_EX|LOCK_NB)) fail("radio busy");
    start_radio();
    const uint8_t *p=get(0x18,-1,1);
    if(!p || *p) fail("unexpected running network");
    // Volatile table sizes and timeouts from 2218 emAfResetAndInitNCP
    // and emberAfPluginNcpConfigurationNcpInitCallback.
    static const uint16_t settings[][2]={
        {0x1a,100},{13,5},{5,2},{0x19,2},{12,2},{0x12,0x1e00},
        {0x10,30},{0x17,0x8000},{0x2d,1},{4,2},{0x1e,0},{0x11,32},
        {0x31,1},{0x32,1},{0x13,5},{0x1b,6},{0x2f,0},{0x30,0xff80},{1,255}
    };
    for(unsigned i=0;i<sizeof settings/sizeof settings[0];i++){
        unsigned id=settings[i][0], v=settings[i][1];
        p=call(0x53,(uint8_t[]){id,v,v>>8},3,1);
        printf("config=%02x status=%d\n",id,p?*p:-1);
        if(!p || *p) fail("configuration rejected");
    }
    p=get(0x52,12,3);
    success(p);
    if(le16(p+1)!=2) fail("stack profile");
    p=get(0x52,13,3);
    success(p);
    if(le16(p+1)!=5) fail("security level");
    success(call(0x55,(uint8_t[]){0,2},2,1)); // rejoin only
    p=get(0x56,0,2);
    success(p);
    if(p[1]!=2) fail("policy");
    const uint8_t ep[]={1,1,0xc0,5,0,0,3,1,0,0,5,0xfd,0x19,0,5,0xfd};
    success(call(2,ep,sizeof ep,1));
    p=get(0x28,-1,22);
    if(!p) fail("network parameters unavailable");
    printf("prior_status=%d\n",*p);
    if(!*p && (p[1]!=1 || (p[13]<11 || p[13]>26) || memcmp(p+2,network,8))) fail("unexpected stored network");
    p=get(0x17,-1,1); // Resume stored network, never form one.
    if(p && *p==0x93) fail("no stored membership reported");
    success(p);
    for(int i=0;i<20;i++) {
        if(response(now_ms()+250)) fail("unexpected response");
        p=get(0x18,-1,1);
        if(p && *p==2) break;
    }
    if(!p || *p!=2) fail("network not up");
    success(get(0x22,0,1));
    p=get(0x28,-1,22);
    success(p);
    printf("role=%u channel=%u match=%d joining=closed\n",p[1],p[13],!memcmp(p+2,network,8));
    if(p[1]!=1 || (p[13]<11 || p[13]>26) || memcmp(p+2,network,8)) fail("unexpected network");
    p=get(0x27,-1,2);
    if(!p || le16(p)!=0) fail("not coordinator");
}

// A resumed coordinator rebuilds its short address table from radio traffic.
static void wait_for_device(const uint8_t target[8]) {
    for(int i=0;i<12;i++) {
        if(response(now_ms()+5000)) fail("unexpected response");
        const uint8_t *p=call(0x60,target,8,2);
        if(p && le16(p)>0 && le16(p)<0xfff8) {
            identify_device(target);
            puts("target mapped in both directions");
            return;
        }
    }
    fail("device not mapped");
}
