// SPDX-License-Identifier: GPL-2.0-only
// Mesa u_sync_provider.c:62-85, vk_drm_syncobj.c:217-249,319-364.
// The WDDM callback never sees the application's array pointer.
#include "util/os_time.h"
_Static_assert(K60_SYNC_INITIAL==DRM_SYNCOBJ_CREATE_SIGNALED &&
               K60_SYNC_ALL==DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL &&
               K60_SYNC_SUBMIT==DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT &&
               K60_SYNC_AVAILABLE==DRM_SYNCOBJ_WAIT_FLAGS_WAIT_AVAILABLE,
               "libdrm syncobj flags");

static int
k60_binary(int fd,unsigned op,unsigned flags,const uint32_t *handles,
           unsigned n,int64_t deadline,uint32_t *out)
{
   if (n>K60_SYNC_MAX || (n && !handles) || (!n && op!=K60_SYNC_CREATE) ||
       (op==K60_SYNC_CREATE && !out)) {
      errno=EINVAL;
      return -1;
   }
   struct k60_sync_msg m={.abi=K60_SYNC_V1,.op=op,.count=n,.flags=flags};
   if (n) memcpy(m.handle,handles,n*sizeof(uint32_t));
   for (;;) {
      int64_t now=op==K60_SYNC_POLL && deadline>0 ? os_time_get_nano() : 0;
      int rc;
      if (op==K60_SYNC_POLL && now>=0 && deadline>now) {
         int64_t ns=deadline-now;
         struct k60_wait_msg req={m,ns>50000000 ? 50000u : (uint32_t)((ns+999)/1000)};
         rc=esc(fd,K60_WAIT_NR,&req,sizeof(req));
         if (!rc) m=req.op;
      } else {
         rc=esc(fd,K60_SYNC_NR,&m,sizeof(m));
      }
      if (!rc) {
         if (m.abi!=K60_SYNC_V1 || m.op!=op || m.count!=n || m.flags!=flags ||
             (op==K60_SYNC_CREATE ? m.result<64 :
              op==K60_SYNC_POLL ? m.result>=n : m.result!=0)) {
            errno=EIO;
            return -1;
         }
         if (out) *out=m.result;
         return 0;
      }
      // Only a pending wait can be repeated. The deadline is absolute in
      // Mesa's monotonic clock domain. A zero timeout still polls once.
      if (op!=K60_SYNC_POLL || rc!=-K60_SYNC_PENDING || deadline<=0 ||
          os_time_get_nano()>=deadline) {
         errno=fd_wddm_linux_errno_to_ucrt(-rc);
         return -1;
      }
      /* Recompute the remaining budget after wake or bounded timeout. */
   }
}

int drmSyncobjCreate(int fd,uint32_t flags,uint32_t *handle)
{
   return k60_binary(fd,K60_SYNC_CREATE,flags,NULL,0,0,handle);
}
int drmSyncobjDestroy(int fd,uint32_t handle)
{
   return k60_binary(fd,K60_SYNC_DESTROY,0,&handle,1,0,NULL);
}
int drmSyncobjReset(int fd,const uint32_t *handles,uint32_t n)
{
   return k60_binary(fd,K60_SYNC_RESET,0,handles,n,0,NULL);
}
int drmSyncobjSignal(int fd,const uint32_t *handles,uint32_t n)
{
   return k60_binary(fd,K60_SYNC_SIGNAL,0,handles,n,0,NULL);
}
int drmSyncobjWait(int fd,uint32_t *handles,unsigned n,int64_t deadline,
                   unsigned flags,uint32_t *first)
{
   return k60_binary(fd,K60_SYNC_POLL,flags,handles,n,deadline,first);
}
