/** @file
  Default exception handler

  Copyright (c) 2008 - 2010, Apple Inc. All rights reserved.<BR>
  Copyright (c) 2011 - 2014, ARM Ltd. All rights reserved.<BR>
  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries. All rights reserved.<BR>

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/CpuExceptionHandlerLib.h>
#include <Library/DebugLib.h>
#include <Library/PeCoffGetEntryPointLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Protocol/DebugSupport.h>

#include <CpuExceptionHelpers.h>
#include "ExceptionSupport.h"
#if defined (MONDRIAN_WIN11_INSTALL) && MONDRIAN_WIN11_INSTALL
#include <Library/DxeMemoryProtectionHobLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/BaseMemoryLib.h>
#include <Guid/Acpi.h>
#include <Guid/SmBios.h>
#include <Guid/DebugImageInfoTable.h>
#include <Library/K60BootMedia.h>

#include <Library/K60Perf.h>
STATIC volatile BOOLEAN mProbeFault;
STATIC BOOLEAN mArAttempted;

// The sole allowed display store. The synchronous abort fixup returns zero in X0.
// On success X0 remains the register address. Never retry a failed write.
STATIC __attribute__((naked,noinline)) UINTN
K60ProbeStore (UINTN Address, UINT32 Value)
{
  __asm__ volatile ("str w1, [x0]\ndsb sy\nret");
}

// Only this exact load in the active CPU exception image may be fixed up.
// Use the saved register context, never inspect memory at the fault address.
STATIC __attribute__((naked,noinline)) UINT32
K60ProbeLoad (UINTN Address)
{
  __asm__ volatile ("ldr w0, [x0]\nret");
}

STATIC BOOLEAN K60Allowed (UINTN A)
{
  if ((A & 3) != 0) return FALSE;
  if (A >= 0x17d91000 && A < 0x17d94000) {
    UINTN O = A & 4095;
    return O == 0 || O == 0x20 || O == 0x320 || (O >= 0x100 && O < 0x1a0);
  }
  switch (A) {
  case 0xaf09000: case 0xaf080a4: case 0xaf0800c: case 0xaf08024:
  case 0xaf08028: case 0xaf08004: case 0xae00000: case 0xae36284:
  case K60_AR_REG: case 0xae36288: case 0xae3628c: case 0xae36298:
  case 0xae362b0: case 0xae360ac: return TRUE;
  default: return FALSE;
  }
}

#if MONDRIAN_WIFI
STATIC BOOLEAN mRcStarted, mRcActive;
STATIC volatile BOOLEAN mRcAbort;
#if MONDRIAN_WIFI_P2
#include <Library/K60SmmuBanks.h>
STATIC K60_SMMU_BANKS mRcBanks;
STATIC BOOLEAN mRc4k;
#if MONDRIAN_SMMU_INVENTORY
STATIC UINTN mInvSlots;
#endif

STATIC BOOLEAN RcStageOne (UINTN Bank)
{
  return mRc4k && Bank >= mRcBanks.First && Bank < mRcBanks.Count;
}
#endif
#if MONDRIAN_WIFI_ITS_DIAG
// Only these aligned registers, and only their architectural load width.
// No access to the legacy MSI frame or the ITS translation frame.
STATIC __attribute__((noinline)) UINTN ItsWidth (UINTN A)
{
  if (!mRcActive) return 0;
#if MONDRIAN_SMMU_INVENTORY
  // Read-only dispatch. Restrict apertures using the successful RC preflight.
  // No TTBR, TLBI, FSR, GIC alias or implementation-specific offsets.
  if (A >= 0x15000000 && A < 0x15100000 && !(A & 3) && mRc4k) {
    UINTN O = A - 0x15000000;
    if (!O || O == 0x20 || O == 0x24 || O == 0x28 || O == 0x3c) return 4;
    if (O-0x800 < mInvSlots*4 || O-0xc00 < mInvSlots*4) return 4;
    if (O-0x1000 < mRcBanks.Count*4 || O-0x1800 < mRcBanks.Count*4) return 4;
    if (O >= 0x80000 && !(O & 4095) && (O-0x80000)/4096 < mRcBanks.Count) return 4;
    return 0;
  }
#endif
  switch (A) {
#if MONDRIAN_WIFI_MBI_PREFLIGHT
  // GICD INTIDs 800..831 only. Never allow the set-SPI or frame pages.
  case 0x17100164: case 0x17100264: case 0x17100364:
  case 0x17100cc8: case 0x17100ccc:
    return 4;
#endif
  case 0x17100004: case 0x17140000: case 0x17140004: case 0x1714ffe8:
    return 4;
  case 0x17140008: case 0x17140080: case 0x17140088: case 0x17140090:
    return 8;
  }
  if (A >= 0x17140100 && A <= 0x17140138 && !(A & 7)) return 8;
  if (A >= 0x17180000 && A < 0x17380000) {
    if ((A & 0x3ffff) == 0) return 4;
    if ((A & 0x3ffff) == 8) return 8;
  }
  return 0;
}
STATIC __attribute__((naked,noinline)) UINT32 ItsLoad32 (UINTN A)
{
  __asm__ volatile ("ldr w0,[x0]\nisb\nret");
}
STATIC __attribute__((naked,noinline)) UINT64 ItsLoad64 (UINTN A)
{
  __asm__ volatile ("ldr x0,[x0]\nret");
}
#endif
STATIC BOOLEAN RcAllowed (UINTN A, BOOLEAN Write)
{
  if (!mRcActive || (A & 3)) return FALSE;
#if MONDRIAN_WIFI_P2
  // RC0 only. No global SMMU registers, TLB invalidate-all or endpoint writes.
  if (A == 0x15000024 || A == 0x15000028) return !Write;
  if ((A >= 0x15000800 && A < 0x15000a00) || (A >= 0x15000c00 && A < 0x15000e00))
    return TRUE;
  if (A >= 0x15001000 && A < 0x15001200) return RcStageOne ((A-0x15001000)/4);
  if (A >= 0x15001800 && A < 0x15001a00) return RcStageOne ((A-0x15001800)/4);
  if (A >= 0x15080000 && A < 0x15100000) {
    if (!RcStageOne ((A-0x15080000)/4096)) return FALSE;
    switch (A & 4095) {
    case 0: case 0x10: case 0x20: case 0x24: case 0x30: case 0x38:
      return TRUE;
    case 0x610: case 0x7f0: return Write; // TLBIASID, TLBSYNC are WO
    case 0x28: case 0x2c: case 0x58: case 0x7f4: return !Write;
    default: return FALSE;
    }
  }
  // Verify outbound regions 0/1 through a relocated aperture. Read only.
  if ((A >= 0x60201000 && A <= 0x60201018) ||
      (A >= 0x60201200 && A <= 0x60201218)) return !Write;
  if (A >= 0x60001200 && A <= 0x60001218) return TRUE;
  // Tail DWORDs of the first/last excluded Bus 1 functions.
  if (A == 0x60108ffc || A == 0x601ffffc) return !Write;
  if (A >= 0x60002000 && A < 0x60200000)
    return !Write && (!(A & 0xfff) || (A >= 0x60100000 && A < 0x60101000));
#endif
  if (A >= 0x15000000 && A < 0x15001000)
    return !Write && (A == 0x15000000 || A == 0x15000020 ||
             (A >= 0x15000800 && A < 0x15000a00) || (A >= 0x15000c00 && A < 0x15000e00));
  if (A >= 0x60100000 && A < 0x60101000) return !Write;
  if (A >= 0x60000000 && A < 0x6000101c) return TRUE;
  if ((A >= 0x1c00000 && A <= 0x1c02c00) || (A >= 0x1c06000 && A < 0x1c08000)) return TRUE;
  if (A >= 0x17a20000 && A < 0x17a214e0)
    return !Write || A == 0x17a20d08 || (A >= 0x17a21240 && A < 0x17a212c0);
  if (A >= 0xf100000 && A < 0xf200000 && (A & 4095) <= 4) {
    UINTN Pin = (A - 0xf100000) >> 12;
    return Pin == 80 || Pin == 204 || (Pin >= 94 && Pin <= 96) ||
           (!Write && (Pin == 81 || Pin == 82));
  }
  return A == 0x162000 || A == 0x162008 || A == 0x19c004 || A == 0x17c01c ||
         (A >= 0x17b000 && A <= 0x17b08c);
}
STATIC __attribute__((naked,noinline)) UINT32 RcLoad (UINTN Addr)
{
  __asm__ volatile ("ldr w0,[x0]\nret");
}
STATIC __attribute__((naked,noinline)) VOID RcStore (UINTN Addr, UINT32 V)
{
  __asm__ volatile ("str w1,[x0]\ndsb sy\nret");
}
#endif

STATIC __attribute__((noinline)) BOOLEAN K60Mapped (UINTN Address, BOOLEAN Write)
{
  UINT64 El, Vbar, Par, Old;
  // Every caller enforces its own disjoint address and direction policy.
  // This common check verifies the CPU translation, never peripheral access.
  __asm__ volatile ("mrs %0, CurrentEL" : "=r"(El));
  if (El != 4) return FALSE;
  __asm__ volatile ("mrs %0, vbar_el1" : "=r"(Vbar));
  if (Vbar != (UINTN)ExceptionHandlersStart) return FALSE;
  // AT verifies the actual identity mapping and Device-nGnRnE MAIR attribute.
  // A translation alone does not establish peripheral power or bus access.
  if (Write) {
    __asm__ volatile ("mrs %0, par_el1\nat s1e1w, %2\nisb\nmrs %1, par_el1\nmsr par_el1, %0"
                      : "=&r"(Old), "=&r"(Par) : "r"(Address) : "memory");
  } else {
    __asm__ volatile ("mrs %0, par_el1\nat s1e1r, %2\nisb\nmrs %1, par_el1\nmsr par_el1, %0"
                      : "=&r"(Old), "=&r"(Par) : "r"(Address) : "memory");
  }
  return !(Par & 1) && !(Par >> 56) &&
         (Par & 0x000ffffffffff000ULL) == (Address & ~4095ULL);
}

#if MONDRIAN_WIFI
STATIC BOOLEAN EFIAPI RcIo (UINTN A, UINT32 *V, BOOLEAN Write)
{
  if (!V || !RcAllowed (A, Write) || !K60Mapped (A, Write)) return FALSE;
  mRcAbort = FALSE;
  if (Write) RcStore (A, *V);
  else *V = RcLoad (A);
#if MONDRIAN_WIFI_P2
  // Do not issue any extra MMIO from the exception path. Restrict GR1
  // and CB pages using only guarded ID reads from this dispatch.
#if MONDRIAN_SMMU_INVENTORY
  if (A == 0x15000020 && !Write) {
    UINTN N = *V & 255;
    mInvSlots = !mRcAbort && N <= 128 ? N : 0;
  }
#endif
  if (A == 0x15000024) {
    mRc4k = FALSE;
    K60DecodeBanks (mRcAbort ? 0 : *V, &mRcBanks);
  } else if (A == 0x15000028) {
    mRc4k = !mRcAbort && K60Has4kTables (*V);
  }
#endif
  return !mRcAbort;
}

#if MONDRIAN_WIFI_ITS_DIAG
STATIC BOOLEAN EFIAPI ItsRead (UINTN A, UINT64 *V)
{
  UINTN W = ItsWidth (A);
  if (!W || !V || !K60Mapped (A, FALSE)) return FALSE;
  mRcAbort = FALSE;
  __asm__ volatile ("dsb sy" ::: "memory");
  UINT64 Value = W == 8 ? ItsLoad64 (A) : ItsLoad32 (A);
  if (mRcAbort || Value == (W == 8 ? MAX_UINT64 : MAX_UINT32)) return FALSE;
  *V = Value;
  return TRUE;
}
#endif
VOID EFIAPI K60WifiDispatch (K60_RC_START Start)
{
  if (!Start || mRcStarted) return;
  mRcStarted = mRcActive = TRUE;
#if MONDRIAN_WIFI_ITS_DIAG
  Start (RcIo, ItsRead);
#else
  Start (RcIo);
#endif
  mRcActive = FALSE;
}
#endif

UINT32 EFIAPI K60SafeRead (UINTN Address)
{
  return !mProbeFault && K60Allowed (Address) && K60Mapped (Address, FALSE) ? K60ProbeLoad (Address) : MAX_UINT32;
}

BOOLEAN EFIAPI K60EveryFrame (UINT32 Panel, UINT32 Previous, UINT32 RdHz)
{
  if (mArAttempted || Panel != 0x42020a || !K60_AR_ELIGIBLE (Previous) ||
      RdHz < 58 || RdHz > 62) return FALSE;
  mArAttempted = TRUE;
  STATIC CONST UINT16 Off[] = K60_DISP_CC_OFFSETS;
  for (UINTN I = 0; I < ARRAY_SIZE (Off); I++) {
    UINT32 V = K60SafeRead (0xaf00000 + Off[I]);
    if ((V & 0x80000001) != (I ? 1U : 0x80000000U)) return FALSE;
  }
  if (mProbeFault || !K60Mapped (K60_AR_REG, TRUE) || K60SafeRead (0xae00000) != 0x80050000 ||
      K60SafeRead (0xae36284) != 1 || K60SafeRead (0xae36288) != 0x180064 ||
      K60SafeRead (0xae3628c) != 0xfff0 || K60SafeRead (K60_AR_REG) != Previous)
    return FALSE;
  __asm__ volatile ("dsb sy" ::: "memory");
  return K60ProbeStore (K60_AR_REG, K60_AR_ONE) == K60_AR_REG;
}
#include <Protocol/BlockIo.h>
#include <IndustryStandard/Acpi.h>
STATIC_ASSERT (OFFSET_OF (EFI_SYSTEM_TABLE, ConfigurationTable) == 0x70, "ST config");
STATIC_ASSERT (OFFSET_OF (EFI_SYSTEM_TABLE, NumberOfTableEntries) == 0x68, "ST count");
STATIC_ASSERT (OFFSET_OF (EFI_BOOT_SERVICES, CloseEvent) == 0x70, "BS close");
STATIC_ASSERT (OFFSET_OF (EFI_BOOT_SERVICES, AllocatePages) == 0x28, "BS pages");
STATIC_ASSERT (OFFSET_OF (EFI_RUNTIME_SERVICES, UpdateCapsule) == 0x70, "RT capsule");
STATIC_ASSERT (sizeof (EFI_SYSTEM_TABLE) == 0x78, "ST length");
STATIC_ASSERT (sizeof (EFI_LOADED_IMAGE_PROTOCOL) == 96 && sizeof (EFI_BLOCK_IO_MEDIA) == 48 &&
               sizeof (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL) == 80 && sizeof (EFI_ACPI_DESCRIPTION_HEADER) == 36, "ABI");
#endif

//
// Maximum number of characters to print to serial (UINT8s) and to console if
// available (as UINT16s)
//
#define MAX_PRINT_CHARS  100

UINTN                   mMaxExceptionNumber                           = MAX_AARCH64_EXCEPTION;
EFI_EXCEPTION_CALLBACK  mExceptionHandlers[MAX_AARCH64_EXCEPTION + 1] = { 0 };
PHYSICAL_ADDRESS        mExceptionVectorAlignmentMask                 = ARM_VECTOR_TABLE_ALIGNMENT;

#define EL0_STACK_SIZE  EFI_PAGES_TO_SIZE(2)
STATIC UINTN  mNewStackBase[EL0_STACK_SIZE / sizeof (UINTN)];

STATIC CHAR8  *mExceptionTypeString[] = {
  "Synchronous",
  "IRQ",
  "FIQ",
  "SError"
};

STATIC BOOLEAN  mRecursiveException;

/**
  Decodes and logs the fault cause of an Instruction or Data Abort
  by mapping the Fault Status Code bits [5:0] of the ISS field to
  a human-readable description.

  @param[in]  AbortType  Null-terminated string identifying the abort
                         type (e.g., "Instruction Abort", "Data Abort").
  @param[in]  Iss        The Instruction Specific Syndrome (ISS) field
                         extracted from ESR_ELx. Bits [5:0] are used as
                         the Fault Status Code (IFSC/DFSC).
**/
STATIC
VOID
DescribeInstructionOrDataAbort (
  IN CHAR8  *AbortType,
  IN UINTN  Iss
  )
{
  CHAR8  *AbortCause;

  switch (Iss & 0x3f) {
    case 0x0: AbortCause = "Address size fault, zeroth level of translation or translation table base register";
      break;
    case 0x1: AbortCause = "Address size fault, first level";
      break;
    case 0x2: AbortCause = "Address size fault, second level";
      break;
    case 0x3: AbortCause = "Address size fault, third level";
      break;
    case 0x4: AbortCause = "Translation fault, zeroth level";
      break;
    case 0x5: AbortCause = "Translation fault, first level";
      break;
    case 0x6: AbortCause = "Translation fault, second level";
      break;
    case 0x7: AbortCause = "Translation fault, third level";
      break;
    case 0x9: AbortCause = "Access flag fault, first level";
      break;
    case 0xa: AbortCause = "Access flag fault, second level";
      break;
    case 0xb: AbortCause = "Access flag fault, third level";
      break;
    case 0xd: AbortCause = "Permission fault, first level";
      break;
    case 0xe: AbortCause = "Permission fault, second level";
      break;
    case 0xf: AbortCause = "Permission fault, third level";
      break;
    case 0x10: AbortCause = "Synchronous external abort";
      break;
    case 0x18: AbortCause = "Synchronous parity error on memory access";
      break;
    case 0x11: AbortCause = "Asynchronous external abort";
      break;
    case 0x19: AbortCause = "Asynchronous parity error on memory access";
      break;
    case 0x14: AbortCause = "Synchronous external abort on translation table walk, zeroth level";
      break;
    case 0x15: AbortCause = "Synchronous external abort on translation table walk, first level";
      break;
    case 0x16: AbortCause = "Synchronous external abort on translation table walk, second level";
      break;
    case 0x17: AbortCause = "Synchronous external abort on translation table walk, third level";
      break;
    case 0x1c: AbortCause = "Synchronous parity error on memory access on translation table walk, zeroth level";
      break;
    case 0x1d: AbortCause = "Synchronous parity error on memory access on translation table walk, first level";
      break;
    case 0x1e: AbortCause = "Synchronous parity error on memory access on translation table walk, second level";
      break;
    case 0x1f: AbortCause = "Synchronous parity error on memory access on translation table walk, third level";
      break;
    case 0x21: AbortCause = "Alignment fault";
      break;
    case 0x22: AbortCause = "Debug event";
      break;
    case 0x30: AbortCause = "TLB conflict abort";
      break;
    case 0x33:
    case 0x34: AbortCause = "IMPLEMENTATION DEFINED";
      break;
    case 0x35:
    case 0x36: AbortCause = "Domain fault";
      break;
    default: AbortCause = "";
      break;
  }

  DEBUG ((DEBUG_ERROR, "\n%a: %a\n", AbortType, AbortCause));
}

