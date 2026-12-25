/** @file
  Dark minimalist GOP card-based Boot Manager Menu for Redmi K60.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef K60_MODERN_MENU_H_
#define K60_MODERN_MENU_H_

#include <Protocol/GraphicsOutput.h>

typedef enum {
  K60IconGeneric = 0,
  K60IconWindows,
  K60IconUsb,
  K60IconUfs,
  K60IconFastboot,
  K60IconRestart,
  K60IconPower
} K60_MENU_ICON;

STATIC EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *mK60Canvas       = NULL;
STATIC UINT32                         mK60CanvasWidth   = 0;
STATIC UINT32                         mK60CanvasHeight  = 0;
STATIC BOOLEAN                        mK60ModernActive  = FALSE;

#if MONDRIAN_SMMU_INVENTORY
STATIC UINTN mInventoryPage, mInventoryPages;
STATIC BOOLEAN mSmallConsole;
STATIC BOOLEAN mBrowse = TRUE; // multi-page snapshot until Power returns to cards

STATIC __attribute__((noinline)) VOID InventoryScroll (BOOLEAN Next)
{
  if (mInventoryPages > 1)
    mInventoryPage = (mInventoryPage + (Next ? 1 : mInventoryPages-1)) % mInventoryPages;
}
#endif

// ASCII 32..126, 5 vertical columns, bit 0 at top.
STATIC CONST UINT8 mK60Font[95][5] = {
  {0,0,0,0,0},         {0,0,95,0,0},        {0,7,0,7,0},         {20,127,20,127,20},
  {36,42,127,42,18},   {35,19,8,100,98},    {54,73,85,34,80},    {0,0,7,0,0},
  {0,28,34,65,0},      {0,65,34,28,0},      {20,8,62,8,20},      {8,8,62,8,8},
  {0,64,48,0,0},       {8,8,8,8,8},         {0,96,96,0,0},       {32,16,8,4,2},
  {62,81,73,69,62},    {0,66,127,64,0},     {98,81,73,73,70},    {34,65,73,73,54},
  {24,20,18,127,16},   {39,69,69,69,57},    {60,74,73,73,48},    {1,113,9,5,3},
  {54,73,73,73,54},    {6,73,73,41,30},     {0,54,54,0,0},       {0,64,54,0,0},
  {8,20,34,65,0},      {20,20,20,20,20},    {0,65,34,20,8},      {2,1,81,9,6},
  {62,65,93,85,30},    {126,9,9,9,126},     {127,73,73,73,54},   {62,65,65,65,34},
  {127,65,65,34,28},   {127,73,73,73,65},   {127,9,9,9,1},       {62,65,73,73,58},
  {127,8,8,8,127},     {0,65,127,65,0},     {32,64,65,63,1},     {127,8,20,34,65},
  {127,64,64,64,64},   {127,2,12,2,127},    {127,4,8,16,127},    {62,65,65,65,62},
  {127,9,9,9,6},       {62,65,81,33,94},    {127,9,25,41,70},    {38,73,73,73,50},
  {1,1,127,1,1},       {63,64,64,64,63},    {31,32,64,32,31},    {127,32,24,32,127},
  {99,20,8,20,99},     {3,4,120,4,3},       {97,81,73,69,67},    {0,127,65,65,0},
  {2,4,8,16,32},       {0,65,65,127,0},     {4,2,1,2,4},         {64,64,64,64,64},
  {0,1,2,0,0},         {32,84,84,84,120},   {127,72,68,68,56},   {56,68,68,68,40},
  {56,68,68,72,127},   {56,84,84,84,24},    {8,126,9,1,2},       {12,82,82,82,62},
  {127,8,4,4,120},     {0,68,125,64,0},     {32,64,68,61,0},     {127,16,40,68,0},
  {0,65,127,64,0},     {124,4,24,4,120},    {124,8,4,4,120},     {56,68,68,68,56},
  {124,20,20,20,8},    {8,20,20,24,124},    {124,8,4,4,8},       {72,84,84,84,36},
  {4,63,68,64,32},     {60,64,64,32,124},   {28,32,64,32,28},    {60,64,48,64,60},
  {68,40,16,40,68},    {12,80,80,80,60},    {68,100,84,76,68},   {0,8,54,65,0},
  {0,0,127,0,0},       {0,65,54,8,0},       {8,4,8,16,8}
};

STATIC
EFI_GRAPHICS_OUTPUT_BLT_PIXEL
K60Rgb (
  IN UINT8  R,
  IN UINT8  G,
  IN UINT8  B
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Px;

  Px.Blue     = B;
  Px.Green    = G;
  Px.Red      = R;
  Px.Reserved = 0;
  return Px;
}

STATIC
VOID
K60BlendPixel (
  IN INTN                           X,
  IN INTN                           Y,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color,
  IN UINT8                          Alpha
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Dst;
  UINT32                         Inv;

  if (X < 0 || Y < 0 || X >= (INTN)mK60CanvasWidth || Y >= (INTN)mK60CanvasHeight) {
    return;
  }

  Dst = &mK60Canvas[(UINTN)Y * mK60CanvasWidth + (UINTN)X];
  if (Alpha == 255) {
    *Dst = Color;
    return;
  }

  Inv        = 255 - Alpha;
  Dst->Red   = (UINT8)((Color.Red   * Alpha + Dst->Red   * Inv) / 255);
  Dst->Green = (UINT8)((Color.Green * Alpha + Dst->Green * Inv) / 255);
  Dst->Blue  = (UINT8)((Color.Blue  * Alpha + Dst->Blue  * Inv) / 255);
}

STATIC
VOID
K60FillRect (
  IN INTN                           X,
  IN INTN                           Y,
  IN INTN                           W,
  IN INTN                           H,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN  X0 = MAX (X, 0);
  INTN  Y0 = MAX (Y, 0);
  INTN  X1 = MIN (X + W, (INTN)mK60CanvasWidth);
  INTN  Y1 = MIN (Y + H, (INTN)mK60CanvasHeight);

  for (INTN Py = Y0; Py < Y1; Py++) {
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Row = &mK60Canvas[(UINTN)Py * mK60CanvasWidth];
    for (INTN Px = X0; Px < X1; Px++) {
      Row[Px] = Color;
    }
  }
}

STATIC
BOOLEAN
K60InRoundedRect (
  IN INTN  Px,
  IN INTN  Py,
  IN INTN  X,
  IN INTN  Y,
  IN INTN  W,
  IN INTN  H,
  IN INTN  R
  )
{
  INTN  Dx = 0;
  INTN  Dy = 0;

  if (Px < X || Px >= X + W || Py < Y || Py >= Y + H) {
    return FALSE;
  }

  if (Px < X + R) {
    Dx = (X + R) - Px;
  } else if (Px >= X + W - R) {
    Dx = Px - (X + W - R - 1);
  }

  if (Py < Y + R) {
    Dy = (Y + R) - Py;
  } else if (Py >= Y + H - R) {
    Dy = Py - (Y + H - R - 1);
  }

  if (Dx == 0 || Dy == 0) {
    return TRUE;
  }

  return (Dx * Dx + Dy * Dy) <= (R * R);
}

STATIC
VOID
K60DrawCard (
  IN INTN                           X,
  IN INTN                           Y,
  IN INTN                           W,
  IN INTN                           H,
  IN INTN                           R,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fill,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Border,
  IN INTN                           BorderW,
  IN BOOLEAN                        HasAccent,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Accent,
  IN INTN                           AccentW
  )
{
  INTN  X0 = MAX (X, 0);
  INTN  Y0 = MAX (Y, 0);
  INTN  X1 = MIN (X + W, (INTN)mK60CanvasWidth);
  INTN  Y1 = MIN (Y + H, (INTN)mK60CanvasHeight);
  INTN  InnerR = MAX (R - BorderW, 1);

  for (INTN Py = Y0; Py < Y1; Py++) {
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Row = &mK60Canvas[(UINTN)Py * mK60CanvasWidth];
    for (INTN Px = X0; Px < X1; Px++) {
      if (!K60InRoundedRect (Px, Py, X, Y, W, H, R)) {
        continue;
      }

      if (HasAccent && (Px < X + AccentW)) {
        Row[Px] = Accent;
      } else if ((BorderW > 0) &&
                 !K60InRoundedRect (Px, Py, X + BorderW, Y + BorderW, W - 2 * BorderW, H - 2 * BorderW, InnerR))
      {
        Row[Px] = Border;
      } else {
        Row[Px] = Fill;
      }
    }
  }
}

STATIC
VOID
K60DrawCircleRing (
  IN INTN                           Cx,
  IN INTN                           Cy,
  IN INTN                           OuterR,
  IN INTN                           InnerR,
  IN BOOLEAN                        GapTop,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN  O2 = OuterR * OuterR;
  INTN  I2 = InnerR * InnerR;

  for (INTN Dy = -OuterR; Dy <= OuterR; Dy++) {
    for (INTN Dx = -OuterR; Dx <= OuterR; Dx++) {
      INTN  D2 = Dx * Dx + Dy * Dy;
      if (D2 > O2 || D2 < I2) {
        continue;
      }

      if (GapTop && (Dy < 0) && (Dx > -OuterR / 2) && (Dx < OuterR / 2)) {
        continue;
      }

      K60BlendPixel (Cx + Dx, Cy + Dy, Color, 255);
    }
  }
}

STATIC
VOID
K60DrawLine (
  IN INTN                           X0,
  IN INTN                           Y0,
  IN INTN                           X1,
  IN INTN                           Y1,
  IN INTN                           Thickness,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN  Dx    = (X1 >= X0) ? (X1 - X0) : (X0 - X1);
  INTN  Dy    = (Y1 >= Y0) ? (Y1 - Y0) : (Y0 - Y1);
  INTN  Steps = MAX (Dx, Dy);
  INTN  Half  = Thickness / 2;

  if (Steps == 0) {
    K60FillRect (X0 - Half, Y0 - Half, Thickness, Thickness, Color);
    return;
  }

  for (INTN I = 0; I <= Steps; I++) {
    INTN  Px = X0 + (X1 - X0) * I / Steps;
    INTN  Py = Y0 + (Y1 - Y0) * I / Steps;
    K60FillRect (Px - Half, Py - Half, Thickness, Thickness, Color);
  }
}

STATIC
VOID
K60DrawIcon (
  IN K60_MENU_ICON                  Icon,
  IN INTN                           Cx,
  IN INTN                           Cy,
  IN INTN                           Size,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN  Half = Size / 2;
  INTN  T    = MAX (Size / 12, 3);

  switch (Icon) {
    case K60IconWindows:
    {
      INTN  Gap = MAX (Size / 12, 4);
      INTN  Box = (Size - Gap) / 2;
      INTN  X0  = Cx - Half;
      INTN  Y0  = Cy - Half;
      K60FillRect (X0, Y0, Box, Box, Color);
      K60FillRect (X0 + Box + Gap, Y0, Box, Box, Color);
      K60FillRect (X0, Y0 + Box + Gap, Box, Box, Color);
      K60FillRect (X0 + Box + Gap, Y0 + Box + Gap, Box, Box, Color);
      break;
    }

    case K60IconUsb:
    {
      INTN  BodyW = Size * 56 / 100;
      INTN  BodyH = Size * 58 / 100;
      INTN  PlugW = Size * 36 / 100;
      INTN  PlugH = Size * 28 / 100;
      INTN  Bx    = Cx - BodyW / 2;
      INTN  By    = Cy - Size * 10 / 100;
      INTN  Px    = Cx - PlugW / 2;
      INTN  Py    = By - PlugH + T;
      K60FillRect (Px, Py, PlugW, T, Color);
      K60FillRect (Px, Py, T, PlugH, Color);
      K60FillRect (Px + PlugW - T, Py, T, PlugH, Color);
      K60FillRect (Bx, By, BodyW, T, Color);
      K60FillRect (Bx, By + BodyH - T, BodyW, T, Color);
      K60FillRect (Bx, By, T, BodyH, Color);
      K60FillRect (Bx + BodyW - T, By, T, BodyH, Color);
      K60FillRect (Cx - PlugW / 4, Py + PlugH / 3, T, T, Color);
      K60FillRect (Cx + PlugW / 4 - T, Py + PlugH / 3, T, T, Color);
      break;
    }

    case K60IconUfs:
    {
      INTN  Box = Size * 58 / 100;
      INTN  X0  = Cx - Box / 2;
      INTN  Y0  = Cy - Box / 2;
      INTN  Pin = Size * 18 / 100;
      // Chip outline
      K60FillRect (X0, Y0, Box, T, Color);
      K60FillRect (X0, Y0 + Box - T, Box, T, Color);
      K60FillRect (X0, Y0, T, Box, Color);
      K60FillRect (X0 + Box - T, Y0, T, Box, Color);
      // Inner die
      K60FillRect (Cx - Box / 5, Cy - Box / 5, Box * 2 / 5, Box * 2 / 5, Color);
      // Pins on 4 sides
      for (INTN K = -1; K <= 1; K++) {
        INTN  Off = K * (Box / 3);
        K60FillRect (Cx + Off - T / 2, Y0 - Pin, T, Pin, Color);
        K60FillRect (Cx + Off - T / 2, Y0 + Box, T, Pin, Color);
        K60FillRect (X0 - Pin, Cy + Off - T / 2, Pin, T, Color);
        K60FillRect (X0 + Box, Cy + Off - T / 2, Pin, T, Color);
      }
      break;
    }

    case K60IconFastboot:
    {
      INTN  Pw = Size * 58 / 100;
      INTN  Ph = Size * 92 / 100;
      INTN  X0 = Cx - Pw / 2;
      INTN  Y0 = Cy - Ph / 2;
      // Phone body outline
      K60FillRect (X0, Y0, Pw, T, Color);
      K60FillRect (X0, Y0 + Ph - T, Pw, T, Color);
      K60FillRect (X0, Y0, T, Ph, Color);
      K60FillRect (X0 + Pw - T, Y0, T, Ph, Color);
      // Lightning bolt
      K60DrawLine (Cx + Pw / 10, Cy - Ph / 4, Cx - Pw / 6, Cy + T / 2, T, Color);
      K60DrawLine (Cx - Pw / 6, Cy + T / 2, Cx + Pw / 6, Cy + T / 2, T, Color);
      K60DrawLine (Cx + Pw / 6, Cy + T / 2, Cx - Pw / 10, Cy + Ph / 4, T, Color);
      break;
    }

    case K60IconRestart:
    {
      INTN  R = Size * 42 / 100;
      K60DrawCircleRing (Cx, Cy, R, R - T, TRUE, Color);
      // Arrow head at top-right
      K60DrawLine (Cx + R / 2, Cy - R + T, Cx + R / 2 - R / 3, Cy - R + T, T, Color);
      K60DrawLine (Cx + R / 2, Cy - R + T, Cx + R / 2, Cy - R + T + R / 3, T, Color);
      break;
    }

    case K60IconPower:
    {
      INTN  R = Size * 42 / 100;
      K60DrawCircleRing (Cx, Cy + T, R, R - T, TRUE, Color);
      K60FillRect (Cx - T / 2, Cy - R - T, T, R, Color);
      break;
    }

    default:
    {
      INTN  Box = Size * 72 / 100;
      INTN  X0  = Cx - Box / 2;
      INTN  Y0  = Cy - Box / 2;
      K60FillRect (X0, Y0, Box, T, Color);
      K60FillRect (X0, Y0 + Box - T, Box, T, Color);
      K60FillRect (X0, Y0, T, Box, Color);
      K60FillRect (X0 + Box - T, Y0, T, Box, Color);
      K60DrawLine (X0 + Box / 4, Cy - Box / 6, X0 + Box / 2, Cy, T, Color);
      K60DrawLine (X0 + Box / 2, Cy, X0 + Box / 4, Cy + Box / 6, T, Color);
      break;
    }
  }
}

STATIC
VOID
K60DrawString (
  IN INTN                           X,
  IN INTN                           Y,
  IN CONST CHAR16                   *Str,
  IN INTN                           Scale,
  IN BOOLEAN                        Bold,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color,
  IN INTN                           MaxX
  )
{
  INTN  CurX   = X;
  INTN  Adv    = Scale * 6;
  INTN  BoldPx = Bold ? MAX (Scale / 3, 1) : 0;

  if (Str == NULL || Scale <= 0) {
    return;
  }

  for (UINTN I = 0; Str[I] != L'\0'; I++) {
    CHAR16  Ch = Str[I];
    if (CurX + Scale * 5 > MaxX) {
      break;
    }

    if (Ch >= 32 && Ch <= 126) {
      CONST UINT8  *Cols = mK60Font[Ch - 32];
      for (INTN C = 0; C < 5; C++) {
        UINT8  Bits = Cols[C];
        if (Bits == 0) {
          continue;
        }
        for (INTN R = 0; R < 7; R++) {
          if ((Bits & (1U << R)) != 0) {
            K60FillRect (CurX + C * Scale, Y + R * Scale, Scale + BoldPx, Scale, Color);
          }
        }
      }
    }

    CurX += Adv;
  }
}

STATIC
K60_MENU_ICON
K60ClassifyItem (
  IN  CONST CHAR16  *Label,
  OUT CONST CHAR16  **Subtitle
  )
{
  *Subtitle = NULL;
  if (Label == NULL) {
    return K60IconGeneric;
  }

  if (StrCmp (Label, L"Windows Boot Manager") == 0) {
    *Subtitle = L"UFS - K60BOOT";
    return K60IconWindows;
  }

  if (StrCmp (Label, L"BYDJ PE") == 0) {
    *Subtitle = L"UFS - WinPE";
    return K60IconWindows;
  }

  if (StrCmp (Label, L"UFS EFI Boot") == 0) {
    *Subtitle = L"UFS - K60BOOT";
    return K60IconGeneric;
  }

  if (StrnCmp (Label, L"USB boot:", ARRAY_SIZE (L"USB boot:") - 1) == 0) {
    *Subtitle = L"USB Storage";
    return K60IconUsb;
  }

  if (StrStr (Label, L"USB") != NULL) {
    return K60IconUsb;
  }

  if (StrStr (Label, L"UFS") != NULL) {
    return K60IconUfs;
  }

  if (StrStr (Label, L"Fastboot") != NULL) {
    return K60IconFastboot;
  }

  if (StrStr (Label, L"Restart") != NULL) {
    return K60IconRestart;
  }

  if (StrStr (Label, L"Power off") != NULL) {
    return K60IconPower;
  }

  return K60IconGeneric;
}

STATIC
BOOLEAN
DrawK60ModernMenu (
  IN BOOT_MENU_POPUP_DATA  *BootMenuData
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop = NULL;
  EFI_STATUS                    Status;
  UINT32                        W;
  UINT32                        H;

#if MONDRIAN_SMMU_INVENTORY
  mSmallConsole = FALSE;
#endif
  if (BootMenuData == NULL || BootMenuData->ItemCount == 0) {
    return FALSE;
  }

  Status = gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID **)&Gop);
  if (EFI_ERROR (Status) || Gop == NULL) {
    Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  }

  if (EFI_ERROR (Status) || Gop == NULL || Gop->Mode == NULL || Gop->Mode->Info == NULL) {
    return FALSE;
  }

  W = Gop->Mode->Info->HorizontalResolution;
  H = Gop->Mode->Info->VerticalResolution;
#if MONDRIAN_SMMU_INVENTORY
  // Only an initially unsupported small display may use the text path.
  mSmallConsole = !mK60ModernActive && W && H && (W < 360 || H < 480);
#endif
  if (W < 360 || H < 480 || (UINTN)W > MAX_UINTN / sizeof (*mK60Canvas) / H) {
    return FALSE;
  }

  if (mK60Canvas == NULL || mK60CanvasWidth != W || mK60CanvasHeight != H) {
    if (mK60Canvas != NULL) {
      FreePool (mK60Canvas);
      mK60Canvas = NULL;
    }

    mK60Canvas = AllocatePool ((UINTN)W * (UINTN)H * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
    if (mK60Canvas == NULL) {
      return FALSE;
    }

    mK60CanvasWidth  = W;
    mK60CanvasHeight = H;
  }

  // OLED dark minimalist card palette
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  BgColor        = K60Rgb (11, 14, 20);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  DividerColor   = K60Rgb (33, 38, 45);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  CardBg         = K60Rgb (22, 27, 34);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  CardBorder     = K60Rgb (42, 49, 60);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  SelBg          = K60Rgb (29, 78, 216);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  SelAccent      = K60Rgb (34, 211, 238);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  WhiteText      = K60Rgb (255, 255, 255);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  HeaderText     = K60Rgb (255, 255, 255);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  LightText      = K60Rgb (230, 237, 243);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  MutedText      = K60Rgb (139, 148, 158);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  SubSelText     = K60Rgb (191, 219, 254);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  IconMuted      = K60Rgb (156, 163, 175);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  ChevronColor   = K60Rgb (147, 197, 253);

  // Fill background
  K60FillRect (0, 0, W, H, BgColor);

  // Proportional geometry for 1440x3200 (and scalable to other portrait/landscape sizes)
  INTN  MarginX    = (INTN)W * 7 / 100;
  INTN  CardW      = (INTN)W - 2 * MarginX;
  INTN  TitleScale = MAX ((INTN)W / 140, 3);
  INTN  SubScale   = MAX ((INTN)W / 320, 2);
  INTN  HeaderY    = (INTN)H * 6 / 100;
  INTN  DivTopY    = HeaderY + TitleScale * 7 + SubScale * 7 + (INTN)H * 4 / 100;
  INTN  FooterH    = (INTN)H * 9 / 100;
  INTN  DivBotY    = (INTN)H - FooterH;

  // Header
  K60DrawString (MarginX, HeaderY, L"Redmi K60", TitleScale, TRUE, HeaderText, (INTN)W - MarginX);
  K60DrawString (
    MarginX,
    HeaderY + TitleScale * 7 + SubScale * 4,
    L"UEFI Boot Manager - ARM64",
    SubScale,
    FALSE,
    MutedText,
    (INTN)W - MarginX
    );
#if MONDRIAN_WIFI
  K60_PERF *Perf = NULL;
  if (!EFI_ERROR (gBS->LocateProtocol (&mK60PerfGuid, NULL, (VOID **)&Perf)) &&
      Perf && Perf->WifiLine[0] && DivTopY - HeaderY > TitleScale * 7 + SubScale * 21) {
    K60DrawString (MarginX, DivTopY - SubScale * 9, Perf->WifiLine, SubScale, FALSE,
                   SelAccent, (INTN)W - MarginX);
#if MONDRIAN_WIFI_ITS_DIAG
    // Fit the four rows in the existing whitespace, keeping card geometry.
    if (CardW >= 51 * 6 * SubScale &&
        DivTopY - 27 * SubScale >= HeaderY + TitleScale * 7 + SubScale * 12 &&
        (INTN)H * 4 / 100 >= SubScale * 24) {
      CONST INTN Offset[] = {-27,-18,6,16};
      for (UINTN I = 0; I < 4; ++I) {
        K60DrawString (MarginX, DivTopY + Offset[I] * SubScale,
                       Perf->ItsLine[I], SubScale, FALSE, LightText, (INTN)W - MarginX);
      }
    }
#endif
  }
#endif
  K60FillRect (MarginX, DivTopY, CardW, MAX ((INTN)H / 1200, 2), DividerColor);

  // Card list geometry
  INTN   ListTop   = DivTopY + (INTN)H * 4 / 100;
  INTN   ListBot   = DivBotY - (INTN)H * 3 / 100;
#if MONDRIAN_SMMU_INVENTORY
  // Keep the original diagnostics and footer. Scroll the card viewport
  // normally. Volume keys also cycle snapshots without extra MMIO reads.
  mInventoryPages = 0;
  CONST K60_INVENTORY *Inv = Perf ? Perf->Inventory : NULL;
  INTN Step = SubScale * 11;
  if (Inv && (mBrowse || Inv->Pages == 1) && Inv->Pages && Inv->Pages <= K60_INV_PAGES &&
      CardW >= 51 * 6 * SubScale && ListBot - ListTop >= (K60_INV_ROWS + 7)*Step + 540) {
    mInventoryPages = Inv->Pages;
    mInventoryPage %= mInventoryPages;
    INTN X = MarginX, Y = ListTop + SubScale * 2, Right = (INTN)W - MarginX;
    K60DrawString (X,Y,Inv->Status[mInventoryPage],SubScale,FALSE,SelAccent,Right);
    for (UINTN I=0; I<3; ++I)
      K60DrawString (X,Y+(I+1)*Step,Inv->Details[I],SubScale,FALSE,LightText,Right);
    Y += Step*4 + SubScale*3;
    K60DrawString (X,Y,L"IDX UDRW SID  MASK TYPE CBAR     CBA2R    SCTLR",SubScale,FALSE,MutedText,Right);
    Y += Step;
    for (UINTN I=0; I<K60_INV_ROWS; ++I) {
      CONST CHAR16 *Row = Inv->Rows[mInventoryPage*K60_INV_ROWS+I];
      if (!Row[0]) break;
      EFI_GRAPHICS_OUTPUT_BLT_PIXEL Ink =
        Row[4]=='?' ? K60Rgb (255,184,92) : Row[4]=='U' ? K60Rgb (113,235,176) :
        Row[5]=='D' ? K60Rgb (194,178,255) : (Row[6]=='R'||Row[7]=='W') ? SelAccent : WhiteText;
      K60DrawString (X,Y,Row,SubScale,FALSE,Ink,Right);
      Y += Step;
    }
    K60FillRect (X,Y,CardW,2,DividerColor);
    ListTop = Y + Step;
  }
#endif
  INTN   AvailH    = ListBot - ListTop;
  INTN   CardH     = MAX (MIN ((INTN)H * 9 / 100, 240), 72);
  INTN   Gap       = MAX (CardH / 6, 14);
  INTN   Radius    = MAX (CardH / 8, 12);
  INTN   BorderW   = MAX ((INTN)W / 500, 2);
  INTN   AccentW   = MAX ((INTN)W / 75, 10);
  UINTN  MaxVis    = (UINTN)MAX ((AvailH + Gap) / (CardH + Gap), 1);
  UINTN  First     = 0;

  if (BootMenuData->ItemCount > MaxVis) {
    if (BootMenuData->SelectItem >= MaxVis) {
      First = BootMenuData->SelectItem - MaxVis + 1;
    }

    if (First + MaxVis > BootMenuData->ItemCount) {
      First = BootMenuData->ItemCount - MaxVis;
    }
  }

  UINTN  VisCount  = MIN (BootMenuData->ItemCount - First, MaxVis);
  INTN   ItemScale = MAX ((INTN)W / 240, 2);
  INTN   SubItemSc = MAX ((INTN)W / 380, 2);
  INTN   IconSize  = CardH * 38 / 100;

  for (UINTN I = 0; I < VisCount; I++) {
    UINTN          ItemIdx  = First + I;
    BOOLEAN        Selected = (ItemIdx == BootMenuData->SelectItem);
    INTN           CyTop    = ListTop + (INTN)I * (CardH + Gap);
    EFI_STRING     Label    = HiiGetString (gStringPackHandle, BootMenuData->PtrTokens[ItemIdx], NULL);
#if MONDRIAN_SMMU_INVENTORY
    // Do not confirm a candidate if even its label could not be painted.
    if (!Label || !Label[0]) {
      if (Label) FreePool (Label);
      return FALSE;
    }
#endif
    CONST CHAR16   *Sub     = NULL;
    K60_MENU_ICON  Icon     = K60ClassifyItem (Label, &Sub);

    K60DrawCard (
      MarginX,
      CyTop,
      CardW,
      CardH,
      Radius,
      Selected ? SelBg : CardBg,
      Selected ? SelBg : CardBorder,
      Selected ? 0 : BorderW,
      Selected,
      SelAccent,
      AccentW
      );

    // Icon on left
    INTN  IconCx = MarginX + AccentW + CardH * 46 / 100;
    INTN  IconCy = CyTop + CardH / 2;
    K60DrawIcon (Icon, IconCx, IconCy, IconSize, Selected ? WhiteText : IconMuted);

    // Text
    INTN  TextX = MarginX + AccentW + CardH * 92 / 100;
    INTN  MaxTx = MarginX + CardW - CardH * 45 / 100;
    if (Label != NULL) {
      // Auto-shrink item scale slightly for long labels so nothing clips
      INTN  Len   = (INTN)StrLen (Label);
      INTN  Scale = ItemScale;
      while (Scale > 2 && (Len * Scale * 6) > (MaxTx - TextX)) {
        Scale--;
      }

      if (Sub != NULL) {
        INTN  TotalTextH = Scale * 7 + SubItemSc * 7 + Scale * 3;
        INTN  Ty         = CyTop + (CardH - TotalTextH) / 2;
        K60DrawString (TextX, Ty, Label, Scale, Selected, Selected ? WhiteText : LightText, MaxTx);
        K60DrawString (
          TextX,
          Ty + Scale * 7 + Scale * 3,
          Sub,
          SubItemSc,
          FALSE,
          Selected ? SubSelText : MutedText,
          MaxTx
          );
      } else {
        INTN  Ty = CyTop + (CardH - Scale * 7) / 2;
        K60DrawString (TextX, Ty, Label, Scale, Selected, Selected ? WhiteText : LightText, MaxTx);
      }

      FreePool (Label);
    }

    // Right chevron on selected card
    if (Selected) {
      INTN  ChX = MarginX + CardW - CardH * 28 / 100;
      INTN  ChY = CyTop + CardH / 2;
      INTN  ChS = CardH * 10 / 100;
      INTN  ChT = MAX (BorderW * 2, 4);
      K60DrawLine (ChX - ChS, ChY - ChS, ChX, ChY, ChT, ChevronColor);
      K60DrawLine (ChX, ChY, ChX - ChS, ChY + ChS, ChT, ChevronColor);
    }
  }

  // Footer divider + key hints
  K60FillRect (MarginX, DivBotY, CardW, MAX ((INTN)H / 1200, 2), DividerColor);
  INTN  FootScale = MAX ((INTN)W / 320, 2);
  INTN  PillH     = FootScale * 13;
  INTN  PillY     = DivBotY + (FooterH - PillH) / 2;
  INTN  TextY     = PillY + (PillH - FootScale * 7) / 2;
  INTN  Pill1W    = FootScale * 6 * 7 + FootScale * 8;
  INTN  Pill2W    = FootScale * 6 * 5 + FootScale * 8;
  INTN  GapSmall  = FootScale * 4;
  INTN  GapMid    = FootScale * 12;
  INTN  TotalW    = Pill1W + GapSmall + FootScale * 6 * 4 + GapMid + Pill2W + GapSmall + FootScale * 6 * 6;
  INTN  Fx        = ((INTN)W - TotalW) / 2;

  K60DrawCard (Fx, PillY, Pill1W, PillH, FootScale * 3, BgColor, CardBorder, BorderW, FALSE, BgColor, 0);
  K60DrawString (Fx + FootScale * 4, TextY, L"Vol +/-", FootScale, FALSE, LightText, Fx + Pill1W);
  Fx += Pill1W + GapSmall;
  CONST CHAR16 *MoveLabel = L"Move", *SelectLabel = L"Select";
#if MONDRIAN_SMMU_INVENTORY
  if (mInventoryPages > 1) {
    MoveLabel = L"Page";
    SelectLabel = L"Menu";
  }
#endif
  K60DrawString (Fx, TextY, MoveLabel, FootScale, FALSE, MutedText, (INTN)W);
  Fx += FootScale * 6 * 4 + GapMid;

  K60DrawCard (Fx, PillY, Pill2W, PillH, FootScale * 3, BgColor, CardBorder, BorderW, FALSE, BgColor, 0);
  K60DrawString (Fx + FootScale * 4, TextY, L"Power", FootScale, FALSE, LightText, Fx + Pill2W);
  Fx += Pill2W + GapSmall;
  K60DrawString (Fx, TextY, SelectLabel, FootScale, FALSE, MutedText, (INTN)W);

  // Single atomic blit to framebuffer (tear-free at 60 Hz)
  if (!Gop->Blt || EFI_ERROR (Gop->Blt (Gop, mK60Canvas, EfiBltBufferToVideo, 0, 0, 0, 0, W, H, 0)))
    return FALSE;
  mK60ModernActive = TRUE;
  return TRUE;
}

#endif
