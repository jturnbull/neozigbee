#include "network.h"
#include "transfer.h"
static struct transfer transfer;
static uint8_t image[IMAGE_BYTES],pending[96];
static int waiting,delivery=-1;
// The old coordinator requests migration only after the selected unit
// answers a fresh read as the new firmware. Never use the profile-clearing
// status write. A matching application reply confirms the queued handover.
static const uint8_t status_read[]={0x15,0xc4,0x10,0x71,0,1,1};
static uint8_t handover[14]={0x15,0xc4,0x10,0x72,0x40,NEO_REVISION};
enum { INACTIVE, READING, READY, REQUESTED, ACCEPTED };
static int stage;

static void on_status(const uint8_t *data,int length) {
    if(length<19 || data[0] || le16(data+14)!=node ||
       le16(data+1)!=0xc001 || le16(data+3)!=0xfd05 ||
       data[5]!=1 || data[6]!=1 ||
       (length!=19+data[18] && length!=20+data[18])) return;
    const uint8_t *p=data+19;
    if(stage==READING && data[18]==63 && p[0]==0x1d &&
       !memcmp(p+1,status_read+1,sizeof status_read-1) && p[7]==0 && p[8]==54 &&
       p[9]==NEO_REVISION && p[9+36]==12 && (p[9+2]&16)) stage=READY;
    if(stage==REQUESTED && data[18]==sizeof handover && p[0]==0x1d &&
       !memcmp(p+1,handover+1,sizeof handover-1)) stage=ACCEPTED;
}

static void event(int id,const uint8_t *data,int length) {
    if(stage!=INACTIVE) {
        if(id==0x45) on_status(data,length);
        return;
    }
    if(id==0x45 && length>=19 && le16(data+14)==node && !transfer.ready)
        printf("pilot rx type=%u cluster=%04x endpoints=%u/%u len=%d\n",data[0],le16(data+3),data[5],data[6],length);
    if(id==0x3f && length>=17 && le16(data+1)==node && data[14]==0x41) {
        delivery=data[15];
        if(!transfer.ready) printf("pilot read delivery=%d\n",delivery);
        if(delivery) printf("delivery=%02x\n",delivery);
    }
    if(id==0x45 && length>=19 && le16(data+3)==0x19 && !transfer.ready)
        printf("OTA type=%u target=%d src=%u dst=%u header=%d data=%u\n",
               data[0],le16(data+14)==node,data[5],data[6],length-data[18],data[18]);
    if(id!=0x45 || !eligible(data,length,node) || data[18]>sizeof pending) return;
    if(waiting) return; // The client will retry outstanding requests.
    waiting=data[18];
    memcpy(pending,data+19,waiting);
}

static void serve(const uint8_t *target) {
    const uint8_t read_version[]={0x18,0x51,0,2,0,6,0};
    long long poll_at=0;
    int notified=0;
    unsigned progress=0;
    long long deadline=now_ms()+70000;
    while(now_ms()<deadline) {
        if(!transfer.ready && now_ms()>=poll_at) {
            identify_device(target);
            send_device(0x19,read_version,sizeof read_version);
            poll_at=now_ms()+5000;
        }
        if(!waiting && response(now_ms()+10)) fail("unsolicited response");
        if(!waiting) continue;
        uint8_t reply[64],request[96];
        int n=waiting;
        memcpy(request,pending,n);
        waiting=0;
        if(request[2]!=3 || !progress) printf("request_type=%u length=%d status=%d\n",request[2],n,n>3?request[3]:-1);
        identify_device(target);
        int size=prepare(&transfer,request,n,image,reply);
        if(!transfer.ready && n==16 && request[2]==1)
            printf("OTA read flags=%02x seq=%u version=%u state=%u\n",
                   request[0],request[1],read32(request+7),request[15]);
        if(transfer.ready && !notified) {
            notified=1;
            printf("v35 idle confirmed, single-device notify\n");
            const uint8_t notify[]={0x19,0x52,0,0,100};
            send_device(0x19,notify,sizeof notify);
            deadline=now_ms()+45000;
        }
        if(!size) continue;
        delivery=-1;
        send_device(0x19,reply,size);
        if(reply[2]==2) puts("query response sent");
        if(transfer.high>=progress+4096 || transfer.high==IMAGE_BYTES){
            printf("sent=%u/%u\n",transfer.high,IMAGE_BYTES);
            progress=transfer.high;
        }
        if(transfer.completed) {
            puts("device verified image, upgrade end response sent");
            if(response(now_ms()+12000)) fail("unexpected response");
            if(delivery!=0) fail("unconfirmed final delivery");
            return;
        }
        deadline=now_ms()+120000;
    }
    fail("device timeout");
}

static void migrate(const uint8_t *target) {
    stage=READING;
    long long deadline=now_ms()+120000, next=now_ms()+12000;
    while(stage==READING && now_ms()<deadline) {
        if(now_ms()>=next) {
            identify_device(target);
            send_device(0xfd05,status_read,sizeof status_read);
            next=now_ms()+5000;
        }
        if(response(now_ms()+100)) fail("unexpected response");
    }
    if(stage!=READY) fail("new firmware did not confirm membership");
    identify_device(target);
    memcpy(handover+6,target,8);
    stage=REQUESTED;
    send_device(0xfd05,handover,sizeof handover);
    deadline=now_ms()+6000;
    while(stage==REQUESTED && now_ms()<deadline)
        if(response(now_ms()+100)) fail("unexpected response");
    if(stage!=ACCEPTED) fail("unconfirmed handover, inspect before resuming");
    puts("Open pairing on your chosen coordinator now. The thermostat searches for 120 seconds.");
}

int main(int argc, char **argv) {
    uint8_t network[8],target[8];
    if(argc==2 && !strcmp(argv[1],"--revision")) {
        printf("%u\n",NEO_REVISION);
        return 0;
    }
    if(argc==2 && !strcmp(argv[1],"--quiesce")) {
        start_radio();
        const uint8_t *state=get(0x18,-1,1);
        if(!state || *state!=0) fail("original network still active");
        puts("Original coordinator reports no network");
        return 0;
    }
    if(access("/run/neostat-maintenance",F_OK)) fail("maintenance session required");
    if(fread(network,1,8,stdin)!=8 || !memcmp(network,(uint8_t[8]){0},8)) return 2;
    if(argc!=1) return 2;
    if(fread(target,1,8,stdin)!=8 || !memcmp(target,(uint8_t[8]){0},8)) return 2;
    if(fread(image,1,sizeof image,stdin)!=sizeof image || getchar()!=EOF ||
       read32(image)!=0x0beef11e || le16(image+6)!=56 ||
       memcmp(image+10,upgrade,8) || read32(image+52)!=IMAGE_BYTES) return 2;
    start_network(network);
    wait_for_device(target);
    serve(target);
    migrate(target);
    return 0;
}