/**
  Decodes and logs the cause of an AArch64 exception by inspecting the
  Exception Class (EC) field of the Exception Syndrome Register (ESR_ELx).
  For Instruction and Data Aborts, delegates to
  DescribeInstructionOrDataAbort () for further ISS decoding.

  @param[in]  Esr  The 64-bit value of ESR_ELx captured at the time of
                   the exception. Bits [31:26] are used as the Exception
                   Class (EC) and bits [24:0] as the Instruction Specific
                   Syndrome (ISS).
**/
STATIC
VOID
DescribeExceptionSyndrome (
  IN UINT64  Esr
  )
{
  CHAR8  *Message;
  UINTN  Ec;
  UINTN  Iss;

  Ec  = Esr >> 26;
  Iss = Esr & 0x00ffffff;

  switch (Ec) {
    case 0x15: Message = "SVC executed in AArch64";
      break;
    case 0x20:
    case 0x21: DescribeInstructionOrDataAbort ("Instruction abort", Iss);
      return;
    case 0x22: Message = "PC alignment fault";
      break;
    case 0x23: Message = "SP alignment fault";
      break;
    case 0x24:
    case 0x25: DescribeInstructionOrDataAbort ("Data abort", Iss);
      return;
    default: return;
  }

  DEBUG ((DEBUG_ERROR, "\n %a \n", Message));
}

