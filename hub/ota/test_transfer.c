#define main sender_main
#include "send.c"
#undef main
#include <assert.h>

int main(void){
    static uint8_t image[IMAGE_BYTES],result[IMAGE_BYTES];
    for(unsigned i=0;i<IMAGE_BYTES;i++) image[i]=(uint8_t)i;
    struct transfer s={0};
    uint8_t out[64],q[]={1,4,1,0,2,16,17,0,35,0,0,0};
    uint8_t read[]={0,81,1,2,0,0,35,35,0,0,0,6,0,0,48,0};
    uint8_t b[]={1,8,3,0,2,16,17,0,NEO_REVISION,0,0,0,0,0,0,0,50};
    uint8_t msg[38]={0,1,192,25,0,1,1};
    for(int m=0;m<3;m++){
        msg[18]=(uint8_t[]){12,17,12}[m];
        for(int i=1;i<=12;i++){
            msg[14]=i;
            assert(eligible(msg,19+msg[18],1)==(i==1));
        }
        msg[14]=1;
        assert(eligible(msg,20+msg[18],1));
        assert(!eligible(msg,18+msg[18],1));
        assert(!eligible(msg,21+msg[18],1));
        msg[0]=4;
        assert(!eligible(msg,19+msg[18],1));
        msg[0]=0;
    }
    assert(!prepare(&s,q,12,image,out));
    assert(!prepare(&s,read,16,image,out) && s.ready);
    assert(!prepare(&s,b,17,image,out));
    for(int i=3;i<12;i++){
        q[i]^=1; assert(!prepare(&s,q,12,image,out)); q[i]^=1;
    }
    assert(prepare(&s,q,12,image,out)==16 && read32(out+12)==IMAGE_BYTES);
    b[2]=6;
    assert(!prepare(&s,b,12,image,out));
    b[2]=3;
    write32(b+12,1);
    assert(!prepare(&s,b,17,image,out));
    for(unsigned i=0;i<IMAGE_BYTES;){
        write32(b+12,i);
        int n=prepare(&s,b,17,image,out);
        assert(n>17 && n<=57 && read32(out+12)==i && out[16]==n-17);
        assert(prepare(&s,b,17,image,out)==n);
        memcpy(result+i,out+17,n-17);
        i+=n-17;
    }
    assert(!memcmp(image,result,sizeof image));
    b[2]=6;
    b[3]=1;
    assert(!prepare(&s,b,12,image,out));
    b[3]=0;
    assert(prepare(&s,b,12,image,out)==19 && out[2]==7 && s.completed);
    assert(!prepare(&s,b,12,image,out));
    uint8_t frame[82]={0,1,192,5,253,1,1};
    node=42;
    stage=READING;
    frame[18]=63;
    memcpy(frame+19,status_read,sizeof status_read);
    frame[19]=0x1d;
    frame[27]=54;
    frame[28]=NEO_REVISION;
    frame[30]=16;
    frame[64]=12;
    on_status(frame,82);
    assert(stage==READING);
    frame[14]=42;
    frame[28]=35;
    on_status(frame,82);
    assert(stage==READING);
    frame[28]=NEO_REVISION;
    on_status(frame,82);
    assert(stage==READY);
    assert(sizeof handover==14);
    stage=REQUESTED;
    frame[18]=sizeof handover;
    memcpy(frame+19,handover,sizeof handover);
    frame[19]=0x1d;
    frame[19+sizeof handover-1]++;
    on_status(frame,19+sizeof handover);
    assert(stage==REQUESTED);
    frame[19+sizeof handover-1]--;
    on_status(frame,19+sizeof handover);
    assert(stage==ACCEPTED);
    puts("Unicast selection, invalid requests, replay, full reassembly and completion passed");
}
