#define _DEFAULT_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static long long now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return -1;
    return 1000LL * ts.tv_sec + ts.tv_nsec / 1000000;
}

static uint16_t crc16(const uint8_t *p, unsigned count) {
    uint16_t crc = 0xffff;
    while (count--) {
        crc ^= *p++ << 8;
        for (int i=0;i<8;i++)
            crc = (crc<<1) ^ ((crc & 0x8000) ? 0x1021 : 0);
    }
    return crc;
}

#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>

static int fd, bytes, tx, rx, seq, discarded;
static uint8_t buf[160];

static void fail(const char *why) {
    printf("stop=%s bytes=%d requests=%d\n",why,bytes,seq);
    exit(1);
}

static void whiten(uint8_t *p,int n) {
    uint8_t v=0x42;
    while(n--) {
        *p++ ^= v;
        v=(v>>1)^((v&1)?0xb8:0);
    }
}

static void send_frame(uint8_t *p,int n) {
    uint8_t out[340];
    int k=0;
    if(p[0]==0xc0) out[k++]=0x1a;
    uint16_t crc=crc16(p,n);
    p[n++]=crc>>8;
    p[n++]=crc;
    for(int i=0;i<n;i++) {
        uint8_t b=p[i];
        if(b==0x7e||b==0x7d||b==0x11||b==0x13||b==0x18||b==0x1a) {
            out[k++]=0x7d;
            b^=32;
        }
        out[k++]=b;
    }
    out[k++]=0x7e;
    if(write(fd,out,k)!=k) fail("write");
}

enum phase { PASSIVE, RESTART, QUERY };
static int receive(long long deadline,enum phase phase) {
    uint8_t wire[8];
    int seen=0;
    int synced = phase!=RESTART;
    int n=0,esc=0;
    struct pollfd in={.fd=fd,.events=POLLIN};
    while(now_ms()<deadline || ((n || esc) && now_ms()<deadline+100)) {
        int ready=poll(&in,1,50);
        if(!ready) continue;
        uint8_t b;
        if(ready<0 || read(fd,&b,1)!=1) fail("read");
        bytes++;
        // Ignore bytes already in flight until the radio's ASH CANCEL prefix.
        if(!synced) {
            if(b!=0x1a) continue;
            synced=1;
        }
        if(phase!=QUERY && seen<8) wire[seen++]=b;
        if(b==0x1a) { n=esc=0; continue; }
        if(b==0x7e) {
            if(!n && !esc) continue;
            if(phase!=QUERY) {
                printf("startup_%s=",phase==PASSIVE?"passive":"restart");
                for(int i=0;i<seen;i++) printf("%02x",wire[i]);
                printf(" decoded=%d crc=%04x\n",n,crc16(buf,n));
            }
            if(esc || n<3 || crc16(buf,n)) {
                // Discard a single damaged startup frame. Never accept its contents.
                if(phase==PASSIVE && bytes==6) {
                    discarded=1;
                    puts("discarded_startup=1");
                    n=esc=seen=0;
                    continue;
                }
                fail("crc");
            }
            return n-2;
        }
        if(b==0x18 || n==(int)sizeof buf) fail("framing");
        if(esc) { b^=32; esc=0; }
        else if(b==0x7d) { esc=1; continue; }
        buf[n++]=b;
    }
    return 0;
}

static void event(int id,const uint8_t *data,int length);

// Accept an asynchronous callback even if sent before the current request.
static int response(long long end) {
    for(;;) {
        int n=receive(end,QUERY);
        if(!n) return 0;
        if(n==1 && (buf[0]&0xf0)==0x80) continue;
        if(n<4 || buf[0]&0x80) {
            printf("ash_control=%02x length=%d\n",buf[0],n);
            fail("ash");
        }
        int duplicate=(buf[0]&8) && (buf[0]>>4)==((rx+7)&7);
        if(!duplicate && (buf[0]>>4)!=rx) fail("frame order");
        if(!duplicate) rx=(rx+1)&7;
        uint8_t ack[3]={0x80|rx};
        send_frame(ack,1);
        if(duplicate) continue;
        whiten(buf+1,n-1);
        if((buf[2]&0x83)!=0x80) fail("flags");
        if(buf[2]&0x18) {
            if(buf[3]==0x19 && n==5) printf("stack_status=%02x\n",buf[4]);
            event(buf[3],buf+4,n-4);
            if(buf[3]==0x45 && n>=23)
                printf("incoming profile=%02x%02x cluster=%02x%02x endpoint=%u\n",buf[6],buf[5],buf[8],buf[7],buf[10]);
            continue;
        }
        if((buf[0]&7)!=tx) fail("ack");
        return n;
    }
}

static const uint8_t *call(int cmd,const uint8_t *args,int argc,int size) {
    uint8_t p[160]={tx<<4|rx,seq,0,cmd};
    if(argc<0 || argc>154) fail("argument size");
    if(argc) memcpy(p+4,args,argc);
    int len=argc+3;
    whiten(p+1,len);
    if(seq<35) printf("request=%02x arg=%d\n",cmd,argc==1?args[0]:-1);
    send_frame(p,len+1);
    tx=(tx+1)&7;
    long long end=now_ms()+1800;
    for(;;) {
        int n=response(end);
        if(!n) fail("timeout");
        if(buf[1]!=(uint8_t)seq++) fail("sequence");
        if(buf[3]==0x58 && n==5) {
            printf("unsupported=%02x status=%d\n",cmd,buf[4]);
            return NULL;
        }
        if(buf[3]!=cmd || n!=size+4) fail("response");
        return buf+4;
    }
}

static unsigned le16(const uint8_t *p) { return p[0]+256u*p[1]; }

static const uint8_t *get(int cmd,int arg,int size) {
    uint8_t x=arg;
    return call(cmd,&x,arg<0?0:1,size);
}

static void start_radio(void) {
    setbuf(stdout,NULL);
    fd=open("/dev/ttymxc1",O_RDWR|O_NOCTTY|O_NONBLOCK);
    struct termios t;
    if(fd<0 || ioctl(fd, TIOCEXCL) || tcgetattr(fd,&t)) fail("open");
    cfmakeraw(&t);
    t.c_cflag &= ~(HUPCL|CSTOPB);
    t.c_cflag |= CLOCAL|CREAD|CRTSCTS;
    t.c_iflag &= ~(IXON|IXOFF|IXANY);
    if(cfsetspeed(&t,B115200)||tcsetattr(fd,TCSANOW,&t)) fail("termios");
    int lines;
    if(!ioctl(fd,TIOCMGET,&lines)) printf("cts=%d\n",!!(lines&TIOCM_CTS));
    puts("listen=115200");
    int console=open("/dev/console",O_WRONLY|O_NOCTTY);
    if(console>=0) {
        dprintf(console,"Radio listening\n");
        close(console);
    }
    int n=0;
    // Warm handover can leave unacknowledged callbacks from a prior host.
    if(tcflush(fd,TCIFLUSH)) fail("flush");
    if(!n && (!bytes || (discarded && bytes==6))) {
        uint8_t rst[3]={0xc0};
        puts("ash_restart=1");
        send_frame(rst,1);
        n=receive(now_ms()+4000,RESTART);
    }
    if(n!=3 || buf[0]!=0xc1 || buf[1]!=2) fail("no-rstack");
    printf("reset_reason=%u\n",buf[2]);
    const uint8_t *p=get(0,4,4);
    if(!p) fail("no-version");
    printf("ezsp=%u stack=%u version=%04x\n",p[0],p[1],le16(p+2));
    if(p[0]!=4 || p[1]!=2) fail("unsupported-version");
}