/**
  Returns a pointer to the filename component of a full file path by
  scanning backwards for the last '/' or '\\' path separator.
  If no separator is found, the original string is returned as-is.

  @param[in]  FullName  Null-terminated ASCII string containing the full
                        file path to extract the base name from.

  @retval  Pointer to the base filename within FullName. This is not a
           newly allocated string — the returned pointer references
           memory within the original FullName buffer.
**/
STATIC
CONST CHAR8 *
BaseName (
  IN  CONST CHAR8  *FullName
  )
{
  CONST CHAR8  *Str;

  Str = FullName + AsciiStrLen (FullName);

  while (--Str > FullName) {
    if ((*Str == '/') || (*Str == '\\')) {
      return Str + 1;
    }
  }

  return Str;
}

/**
  Register EL0 stack and perform architecture specific configuration to ensure
  exceptions are routed to correct EL.

  @param[in]  VectorBaseAddress  Base address of the exception vector table
                                 to be configured.

  @retval  EFI_SUCCESS  Vector environment configured successfully.
**/
EFI_STATUS
ArchVectorConfig (
  IN  UINTN  VectorBaseAddress
  )
{
  UINTN  HcrReg;

  // Round down sp by 16 bytes alignment
  RegisterEl0Stack (
    (VOID *)(((UINTN)mNewStackBase + EL0_STACK_SIZE) & ~0xFULL)
    );

  if (ArmReadCurrentEL () == AARCH64_EL2) {
    HcrReg = ArmReadHcr ();

    // Trap General Exceptions. All exceptions that would be routed to EL1 are routed to EL2
    HcrReg |= ARM_HCR_TGE;

    ArmWriteHcr (HcrReg);
  }

  return EFI_SUCCESS;
}

