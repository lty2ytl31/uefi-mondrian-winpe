// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef MONDRIAN_BANKS_H_
#define MONDRIAN_BANKS_H_

#include <Base.h>

#define MONDRIAN_MAX_RANGES  40
#define MONDRIAN_BANKS       5
#define MONDRIAN_STAGING     0xA8300000ULL
#define MONDRIAN_SPLASH      0xB8000000ULL
#define DDR_MARKER_TRUST_UI  BIT0
#define DDR_MARKER_RAMOOPS   BIT1

// Keep the two firmware handoff boundaries callable under CLANGPDB LTO.
// The host test executes their actual instructions from the linked images.
#ifdef __clang__
#define DDR_HANDOFF  __attribute__((noinline))
#else
#define DDR_HANDOFF
#endif

typedef struct {
  UINT64  Base;
  UINT64  End;  // Exclusive
} DDR_SPAN;

typedef struct {
  UINT32    Count;
  UINT32    Reserved;
  DDR_SPAN  Ranges[MONDRIAN_MAX_RANGES];
} DDR_LIST;

// The SEC constructor copies this snapshot into a GUID HOB after MMU setup.
typedef struct {
  UINT32    Result;
  UINT32    Tuples;
  DDR_SPAN  Banks[MONDRIAN_BANKS];
  DDR_LIST  Usable;
  UINT32    Markers;
  CHAR8     Rejected[44]; // Bounded copy, not a pointer to ABL's tree.
  UINT32    PanelHint; // exact live FDT token only, never authorization
  UINT32    PanelReserved;
#if MONDRIAN_KPRB
  CHAR8     PanelArg[96];
#endif
} MONDRIAN_DDR_MAP;

enum {
  DdrUnknown,
  DdrFull,
  DdrInvalidFdt,
  DdrWrongBanks,
  DdrBadReservations,
  DdrMapLimit
};

UINT32
MondrianReadBanks (
  IN  CONST VOID        *Fdt,
  IN  UINTN             Available,
  OUT MONDRIAN_DDR_MAP  *Map,
  OUT DDR_LIST          *Extra
  );

#endif
