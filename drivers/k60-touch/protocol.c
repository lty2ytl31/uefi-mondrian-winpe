// SPDX-License-Identifier: GPL-2.0-only
// linux-mondrian 5655859 goodix_berlin_core.c:326-359,422-476,580-663
// goodix_berlin_spi.c:19-35,54-75,168-173. Berlin-D. No flash operations.
#include "protocol.h"

static unsigned u16(const uint8_t *a) { return a[0]|(unsigned)a[1]<<8; }
static uint32_t u32(const uint8_t *a) { return u16(a)|u16(a+2)<<16; }
static int valid(const uint8_t *a,unsigned n)
{
    if (n<3) return 0;
    unsigned sum=0;
    for (unsigned i=0;i<n-2;i++) sum+=a[i];
    return (sum&65535)==u16(a+n-2);
}
static int io(struct gt *g,const struct gt_bus *b,unsigned addr,uint8_t *data,unsigned n,int write)
{
    unsigned pre=write?5:8;
    if (!n || n>1024 || addr<0x10000 || addr>0x20000-n) return 0;
    g->io[0]=write?0xf0:0xf1;
    for (unsigned i=0;i<4;i++) g->io[1+i]=(uint8_t)(addr>>(24-8*i));
    for (unsigned i=5;i<pre;i++) g->io[i]=255;
    for (unsigned i=0;i<n;i++) g->io[pre+i]=write?data[i]:0;
    if (!b->transfer(b->ctx,g->io,n+pre)) return 0;
    if (!write) for (unsigned i=0;i<n;i++) data[i]=g->io[pre+i];
    return 1;
}
int gt_identify(struct gt *g,const struct gt_bus *b)
{
    uint8_t v[28];
    g->f.state=GT_VERSION;
    if (!io(g,b,0x10014,v,sizeof(v),0) || !valid(v,sizeof(v))) return 0;
    // Require the GT9916 family in the ROM or patch product identifier.
    for (unsigned i=0;i<=14;i++)
        if ((i<=2 || i>=10) && v[i]=='9' && v[i+1]=='9' && v[i+2]=='1' && v[i+3]=='6')
            return 1;
    return 0;
}
static int command(struct gt *g,const struct gt_bus *b,unsigned code,unsigned value)
{
    uint8_t msg[16]={0,0,5,(uint8_t)code,(uint8_t)value,(uint8_t)(5+code+value),0};
    uint8_t ack[16];
    for (unsigned i=0;i<6;i++) {
        if (!io(g,b,g->cmd,msg,16,1)) return 0;
        for (unsigned k=0;k<6;k++) {
            b->wait(b->ctx,1);
            if (!io(g,b,g->cmd,ack,16,0)) return 0;
            if (ack[1]==0x80) { b->wait(b->ctx,2); return 1; }
            if (ack[1] && ack[1]!=2) break;
        }
    }
    return 0;
}
int gt_start(struct gt *g,const struct gt_bus *b)
{
    uint8_t data[1024],zero=0;
    g->cmd=g->report=0;
    g->f.mask=0;
    if (!gt_identify(g,b)) return 0;
    g->f.state=GT_INFO;
    if (!io(g,b,0x10070,data,2,0)) return 0;
    unsigned n=u16(data),at=32;
    if (n<91 || n>=sizeof(data) || !io(g,b,0x10070,data,n,0) || n!=u16(data) ||
        !valid(data,n)) return 0;
    for (unsigned i=0;i<5;i++) {
        if (at>=n-2) return 0;
        at+=1+2*data[at];
    }
    if (at+52>n-2 || u16(data+at+48)!=8 || u16(data+at+50)!=8) return 0;
    unsigned cmd=u32(data+at),evt=u32(data+at+44);
    if (cmd<0x10070+n || cmd>0x1fff0 || evt<0x10070+n || evt>0x20000-90 ||
        (cmd<evt+90 && evt<cmd+16)) return 0;
    g->cmd=cmd; g->report=evt;
    g->f.state=GT_RAW;
    if (!command(g,b,0x90,0)) return 0;
    g->f.state=GT_COORD;
    if (!command(g,b,0x91,1) || !io(g,b,evt,&zero,1,1)) return 0;
    g->f.state=GT_READY;
    ++g->f.seq;
    return 1;
}

int gt_decode(const uint8_t *s,unsigned n,struct gt_frame *f)
{
    if (n<8 || !valid(s,8)) return -1;
    if (s[0]&64) return s[2]==3?2:0;
    if (!(s[0]&128)) return 0;
    unsigned count=s[2]&15;
    if (count>GT_N || (count && (n<10+count*8 || !valid(s+8,2+count*8)))) return -1;
    struct gt_frame next=*f;
    next.mask=0;
    for (unsigned i=0;i<GT_N;i++) next.pt[i]=(struct gt_xy){0,0};
    for (unsigned i=0;i<count;i++) {
        const uint8_t *p=s+8+8*i;
        unsigned type=p[0]&15,id=p[0]>>4,x=u16(p+2),y=u16(p+4);
        if (type==1 || type==3) continue;
        if (id>=GT_N || (next.mask&(1u<<id)) || x>GT_X || y>GT_Y) return -1;
        next.mask|=1u<<id;
        next.pt[id]=(struct gt_xy){(uint16_t)x,(uint16_t)y};
    }
    next.seq++;
    *f=next;
    return 1;
}
int gt_sample(struct gt *g,const struct gt_bus *b)
{
    uint8_t data[90],zero=0;
    if (g->f.state!=GT_READY || !io(g,b,g->report,data,26,0)) return -1;
    if (!data[0]) return 0;
    unsigned n=26,count=data[2]&15;
    if ((data[0]&128) && count>2 && count<=10 && valid(data,8)) {
        n=10+count*8;
        if (!io(g,b,g->report+26,data+26,n-26,0)) return -1;
    }
    if (!io(g,b,g->report,&zero,1,1)) return -1;
    return gt_decode(data,n,&g->f);
}

uint32_t gt_rail(const uint8_t *a,unsigned n)
{
    const uint8_t tag[8]={'K','6','0','T','S','0','0','1'};
    const uint8_t name[8]={'l','d','o','c','2',0,0,0};
    if (n!=48 || u32(a)!=0x384d454f || u32(a+4)!=48 || a[8]!=1 || u32(a+24)!=1)
        return 0;
    unsigned sum=0;
    for (unsigned i=0;i<48;i++) sum+=a[i];
    for (unsigned i=0;i<8;i++) if (a[16+i]!=tag[i] || a[40+i]!=name[i]) return 0;
    uint32_t rail=u32(a+36);
    return !(sum&255) && (rail&0xf000f)==0x40000 ? rail : 0;
}