/**
  Common C-level exception handler dispatched from ASM exception entry points.
  Invokes a registered handler for the given ExceptionType if one exists,
  otherwise dumps the CPU context. Asserts on unknown exception types.

  @param[in]      ExceptionType  AArch64 exception type or interrupt vector number.
  @param[in,out]  SystemContext  Saved CPU context at the time of the exception.
**/
VOID
EFIAPI
CommonCExceptionHandler (
  IN     EFI_EXCEPTION_TYPE  ExceptionType,
  IN OUT EFI_SYSTEM_CONTEXT  SystemContext
  )
{
#if MONDRIAN_WIN11_INSTALL
  if (ExceptionType == EXCEPT_AARCH64_SYNCHRONOUS_EXCEPTIONS) {
    EFI_SYSTEM_CONTEXT_AARCH64 *C = SystemContext.SystemContextAArch64;
#if MONDRIAN_WIFI
    BOOLEAN Wr = (C->ESR & BIT6) != 0;
#if MONDRIAN_WIFI_ITS_DIAG
    if (!Wr && (C->ELR == (UINTN)ItsLoad32 || C->ELR == (UINTN)ItsLoad64) &&
        ((C->ESR >> 26) & 63) == 0x25 && !(C->ESR & BIT7) &&
        ((C->ESR & BIT10) || C->FAR == C->X0) &&
        ItsWidth (C->X0) == (C->ELR == (UINTN)ItsLoad64 ? 8U : 4U)) {
      mRcAbort = TRUE;
      C->ELR += 4;
      return;
    }
#endif
    if (C->ELR == (Wr ? (UINTN)RcStore : (UINTN)RcLoad) &&
        ((C->ESR >> 26) & 63) == 0x25 && !(C->ESR & BIT7) &&
        ((C->ESR & BIT10) || C->FAR == C->X0) && RcAllowed (C->X0, Wr)) {
      mRcAbort = TRUE;
      C->ELR += 4;
      return;
    }
#endif
    if (C->ELR == (UINTN)K60ProbeLoad && ((C->ESR >> 26) & 63) == 0x25 &&
        !(C->ESR & (BIT6 | BIT7)) && ((C->ESR & BIT10) || C->FAR == C->X0) && K60Allowed (C->X0)) {
      mProbeFault = TRUE;
      C->X0 = MAX_UINT32;
      C->ELR += 4;
      return;
    }
    if (C->ELR == (UINTN)K60ProbeStore && ((C->ESR >> 26) & 63) == 0x25 &&
        (C->ESR & (BIT6 | BIT7)) == BIT6 && C->X0 == K60_AR_REG &&
        C->X1 == K60_AR_ONE && ((C->ESR & BIT10) || C->FAR == K60_AR_REG)) {
      mProbeFault = TRUE;
      C->X0 = 0;
      C->ELR += 4;
      return;
    }
  }
#endif
  if ((UINTN)ExceptionType <= mMaxExceptionNumber) {
    if (mExceptionHandlers[ExceptionType] != NULL) {
      mExceptionHandlers[ExceptionType](ExceptionType, SystemContext);
      return;
    }
  } else {
    DEBUG ((DEBUG_ERROR, "Unknown exception type %d\n", ExceptionType));
    ASSERT (FALSE);
  }

  DumpCpuContext (ExceptionType, SystemContext);
}

//
// CpuExceptionHandler Implementation
//

