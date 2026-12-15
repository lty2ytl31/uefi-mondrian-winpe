// SPDX-License-Identifier: BSD-2-Clause-Patent
typedef unsigned int UINT32;
typedef unsigned long long UINT64, EFI_STATUS;
typedef int BOOLEAN;
#define EFIAPI
#define STATIC static
#define VOID void
#define CONST const
#define EFI_SUCCESS 0
#define EFI_ACCESS_DENIED (1ULL<<63|15)
#define FALSE 0
static int CompareMem(const void *a,const void *b,unsigned n){
  for(unsigned i=0;i<n;i++)
    if(((const unsigned char*)a)[i]!=((const unsigned char*)b)[i])return 1;
  return 0;
}
#include <MondrianGpuLease.h>
#include <MondrianResident.h>
static unsigned fault, isolated, commit, nested, verified;
static EFI_STATUS model(K60_ACTION a,const MONDRIAN_GPU_LEASE *l,
                        UINT64 epoch,UINT64 fence,K60_RECEIPT *r){
  UINT32 echo=1;
  if(!ResidentTransition(GpuAcquire,13,l,&echo)||echo)nested++;
  if(a==Isolate)isolated++;
  if(a==CommitCold)commit++;
  if(a==VerifyPinned){
    if(commit!=1 || verified || isolated)return EFI_ACCESS_DENIED;
    verified++;
  }
  *r=(K60_RECEIPT){epoch,l->Ticket,a,a==HoldReset?77:fence,123,
                   (a==DrainFabric || a==CommitCold || a==VerifyPinned)?fence:0};
  if(fault==100+(unsigned)a)r->Reservation=0;
  if(fault==110+(unsigned)a)r->Reservation=~(UINT64)0;
  if(fault==120+(unsigned)a)r->Reservation++;
  if(fault==130+(unsigned)a)r->CompletedFence=76;
  if(fault==140+(unsigned)a)r->CompletedFence=0;
  if(fault/10==(unsigned)a){
    switch(fault%10){
      case 1:return EFI_ACCESS_DENIED;
      // A successful status alone conveys no lease or drain proof.
      case 6:*r=(K60_RECEIPT){0};break;
      case 7:r->Fence=~(UINT64)0;break;
      case 8:r->Fence=0;break;
      case 2:r->Epoch--;break;
      case 3:r->Ticket++;break;
      case 4:r->Action--;break;
      case 5:r->Fence=a==HoldReset?0:fence+1;break;
    }
  }
  return 0;
}
#define CHECK(x) do{if(!(x))return __LINE__;}while(0)
#define CALL(op) ResidentOwner.Transition(op,13,&lease,&echo)
int test(unsigned mode){
  MONDRIAN_GPU_LEASE lease={.Ticket=91};
  UINT32 echo=0;
  fault=mode;
  CHECK(CALL(GpuAcquire)&&!echo);
  Resident.Expected=lease;
  Resident.Epoch=17;
  CHECK(CALL(GpuAcquire)&&!echo&&!Resident.Stage);
  Resident.Run=model;
  Resident.Epoch=0;
  CHECK(CALL(GpuAcquire)&&!echo&&!Resident.Stage);
  Resident.Epoch=17;
  CHECK(CALL(GpuSeal)&&!echo);
  lease.Rights++;
  CHECK(CALL(GpuAcquire)&&!echo);
  lease.Rights--;
  EFI_STATUS s=CALL(GpuAcquire);
  if(!s)s=CALL(GpuFreeze);
  if(!s)s=CALL(GpuSeal);
  CHECK(!nested);
  if(mode){
    CHECK(s&&!echo&&isolated==1&&Resident.Stage==GpuQuarantine);
    unsigned stage=mode>=100?mode%10:mode/10;
    CHECK(commit==(stage==4||stage==6));
    CHECK(verified==(stage==6));
  }else{
    CHECK(!s&&echo==91&&commit==1&&verified==1&&!isolated);
    CHECK(!CALL(GpuQuarantine)&&isolated==1);
  }
  CHECK(CALL(GpuAcquire)&&!echo);
  return 0;
}
