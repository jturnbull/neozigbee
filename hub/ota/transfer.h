// Zigbee OTA cluster 0x0019, only for the selected device's live v35 request.
#include <stdint.h>
#include <string.h>

enum { IMAGE_BYTES=166718, CHUNK=40 };
static const uint8_t current[]={2,16,17,0,35,0,0,0};
static const uint8_t upgrade[]={2,16,17,0,NEO_REVISION,0,0,0};
struct transfer {
    int ready,offered,completed;
    unsigned high;
};
static unsigned read32(const uint8_t *p) {
    return (unsigned)p[0]|(unsigned)p[1]<<8|(unsigned)p[2]<<16|(unsigned)p[3]<<24;
}
static void write32(uint8_t *p,unsigned x) {
    for(int i=0;i<4;i++) p[i]=x>>(8*i);
}

static int eligible(const uint8_t *data,int length,unsigned address) {
    return address>0 && address<0xfff8 && length>=22 && data[0]==0 &&
        le16(data+14)==address && le16(data+1)==0xc001 &&
        le16(data+3)==0x19 && data[5]==1 && data[6]==1 &&
        // The Rev C radio can append one byte. Only copy the declared payload.
        (length==19+data[18] || length==20+data[18]);
}

// Invalid or unrecognised requests receive no firmware. The caller must verify
// both identity mappings on the coordinator before every unicast.
static int prepare(struct transfer *s,const uint8_t *q,int n,
                   const uint8_t *image,uint8_t out[64]) {
    if(n<3 || s->completed) return 0;
    if(n==16 && q[0]==0 && q[1]==0x51 && q[2]==1 &&
       !memcmp(q+3,(uint8_t[]){2,0,0,0x23,35,0,0,0,6,0,0,0x30,0},13)) {
        s->ready=1;
        return 0;
    }
    if(!s->ready || q[0]!=1 || n<12) return 0;
    out[0]=0x19;
    out[1]=q[1];
    out[3]=0;
    if(q[2]==1 && n==12 && !q[3] && !memcmp(q+4,current,8)) {
        out[2]=2;
        memcpy(out+4,upgrade,8);
        write32(out+12,IMAGE_BYTES);
        s->offered=1;
        return 16;
    }
    if(!s->offered || q[3] || memcmp(q+4,upgrade,8)) return 0;
    if(q[2]==3 && n==17 && q[16]) {
        unsigned off=read32(q+12);
        if(off>=IMAGE_BYTES || off>s->high) return 0;
        unsigned amount=q[16]<CHUNK?q[16]:CHUNK;
        if(amount>IMAGE_BYTES-off) amount=IMAGE_BYTES-off;
        out[2]=5;
        memcpy(out+4,upgrade,8);
        write32(out+12,off);
        out[16]=amount;
        memcpy(out+17,image+off,amount);
        if(s->high<off+amount) s->high=off+amount;
        return 17+amount;
    }
    if(q[2]==6 && n==12 && s->high==IMAGE_BYTES) {
        out[2]=7;
        memcpy(out+3,upgrade,8);
        write32(out+11,0);
        write32(out+15,5);
        s->completed=1;
        return 19;
    }
    return 0;
}