/**
  Dumps the full AArch64 CPU context to serial and ConOut on an unexpected
  exception, then asserts and halts. Detects recursive calls and short-circuits
  to a minimal serial write followed by CpuDeadLoop ().

  Do not allocate memory or perform complex operations from within this function.

  @param[in]      ExceptionType  AArch64 exception type or interrupt vector number.
  @param[in,out]  SystemContext  Saved CPU context at the time of the exception.
**/
VOID
DumpCpuContext (
  IN     EFI_EXCEPTION_TYPE  ExceptionType,
  IN OUT EFI_SYSTEM_CONTEXT  SystemContext
  )
{
  CHAR8   Buffer[MAX_PRINT_CHARS];
  CHAR16  UnicodeBuffer[MAX_PRINT_CHARS];
  UINTN   CharCount;
  INT32   Offset;

  if (mRecursiveException) {
    STATIC CHAR8 CONST  Message[] = "\nRecursive exception occurred while dumping the CPU state\n";
    SerialPortWrite ((UINT8 *)Message, sizeof Message - 1);
    CpuDeadLoop ();
  }

  mRecursiveException = TRUE;

#if defined (MONDRIAN_WIN11_INSTALL) && MONDRIAN_WIN11_INSTALL
  // Do not walk a foreign loader's FP chain or follow an unmapped fetch.
  // Keep the original serial log and send saved registers directly to ConOut.
  if (ExceptionType == EXCEPT_AARCH64_SYNCHRONOUS_EXCEPTIONS) {
    STATIC volatile BOOLEAN Reporting;
    if (Reporting) CpuDeadLoop ();
    Reporting=TRUE;
    EFI_SYSTEM_CONTEXT_AARCH64 *C = SystemContext.SystemContextAArch64;
    UINT32 Ec = (UINT32)(C->ESR >> 26) & 63;
    UINT32 Fsc = (UINT32)C->ESR & 63;
    BOOLEAN Data = (Ec == 0x24 || Ec == 0x25);
    BOOLEAN Fetch = (Ec == 0x20 || Ec == 0x21);
    CONST CHAR8 *Kind = Fetch ? "INSTRUCTION ABORT" : Data ? "DATA ABORT" :
                        Ec == 0x22 ? "PC ALIGNMENT" : Ec == 0x26 ? "SP ALIGNMENT" :
                        Ec == 0x3c ? "BRK" : "SYNCHRONOUS";
    CONST CHAR8 *Cause = (Fsc >> 2) == 3 ? "PERMISSION" :
                         (Fsc >> 2) == 1 ? "TRANSLATION" :
                         (Fsc >> 2) == 2 ? "ACCESS FLAG" :
                         Fsc == 0x21 ? "ALIGNMENT" : Fsc == 0x10 ? "EXTERNAL" : "OTHER";
    UINT64 Sctlr = ArmReadSctlr ();
    UINT64 El;
    __asm__ volatile ("mrs %0, CurrentEL" : "=r" (El));
#define K60_LINE(...) do { \
    CharCount = AsciiSPrint (Buffer, sizeof (Buffer), __VA_ARGS__); \
    SerialPortWrite ((UINT8 *)Buffer, CharCount); \
    UnicodeSPrintAsciiFormat (UnicodeBuffer, sizeof (UnicodeBuffer), "%a", Buffer); \
    if (gST && gST->Hdr.Signature==EFI_SYSTEM_TABLE_SIGNATURE && gST->BootServices && \
        gST->ConOut && gST->ConOut->OutputString) LogToConsole (UnicodeBuffer); \
  } while (FALSE)
    K60_LINE ("\r\nK60 USB | EL%u %a\r\n", (UINT32)(El >> 2), Kind);
    K60_LINE ("ESR %08x  EC %02x\r\n", (UINT32)C->ESR, Ec);
    K60_LINE ("ELR %016lx\r\n", C->ELR);
    K60_LINE ("FAR %016lx%a\r\n", C->FAR, (!Fetch && !Data) || (C->ESR & BIT10) ? " (?)" : "");
    if (Fetch || Data) {
      K60_LINE ("FSC %02x %a %a\r\n", Fsc, Cause, Fetch ? "FETCH" : (C->ESR & BIT6) ? "WRITE" : "READ");
    }
    K60_LINE ("SP  %016lx\r\nLR  %016lx\r\n", C->SP, C->LR);
    K60_LINE ("FP  %016lx\r\nPST %016lx\r\n", C->FP, C->SPSR);
    K60_LINE ("X0  %016lx\r\nX1  %016lx\r\n", C->X0, C->X1);
    K60_LINE ("X2  %016lx\r\nX3  %016lx\r\n", C->X2, C->X3);
    K60_LINE ("SCTLR %016lx WXN %u\r\n", Sctlr, (UINT32)((Sctlr >> 19) & 1));
    K60_LINE ("NX %08x IMG %02x STACK %u\r\n", gDxeMps.NxProtectionPolicy.Data,
              gDxeMps.ImageProtectionPolicy.Data, gDxeMps.CpuStackGuard);
    K60_LINE ("NULL %02x HEAP %02x\r\n", gDxeMps.NullPointerDetectionPolicy.Data,
              gDxeMps.HeapGuardPolicy.Data);
    // Only inspect the already executing page on a same-EL translation
    // data abort in the K60 low DXE heap. Never read FAR or the saved stack.
    if (Ec == 0x25 && (Fsc >> 2) == 1 && C->ELR >= 0xC7000000 &&
        C->ELR < 0xDF000000 && !(C->ELR & 3) && (C->ELR & 4095) >= 8) {
      CONST volatile UINT32 *Pc = (CONST volatile UINT32 *)(UINTN)C->ELR;
      K60_LINE ("PC-8..PC %08x %08x %08x\r\n", Pc[-2], Pc[-1], Pc[0]);
    }
    // No protocol calls or allocation to look up the image.
    if (gST && gST->Hdr.Signature == EFI_SYSTEM_TABLE_SIGNATURE &&
        gST->BootServices && gST->ConfigurationTable && gST->NumberOfTableEntries <= 256) {
      STATIC CONST EFI_GUID Keys[] = { EFI_ACPI_TABLE_GUID, ACPI_TABLE_GUID,
                                       SMBIOS_TABLE_GUID, SMBIOS3_TABLE_GUID, EFI_DEBUG_IMAGE_INFO_TABLE_GUID };
      EFI_DEBUG_IMAGE_INFO_TABLE_HEADER *Debug = NULL;
      UINT32 Seen = 0;
      if (Data && C->FAR == 12) {
        K60_MEDIA *M = K60Lookup ();
        K60_LINE ("X9 %lx X23 %lx X21 %lx\r\n", C->X9, C->X23, C->X21);
        K60_LINE ("BIO COUNT %u\r\n", M ? (UINT32)M->Count : 0);
        if (M && M->Count <= ARRAY_SIZE (M->Slot)) {
          for (UINTN K = 0; K < M->Count; K++) {
            K60_SLOT *S = &M->Slot[K];
            if ((UINTN)S->Io != C->X0 && !S->Boot) continue;
            K60_LINE ("BIO %lx USB%u PART%u BOOT%u\r\n", (UINT64)(UINTN)S->Io, S->Usb, S->Child, S->Boot);
            K60_LINE ("MEDIA %lx BS%u RET%u\r\n", (UINT64)(UINTN)S->Media, S->Size, S->Retired);
          }
        }
      }
      for (UINTN I = 0; I < gST->NumberOfTableEntries; I++) {
        EFI_CONFIGURATION_TABLE *T = &gST->ConfigurationTable[I];
        for (UINTN J = 0; J < ARRAY_SIZE (Keys); J++) {
          if (T->VendorTable && CompareGuid (&T->VendorGuid, &Keys[J])) {
            Seen |= 1U << J;
            if (J == 4) Debug = T->VendorTable;
          }
        }
      }
      K60_LINE ("ST %016lx CFG %02x\r\n", (UINT64)(UINTN)gST, Seen);
      if (Debug && !(Debug->UpdateStatus & EFI_DEBUG_IMAGE_INFO_UPDATE_IN_PROGRESS) &&
          Debug->EfiDebugImageInfoTable && Debug->TableSize <= 512) {
        UINTN Found = 0;
        for (UINTN I = 0; I < Debug->TableSize; I++) {
          EFI_DEBUG_IMAGE_INFO_NORMAL *N = Debug->EfiDebugImageInfoTable[I].NormalImage;
          if (!N || N->ImageInfoType != EFI_DEBUG_IMAGE_INFO_TYPE_NORMAL) continue;
          EFI_LOADED_IMAGE_PROTOCOL *L = N->LoadedImageProtocolInstance;
          if (!L || !L->ImageBase || !L->ImageSize) continue;
          UINT64 Base = (UINTN)L->ImageBase;
          for (UINTN J = 0; J < 2; J++) {
            UINT64 Addr = J ? C->LR : C->ELR;
            if (Addr < Base || Addr - Base >= L->ImageSize || (Found & (1U << J))) continue;
            Found |= 1U << J;
            K60_LINE ("%a %lx +%lx SZ %lx\r\n", J ? "LR" : "PC", Base, Addr - Base, L->ImageSize);
            K60_LINE ("STok %u DEV %u PATH %u\r\n", L->SystemTable == gST,
                      L->DeviceHandle != NULL, L->FilePath != NULL);
          }
        }
        K60_LINE ("IMAGE MASK %x\r\n", (UINT32)Found);
      }
    }
#undef K60_LINE
    CpuDeadLoop ();
    return;
  }
