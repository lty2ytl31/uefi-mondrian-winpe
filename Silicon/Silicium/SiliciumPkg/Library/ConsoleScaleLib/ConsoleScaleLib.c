/** @file
  Scale a console region without changing the framebuffer mode.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/ConsoleScaleLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/GraphicsOutput.h>

#define SCALE_ROWS_PER_BLIT  16

VOID
EFIAPI
ScaleConsoleRegion (
  IN UINTN  FirstColumn,
  IN UINTN  FirstRow,
  IN UINTN  Columns,
  IN UINTN  Rows
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Source;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Stripe;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Black = { 0, 0, 0, 0 };
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *Console;
  EFI_STATUS                     Status;
  UINTN                          ScreenWidth;
  UINTN                          ScreenHeight;
  UINTN                          ConsoleColumns;
  UINTN                          ConsoleRows;
  UINTN                          SourceWidth;
  UINTN                          SourceHeight;
  UINTN                          SourceX;
  UINTN                          SourceY;
  UINTN                          Width;
  UINTN                          Height;
  UINTN                          X;
  UINTN                          Y;

  Console = gST->ConOut;
  if ((Console == NULL) || (Console->Mode == NULL) || (Columns == 0) || (Rows == 0) ||
      EFI_ERROR (Console->QueryMode (Console, Console->Mode->Mode, &ConsoleColumns, &ConsoleRows)) ||
      (FirstColumn >= ConsoleColumns) || (Columns > ConsoleColumns - FirstColumn) ||
      (FirstRow >= ConsoleRows) || (Rows > ConsoleRows - FirstRow))
  {
    return;
  }

  Status = gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID **)&Gop);
  if (EFI_ERROR (Status) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL)) {
    return;
  }

  ScreenWidth  = Gop->Mode->Info->HorizontalResolution;
  ScreenHeight = Gop->Mode->Info->VerticalResolution;
  if ((ConsoleColumns > ScreenWidth / EFI_GLYPH_WIDTH) || (ConsoleRows > ScreenHeight / EFI_GLYPH_HEIGHT)) {
    return;
  }

  SourceWidth  = Columns * EFI_GLYPH_WIDTH;
  SourceHeight = Rows * EFI_GLYPH_HEIGHT;
  SourceX = (ScreenWidth - ConsoleColumns * EFI_GLYPH_WIDTH) / 2 + FirstColumn * EFI_GLYPH_WIDTH;
  SourceY = (ScreenHeight - ConsoleRows * EFI_GLYPH_HEIGHT) / 2 + FirstRow * EFI_GLYPH_HEIGHT;

  // Fit the native panel inside the display with a small margin for the bezel.
  Width  = MIN (ScreenWidth - ScreenWidth / 16, (ScreenHeight - ScreenHeight / 8) * SourceWidth / SourceHeight);
  Height = Width * SourceHeight / SourceWidth;
  if ((Width <= SourceWidth) || (Height <= SourceHeight)) {
    return;
  }

  Source = AllocatePool (SourceWidth * SourceHeight * sizeof (*Source));
  if (Source == NULL) {
    return;
  }

  Stripe = AllocatePool (Width * SCALE_ROWS_PER_BLIT * sizeof (*Stripe));
  if (Stripe == NULL) {
    FreePool (Source);
    return;
  }

  Console->EnableCursor (Console, FALSE);
  Status = Gop->Blt (Gop, Source, EfiBltVideoToBltBuffer, SourceX, SourceY, 0, 0, SourceWidth, SourceHeight, 0);
  if (!EFI_ERROR (Status)) {
    X = (ScreenWidth - Width) / 2;
    Y = (ScreenHeight - Height) / 2;
    Gop->Blt (Gop, &Black, EfiBltVideoFill, 0, 0, 0, 0, ScreenWidth, ScreenHeight, 0);
    for (UINTN Row = 0; Row < Height; Row += SCALE_ROWS_PER_BLIT) {
      UINTN Lines = MIN (SCALE_ROWS_PER_BLIT, Height - Row);

      for (UINTN Line = 0; Line < Lines; Line++) {
        CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL *SourceLine = Source + ((Row + Line) * SourceHeight / Height) * SourceWidth;

        for (UINTN Column = 0; Column < Width; Column++) {
          Stripe[Line * Width + Column] = SourceLine[Column * SourceWidth / Width];
        }
      }

      Status = Gop->Blt (Gop, Stripe, EfiBltBufferToVideo, 0, 0, X, Y + Row, Width, Lines, 0);
      if (EFI_ERROR (Status)) {
        break;
      }
    }
  }

  FreePool (Stripe);
  FreePool (Source);
}
