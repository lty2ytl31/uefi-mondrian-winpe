// SPDX-License-Identifier: GPL-2.0-only
// APSS DRV2 on mondrian: DTS 3e34760:5312-5321,5671-5685. Transaction
// registers per Linux 5655859 rpmh-rsc.c:157-194,394-404. The dedicated
// flat profile grants these pages to this device only. No sleep-set write.
#include "protocol.h"

static int put(const struct gt_rsc *r,unsigned off,unsigned v)
{
    r->write(r->ctx,off,v);
    for (unsigned i=0;i<50;i++) {
        if (r->read(r->ctx,off)==v) return 1;
        r->delay(r->ctx);
    }
    return 0;
}
int gt_vote(const struct gt_rsc *r,uint32_t addr)
{
    if ((addr&0xf000f)!=0x40000) return 0;
    uint32_t (*rd)(void *,uint32_t)=r->read;
    void *c=r->ctx;
    unsigned rev=(rd(c,0)>>8)&65535,cap=rd(c,12);
    if ((rev!=0x207 && (rev>>8)!=3) || ((cap>>12)&63)<8 ||
        (cap>>27)<3 || (cap>>27)>16) return 0;
    const unsigned a=0x14e0,off=rev==0x207?16:32,ctl=a+off+4;
    const unsigned cmd=a+(rev==0x207?48:52),stride=rev==0x207?20:24;
    // No pending interrupt, Linux IRQ owner, in-flight or queued command.
    if (((rd(c,0xd00)|rd(c,0xd04))&8) || (rd(c,ctl)&~0x10000u)) return 0;
    for (unsigned b=a;b<=0x1780;b+=0x2a0)
        if (rd(c,b+off+8)!=1 || rd(c,b+off+12) || rd(c,b+off)) return 0;
    if (!put(r,ctl,0)) return -1;
    const unsigned value[3]={1800,1,7};
    for (unsigned k=0;k<3;k++) {
        unsigned p=cmd+stride*k;
        if (!put(r,p,0x10108) || !put(r,p+4,addr+k*4) || !put(r,p+8,value[k]))
            return -1;
    }
    if (!put(r,a+off,7) || !put(r,ctl+8,7) || !put(r,ctl,1u<<16)) return -1;
    r->write(c,ctl,0x1010000);
    unsigned changed=0,busy=0;
    for (unsigned i=0;i<10000;i++) {
        unsigned done=0;
        for (unsigned j=0;j<3;j++) {
            unsigned s=rd(c,cmd+stride*j+12);
            if (s==0xffffffffu) return -1;
            if ((s&0x10100)==0x10100) done|=1u<<j;
            else changed|=1u<<j;
        }
        unsigned idle=rd(c,ctl+4),irq=rd(c,0xd04);
        if (!idle) busy=1;
        if (idle==1 && irq!=0xffffffffu && done==7 && (busy || changed==7 || (irq&8))) {
            if (!put(r,ctl,1u<<16) || !put(r,ctl,0) || !put(r,ctl+8,0) || !put(r,a+off,0))
                return -1;
            if (irq&8) r->write(c,0xd08,8);
            return (rd(c,0xd04)&8)?-1:1;
        }
        r->delay(c);
    }
    return -1; // Do not recycle or repeat a possibly live transaction.
}