#endif

  CharCount = AsciiSPrint (Buffer, sizeof (Buffer), "\n\n%a Exception at 0x%016lx\n", mExceptionTypeString[ExceptionType], SystemContext.SystemContextAArch64->ELR);
  SerialPortWrite ((UINT8 *)Buffer, CharCount);

  // Prepare a unicode buffer for ConOut, if applicable, in case the buffer
  // gets reused.
  UnicodeSPrintAsciiFormat (UnicodeBuffer, MAX_PRINT_CHARS, Buffer);

  DEBUG_CODE_BEGIN ();
  CHAR8   *Pdb, *PrevPdb;
  UINTN   ImageBase;
  UINTN   PeCoffSizeOfHeader;
  UINT64  *Fp;
  UINT64  RootFp[2];
  UINTN   Idx;

  PrevPdb = Pdb = GetImageName (SystemContext.SystemContextAArch64->ELR, &ImageBase, &PeCoffSizeOfHeader);
  if (Pdb != NULL) {
    DEBUG ((
      DEBUG_ERROR,
      "PC 0x%012lx (0x%012lx+0x%08x) [ 0] %a\n",
      SystemContext.SystemContextAArch64->ELR,
      ImageBase,
      SystemContext.SystemContextAArch64->ELR - ImageBase,
      BaseName (Pdb)
      ));
  } else {
    DEBUG ((DEBUG_ERROR, "PC 0x%012lx\n", SystemContext.SystemContextAArch64->ELR));
  }

  if ((UINT64 *)SystemContext.SystemContextAArch64->FP != 0) {
    Idx = 0;

    RootFp[0] = ((UINT64 *)SystemContext.SystemContextAArch64->FP)[0];
    RootFp[1] = ((UINT64 *)SystemContext.SystemContextAArch64->FP)[1];
    if (RootFp[1] != SystemContext.SystemContextAArch64->LR) {
      RootFp[0] = SystemContext.SystemContextAArch64->FP;
      RootFp[1] = SystemContext.SystemContextAArch64->LR;
    }

    for (Fp = RootFp; Fp[0] != 0; Fp = (UINT64 *)Fp[0]) {
      Pdb = GetImageName (Fp[1], &ImageBase, &PeCoffSizeOfHeader);
      if (Pdb != NULL) {
        if (Pdb != PrevPdb) {
          Idx++;
          PrevPdb = Pdb;
        }

        DEBUG ((
          DEBUG_ERROR,
          "PC 0x%012lx (0x%012lx+0x%08x) [% 2d] %a\n",
          Fp[1],
          ImageBase,
          Fp[1] - ImageBase,
          Idx,
          BaseName (Pdb)
          ));
      } else {
        DEBUG ((DEBUG_ERROR, "PC 0x%012lx\n", Fp[1]));
      }
    }

    PrevPdb = Pdb = GetImageName (SystemContext.SystemContextAArch64->ELR, &ImageBase, &PeCoffSizeOfHeader);
    if (Pdb != NULL) {
      DEBUG ((DEBUG_ERROR, "\n[ 0] %a\n", Pdb));
    }

    Idx = 0;
    for (Fp = RootFp; Fp[0] != 0; Fp = (UINT64 *)Fp[0]) {
      Pdb = GetImageName (Fp[1], &ImageBase, &PeCoffSizeOfHeader);
      if ((Pdb != NULL) && (Pdb != PrevPdb)) {
        DEBUG ((DEBUG_ERROR, "[% 2d] %a\n", ++Idx, Pdb));
        PrevPdb = Pdb;
      }
    }
  }

  DEBUG_CODE_END ();

  DEBUG ((DEBUG_ERROR, "\n  X0 0x%016lx   X1 0x%016lx   X2 0x%016lx   X3 0x%016lx\n", SystemContext.SystemContextAArch64->X0, SystemContext.SystemContextAArch64->X1, SystemContext.SystemContextAArch64->X2, SystemContext.SystemContextAArch64->X3));
  DEBUG ((DEBUG_ERROR, "  X4 0x%016lx   X5 0x%016lx   X6 0x%016lx   X7 0x%016lx\n", SystemContext.SystemContextAArch64->X4, SystemContext.SystemContextAArch64->X5, SystemContext.SystemContextAArch64->X6, SystemContext.SystemContextAArch64->X7));
  DEBUG ((DEBUG_ERROR, "  X8 0x%016lx   X9 0x%016lx  X10 0x%016lx  X11 0x%016lx\n", SystemContext.SystemContextAArch64->X8, SystemContext.SystemContextAArch64->X9, SystemContext.SystemContextAArch64->X10, SystemContext.SystemContextAArch64->X11));
  DEBUG ((DEBUG_ERROR, " X12 0x%016lx  X13 0x%016lx  X14 0x%016lx  X15 0x%016lx\n", SystemContext.SystemContextAArch64->X12, SystemContext.SystemContextAArch64->X13, SystemContext.SystemContextAArch64->X14, SystemContext.SystemContextAArch64->X15));
  DEBUG ((DEBUG_ERROR, " X16 0x%016lx  X17 0x%016lx  X18 0x%016lx  X19 0x%016lx\n", SystemContext.SystemContextAArch64->X16, SystemContext.SystemContextAArch64->X17, SystemContext.SystemContextAArch64->X18, SystemContext.SystemContextAArch64->X19));
  DEBUG ((DEBUG_ERROR, " X20 0x%016lx  X21 0x%016lx  X22 0x%016lx  X23 0x%016lx\n", SystemContext.SystemContextAArch64->X20, SystemContext.SystemContextAArch64->X21, SystemContext.SystemContextAArch64->X22, SystemContext.SystemContextAArch64->X23));
  DEBUG ((DEBUG_ERROR, " X24 0x%016lx  X25 0x%016lx  X26 0x%016lx  X27 0x%016lx\n", SystemContext.SystemContextAArch64->X24, SystemContext.SystemContextAArch64->X25, SystemContext.SystemContextAArch64->X26, SystemContext.SystemContextAArch64->X27));
  DEBUG ((DEBUG_ERROR, " X28 0x%016lx   FP 0x%016lx   LR 0x%016lx  \n", SystemContext.SystemContextAArch64->X28, SystemContext.SystemContextAArch64->FP, SystemContext.SystemContextAArch64->LR));

  /* We save these as 128bit numbers, but have to print them as two 64bit numbers,
     so swap the 64bit words to correctly represent a 128bit number.  */
  DEBUG ((DEBUG_ERROR, "\n  V0 0x%016lx %016lx   V1 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V0[1], SystemContext.SystemContextAArch64->V0[0], SystemContext.SystemContextAArch64->V1[1], SystemContext.SystemContextAArch64->V1[0]));
  DEBUG ((DEBUG_ERROR, "  V2 0x%016lx %016lx   V3 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V2[1], SystemContext.SystemContextAArch64->V2[0], SystemContext.SystemContextAArch64->V3[1], SystemContext.SystemContextAArch64->V3[0]));
  DEBUG ((DEBUG_ERROR, "  V4 0x%016lx %016lx   V5 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V4[1], SystemContext.SystemContextAArch64->V4[0], SystemContext.SystemContextAArch64->V5[1], SystemContext.SystemContextAArch64->V5[0]));
  DEBUG ((DEBUG_ERROR, "  V6 0x%016lx %016lx   V7 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V6[1], SystemContext.SystemContextAArch64->V6[0], SystemContext.SystemContextAArch64->V7[1], SystemContext.SystemContextAArch64->V7[0]));
  DEBUG ((DEBUG_ERROR, "  V8 0x%016lx %016lx   V9 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V8[1], SystemContext.SystemContextAArch64->V8[0], SystemContext.SystemContextAArch64->V9[1], SystemContext.SystemContextAArch64->V9[0]));
  DEBUG ((DEBUG_ERROR, " V10 0x%016lx %016lx  V11 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V10[1], SystemContext.SystemContextAArch64->V10[0], SystemContext.SystemContextAArch64->V11[1], SystemContext.SystemContextAArch64->V11[0]));
  DEBUG ((DEBUG_ERROR, " V12 0x%016lx %016lx  V13 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V12[1], SystemContext.SystemContextAArch64->V12[0], SystemContext.SystemContextAArch64->V13[1], SystemContext.SystemContextAArch64->V13[0]));
  DEBUG ((DEBUG_ERROR, " V14 0x%016lx %016lx  V15 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V14[1], SystemContext.SystemContextAArch64->V14[0], SystemContext.SystemContextAArch64->V15[1], SystemContext.SystemContextAArch64->V15[0]));
  DEBUG ((DEBUG_ERROR, " V16 0x%016lx %016lx  V17 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V16[1], SystemContext.SystemContextAArch64->V16[0], SystemContext.SystemContextAArch64->V17[1], SystemContext.SystemContextAArch64->V17[0]));
  DEBUG ((DEBUG_ERROR, " V18 0x%016lx %016lx  V19 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V18[1], SystemContext.SystemContextAArch64->V18[0], SystemContext.SystemContextAArch64->V19[1], SystemContext.SystemContextAArch64->V19[0]));
  DEBUG ((DEBUG_ERROR, " V20 0x%016lx %016lx  V21 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V20[1], SystemContext.SystemContextAArch64->V20[0], SystemContext.SystemContextAArch64->V21[1], SystemContext.SystemContextAArch64->V21[0]));
  DEBUG ((DEBUG_ERROR, " V22 0x%016lx %016lx  V23 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V22[1], SystemContext.SystemContextAArch64->V22[0], SystemContext.SystemContextAArch64->V23[1], SystemContext.SystemContextAArch64->V23[0]));
  DEBUG ((DEBUG_ERROR, " V24 0x%016lx %016lx  V25 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V24[1], SystemContext.SystemContextAArch64->V24[0], SystemContext.SystemContextAArch64->V25[1], SystemContext.SystemContextAArch64->V25[0]));
  DEBUG ((DEBUG_ERROR, " V26 0x%016lx %016lx  V27 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V26[1], SystemContext.SystemContextAArch64->V26[0], SystemContext.SystemContextAArch64->V27[1], SystemContext.SystemContextAArch64->V27[0]));
  DEBUG ((DEBUG_ERROR, " V28 0x%016lx %016lx  V29 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V28[1], SystemContext.SystemContextAArch64->V28[0], SystemContext.SystemContextAArch64->V29[1], SystemContext.SystemContextAArch64->V29[0]));
  DEBUG ((DEBUG_ERROR, " V30 0x%016lx %016lx  V31 0x%016lx %016lx\n", SystemContext.SystemContextAArch64->V30[1], SystemContext.SystemContextAArch64->V30[0], SystemContext.SystemContextAArch64->V31[1], SystemContext.SystemContextAArch64->V31[0]));

  DEBUG ((DEBUG_ERROR, "\n  SP 0x%016lx  ELR 0x%016lx  SPSR 0x%08lx  FPSR 0x%08lx\n ESR 0x%08lx          FAR 0x%016lx\n", SystemContext.SystemContextAArch64->SP, SystemContext.SystemContextAArch64->ELR, SystemContext.SystemContextAArch64->SPSR, SystemContext.SystemContextAArch64->FPSR, SystemContext.SystemContextAArch64->ESR, SystemContext.SystemContextAArch64->FAR));

  DEBUG ((DEBUG_ERROR, "\n ESR : EC 0x%02x  IL 0x%x  ISS 0x%08x\n", (SystemContext.SystemContextAArch64->ESR & 0xFC000000) >> 26, (SystemContext.SystemContextAArch64->ESR >> 25) & 0x1, SystemContext.SystemContextAArch64->ESR & 0x1FFFFFF));

  DescribeExceptionSyndrome (SystemContext.SystemContextAArch64->ESR);

  DEBUG ((DEBUG_ERROR, "\nStack dump:\n"));
  for (Offset = -256; Offset < 256; Offset += 32) {
    DEBUG ((
      DEBUG_ERROR,
      "%c %013lx: %016lx %016lx %016lx %016lx\n",
      Offset == 0 ? '>' : ' ',
      SystemContext.SystemContextAArch64->SP + Offset,
      *(UINT64 *)(SystemContext.SystemContextAArch64->SP + Offset),
      *(UINT64 *)(SystemContext.SystemContextAArch64->SP + Offset + 8),
      *(UINT64 *)(SystemContext.SystemContextAArch64->SP + Offset + 16),
      *(UINT64 *)(SystemContext.SystemContextAArch64->SP + Offset + 24)
      ));
  }

  // Attempt to print that we had a synchronous exception to ConOut.  We do
  // this after the serial logging as ConOut's logging is more complex and we
  // aren't guaranteed to succeed.
  LogToConsole (UnicodeBuffer);

  ASSERT (FALSE);
  CpuDeadLoop ();
}

/**
Initializes all CPU exceptions entries and provides the default exception handlers.

Caller should try to get an array of interrupt and/or exception vectors that are in use and need to
persist by EFI_VECTOR_HANDOFF_INFO defined in PI 1.3 specification.
If caller cannot get reserved vector list or it does not exists, set VectorInfo to NULL.
If VectorInfo is not NULL, the exception vectors will be initialized per vector attribute accordingly.

@param[in]  VectorInfo    Pointer to reserved vector list.

@retval EFI_SUCCESS           CPU Exception Entries have been successfully initialized
                              with default exception handlers.
@retval EFI_INVALID_PARAMETER VectorInfo includes the invalid content if VectorInfo is not NULL.
@retval EFI_UNSUPPORTED       This function is not supported.

**/
EFI_STATUS
EFIAPI
InitializeCpuExceptionHandlers (
  IN EFI_VECTOR_HANDOFF_INFO  *VectorInfo OPTIONAL
  )
{
  UINT64  VectorBase;

  // use VBAR to point to where our exception handlers are

  // The vector table must be aligned for the architecture.  If this
  // assertion fails ensure the appropriate FFS alignment is in effect,
  // which can be accomplished by ensuring the proper Align=X statement
  // in the platform packaging rules.  For AArch64 Align=4K is required.
  // Align=Auto can be used but this is known to cause an issue with
  // populating the reset vector area for encapsulated FVs.
  ASSERT (((UINTN)ExceptionHandlersStart & mExceptionVectorAlignmentMask) == 0);

  VectorBase = (UINT64)(UINTN)ExceptionHandlersStart;

  // call the architecture-specific routine to prepare for the new vector
  // configuration to take effect
  ArchVectorConfig ((UINTN)VectorBase);

  ArmWriteVBar ((UINTN)VectorBase);

  return EFI_SUCCESS;
}

/**
Registers a function to be called from the processor exception handler. (On AArch64 this only
provides exception handlers, not interrupt handling which is provided through the Hardware Interrupt
Protocol.)

This function registers and enables the handler specified by ExceptionHandler for a processor
interrupt or exception type specified by ExceptionType. If ExceptionHandler is NULL, then the
handler for the processor interrupt or exception type specified by ExceptionType is uninstalled.
The installed handler is called once for each processor interrupt or exception.
NOTE: This function should be invoked after InitializeCpuExceptionHandlers() is invoked,
otherwise EFI_UNSUPPORTED returned.

@param[in]  ExceptionType     Defines which interrupt or exception to hook.
@param[in]  ExceptionHandler  A pointer to a function of type EFI_CPU_INTERRUPT_HANDLER that is called
when a processor interrupt occurs. If this parameter is NULL, then the handler
will be uninstalled.

@retval EFI_SUCCESS           The handler for the processor interrupt was successfully installed or uninstalled.
@retval EFI_ALREADY_STARTED   ExceptionHandler is not NULL, and a handler for ExceptionType was
previously installed.
@retval EFI_INVALID_PARAMETER ExceptionHandler is NULL, and a handler for ExceptionType was not
previously installed.
@retval EFI_UNSUPPORTED       The interrupt specified by ExceptionType is not supported,
or this function is not supported.
**/
EFI_STATUS
EFIAPI
RegisterCpuInterruptHandler (
  IN EFI_EXCEPTION_TYPE         ExceptionType,
  IN EFI_CPU_INTERRUPT_HANDLER  ExceptionHandler
  )
{
  if ((UINTN)ExceptionType > mMaxExceptionNumber) {
    return EFI_UNSUPPORTED;
  }

  if ((ExceptionHandler != NULL) && (mExceptionHandlers[ExceptionType] != NULL)) {
    return EFI_ALREADY_STARTED;
  }

  mExceptionHandlers[ExceptionType] = ExceptionHandler;

  return EFI_SUCCESS;
}

/**
  Setup separate stacks for certain exception handlers.
  If the input Buffer and BufferSize are both NULL, use global variable if possible.

  @param[in]       Buffer        Point to buffer used to separate exception stack.
  @param[in, out]  BufferSize    On input, it indicates the byte size of Buffer.
                                 If the size is not enough, the return status will
                                 be EFI_BUFFER_TOO_SMALL, and output BufferSize
                                 will be the size it needs.

  @retval EFI_SUCCESS             The stacks are assigned successfully.
  @retval EFI_UNSUPPORTED         This function is not supported.
  @retval EFI_BUFFER_TOO_SMALL    This BufferSize is too small.
**/
EFI_STATUS
EFIAPI
InitializeSeparateExceptionStacks (
  IN     VOID   *Buffer,
  IN OUT UINTN  *BufferSize
  )
{
  return EFI_SUCCESS;
}
