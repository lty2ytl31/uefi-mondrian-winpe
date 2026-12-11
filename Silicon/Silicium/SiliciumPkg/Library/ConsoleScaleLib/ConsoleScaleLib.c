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

STATIC
UINTN
GetTextWidth (
  IN CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Source,
  IN UINTN                               Stride,
  IN UINTN                               Height
  )
{
  UINTN  Width;

  Width = 0;
  for (UINTN Row = 0; Row < Height; Row++) {
    for (UINTN Column = Stride; Column > Width; Column--) {
      CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Pixel = Source + Row * Stride + Column - 1;

      if ((Pixel->Red | Pixel->Green | Pixel->Blue) != 0) {
        Width = Column;
        break;
      }
    }
  }

  return ALIGN_VALUE (Width, EFI_GLYPH_WIDTH);
}

STATIC
VOID
ScaleRegion (
  IN UINTN    FirstColumn,
  IN UINTN    FirstRow,
  IN UINTN    Columns,
  IN UINTN    Rows,
  IN BOOLEAN  TrimText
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
  UINTN                          SourceStride;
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

  SourceStride = Columns * EFI_GLYPH_WIDTH;
  SourceHeight = Rows * EFI_GLYPH_HEIGHT;
  SourceX = (ScreenWidth - ConsoleColumns * EFI_GLYPH_WIDTH) / 2 + FirstColumn * EFI_GLYPH_WIDTH;
  SourceY = (ScreenHeight - ConsoleRows * EFI_GLYPH_HEIGHT) / 2 + FirstRow * EFI_GLYPH_HEIGHT;

  Source = AllocatePool (SourceStride * SourceHeight * sizeof (*Source));
  if (Source == NULL) {
    return;
  }

  Console->EnableCursor (Console, FALSE);
  Status = Gop->Blt (Gop, Source, EfiBltVideoToBltBuffer, SourceX, SourceY, 0, 0, SourceStride, SourceHeight, 0);
  if (EFI_ERROR (Status)) {
    goto FreeSource;
  }

  SourceWidth = TrimText ? GetTextWidth (Source, SourceStride, SourceHeight) : SourceStride;
  if (SourceWidth == 0) {
    goto FreeSource;
  }

  // Fit the native panel inside the display with a small margin for the bezel.
  Width  = MIN (ScreenWidth - ScreenWidth / 16, (ScreenHeight - ScreenHeight / 8) * SourceWidth / SourceHeight);
  Height = Width * SourceHeight / SourceWidth;
  if ((Width <= SourceWidth) || (Height <= SourceHeight)) {
    goto FreeSource;
  }

  Stripe = AllocatePool (Width * SCALE_ROWS_PER_BLIT * sizeof (*Stripe));
  if (Stripe == NULL) {
    goto FreeSource;
  }

  X = (ScreenWidth - Width) / 2;
  Y = (ScreenHeight - Height) / 2;
  Status = Gop->Blt (Gop, &Black, EfiBltVideoFill, 0, 0, 0, 0, ScreenWidth, ScreenHeight, 0);
  if (!EFI_ERROR (Status)) {
    for (UINTN Row = 0; Row < Height; Row += SCALE_ROWS_PER_BLIT) {
      UINTN Lines = MIN (SCALE_ROWS_PER_BLIT, Height - Row);

      for (UINTN Line = 0; Line < Lines; Line++) {
        CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL *SourceLine = Source + ((Row + Line) * SourceHeight / Height) * SourceStride;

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

FreeSource:
  FreePool (Source);
}

VOID
EFIAPI
ScaleConsoleRegion (
  IN UINTN  FirstColumn,
  IN UINTN  FirstRow,
  IN UINTN  Columns,
  IN UINTN  Rows
  )
{
  ScaleRegion (FirstColumn, FirstRow, Columns, Rows, FALSE);
}

VOID
EFIAPI
ScaleConsoleText (
  IN UINTN  Columns,
  IN UINTN  Rows
  )
{
  ScaleRegion (0, 0, Columns, Rows, TRUE);
}
