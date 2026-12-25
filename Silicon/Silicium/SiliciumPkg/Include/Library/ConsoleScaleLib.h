/** @file
  Display a text console region at a larger size through GOP.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef CONSOLE_SCALE_LIB_H_
#define CONSOLE_SCALE_LIB_H_

VOID
EFIAPI
ScaleConsoleRegion (
  IN UINTN  FirstColumn,
  IN UINTN  FirstRow,
  IN UINTN  Columns,
  IN UINTN  Rows
  );

/**
  Enlarge text on a black background, starting at console row and column zero.
  Exclude blank columns on the right when fitting it to the screen.
**/
VOID
EFIAPI
ScaleConsoleText (
  IN UINTN  Columns,
  IN UINTN  Rows
  );

#endif
