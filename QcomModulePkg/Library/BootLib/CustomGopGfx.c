/*
 * Lightweight UEFI GOP rendering module with 0/90/180/270 rotation mapping,
 * scalable 8x16 ASCII bitmap text, filled rectangles, and embedded image blitting.
 *
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CustomGopGfx.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include "CustomFont8x16.h"

STATIC VOID
MapPoint (
  IN CONST CUSTOM_GOP_CTX *Ctx,
  IN UINT32 Lx,
  IN UINT32 Ly,
  OUT UINT32 *Px,
  OUT UINT32 *Py
  )
{
  switch (Ctx->RotationDeg) {
  case 90:
    *Px = Ctx->NativeWidth - 1U - Ly;
    *Py = Lx;
    break;
  case 180:
    *Px = Ctx->NativeWidth - 1U - Lx;
    *Py = Ctx->NativeHeight - 1U - Ly;
    break;
  case 270:
    *Px = Ly;
    *Py = Ctx->NativeHeight - 1U - Lx;
    break;
  case 0:
  default:
    *Px = Lx;
    *Py = Ly;
    break;
  }
}

STATIC BOOLEAN
MapRect (
  IN CONST CUSTOM_GOP_CTX *Ctx,
  IN UINT32 X,
  IN UINT32 Y,
  IN UINT32 W,
  IN UINT32 H,
  OUT UINT32 *Px,
  OUT UINT32 *Py,
  OUT UINT32 *Pw,
  OUT UINT32 *Ph
  )
{
  if (!Ctx || !Ctx->Ready || W == 0 || H == 0) {
    return FALSE;
  }

  if (X >= Ctx->LogicalWidth || Y >= Ctx->LogicalHeight) {
    return FALSE;
  }

  if (W > Ctx->LogicalWidth - X) {
    W = Ctx->LogicalWidth - X;
  }
  if (H > Ctx->LogicalHeight - Y) {
    H = Ctx->LogicalHeight - Y;
  }
  if (W == 0 || H == 0) {
    return FALSE;
  }

  switch (Ctx->RotationDeg) {
  case 90:
    *Px = Ctx->NativeWidth - Y - H;
    *Py = X;
    *Pw = H;
    *Ph = W;
    break;
  case 180:
    *Px = Ctx->NativeWidth - X - W;
    *Py = Ctx->NativeHeight - Y - H;
    *Pw = W;
    *Ph = H;
    break;
  case 270:
    *Px = Y;
    *Py = Ctx->NativeHeight - X - W;
    *Pw = H;
    *Ph = W;
    break;
  case 0:
  default:
    *Px = X;
    *Py = Y;
    *Pw = W;
    *Ph = H;
    break;
  }

  return TRUE;
}

EFI_STATUS
CustomGopInit (OUT CUSTOM_GOP_CTX *Ctx, IN UINT32 RotationDeg)
{
  EFI_STATUS Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop = NULL;

  if (Ctx == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (Ctx, sizeof (*Ctx));

  if ((RotationDeg != 0) && (RotationDeg != 90) &&
      (RotationDeg != 180) && (RotationDeg != 270)) {
    RotationDeg = 0;
  }

  /* Primary lookup via LocateProtocol as recommended for standalone EFI apps. */
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL,
                                (VOID **)&Gop);
  if ((EFI_ERROR (Status) || Gop == NULL) &&
      (gST != NULL) && (gST->ConsoleOutHandle != NULL)) {
    Status = gBS->HandleProtocol (gST->ConsoleOutHandle,
                                  &gEfiGraphicsOutputProtocolGuid,
                                  (VOID **)&Gop);
  }

  if (EFI_ERROR (Status) || Gop == NULL || Gop->Blt == NULL ||
      Gop->Mode == NULL || Gop->Mode->Info == NULL) {
    DEBUG ((EFI_D_ERROR, "CustomGopInit: GOP unavailable (%r)\n", Status));
    return EFI_ERROR (Status) ? Status : EFI_NOT_FOUND;
  }

  Ctx->Gop = Gop;
  Ctx->NativeWidth = Gop->Mode->Info->HorizontalResolution;
  Ctx->NativeHeight = Gop->Mode->Info->VerticalResolution;
  Ctx->PixelFormat = Gop->Mode->Info->PixelFormat;
  Ctx->RotationDeg = RotationDeg;

  if (Ctx->NativeWidth == 0 || Ctx->NativeHeight == 0) {
    DEBUG ((EFI_D_ERROR, "CustomGopInit: invalid GOP resolution %ux%u\n",
            Ctx->NativeWidth, Ctx->NativeHeight));
    return EFI_UNSUPPORTED;
  }

  if (RotationDeg == 90 || RotationDeg == 270) {
    Ctx->LogicalWidth = Ctx->NativeHeight;
    Ctx->LogicalHeight = Ctx->NativeWidth;
  } else {
    Ctx->LogicalWidth = Ctx->NativeWidth;
    Ctx->LogicalHeight = Ctx->NativeHeight;
  }

  Ctx->Ready = TRUE;
  DEBUG ((EFI_D_INFO,
          "CustomGopInit: native=%ux%u logical=%ux%u rot=%u fmt=%u\n",
          Ctx->NativeWidth, Ctx->NativeHeight,
          Ctx->LogicalWidth, Ctx->LogicalHeight,
          Ctx->RotationDeg, Ctx->PixelFormat));
  return EFI_SUCCESS;
}

VOID
CustomGopClear (
  IN CUSTOM_GOP_CTX *Ctx,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  )
{
  if (!Ctx || !Ctx->Ready) {
    return;
  }

  (VOID)Ctx->Gop->Blt (
      Ctx->Gop, &Color, EfiBltVideoFill,
      0, 0, 0, 0,
      Ctx->NativeWidth, Ctx->NativeHeight, 0);
}

EFI_STATUS
CustomGopFillRect (
  IN CUSTOM_GOP_CTX *Ctx,
  IN UINT32 X,
  IN UINT32 Y,
  IN UINT32 W,
  IN UINT32 H,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  )
{
  UINT32 Px, Py, Pw, Ph;

  if (!MapRect (Ctx, X, Y, W, H, &Px, &Py, &Pw, &Ph)) {
    return EFI_SUCCESS;
  }

  return Ctx->Gop->Blt (
      Ctx->Gop, &Color, EfiBltVideoFill,
      0, 0, Px, Py, Pw, Ph, 0);
}

EFI_STATUS
CustomGopDrawRectBorder (
  IN CUSTOM_GOP_CTX *Ctx,
  IN UINT32 X,
  IN UINT32 Y,
  IN UINT32 W,
  IN UINT32 H,
  IN UINT32 Thickness,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  )
{
  if (!Ctx || !Ctx->Ready || W == 0 || H == 0 || Thickness == 0) {
    return EFI_INVALID_PARAMETER;
  }
  if (Thickness * 2 > W) {
    Thickness = W / 2;
  }
  if (Thickness * 2 > H) {
    Thickness = H / 2;
  }
  if (Thickness == 0) {
    return CustomGopFillRect (Ctx, X, Y, W, H, Color);
  }

  CustomGopFillRect (Ctx, X, Y, W, Thickness, Color);
  CustomGopFillRect (Ctx, X, Y + H - Thickness, W, Thickness, Color);
  CustomGopFillRect (Ctx, X, Y + Thickness, Thickness, H - 2 * Thickness, Color);
  CustomGopFillRect (Ctx, X + W - Thickness, Y + Thickness,
                     Thickness, H - 2 * Thickness, Color);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
BlitLogicalBuffer (
  IN CUSTOM_GOP_CTX *Ctx,
  IN CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL *LogicalBuf,
  IN UINT32 BufW,
  IN UINT32 BufH,
  IN UINT32 DestX,
  IN UINT32 DestY
  )
{
  UINT32 DrawW = BufW;
  UINT32 DrawH = BufH;
  UINT32 Px, Py, Pw, Ph;
  UINT32 Lx, Ly;
  UINT32 RelPx, RelPy;
  UINT32 PhysCount;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *PhysBuf;
  EFI_STATUS Status;

  if (!Ctx || !Ctx->Ready || LogicalBuf == NULL || BufW == 0 || BufH == 0) {
    return EFI_INVALID_PARAMETER;
  }
  if (DestX >= Ctx->LogicalWidth || DestY >= Ctx->LogicalHeight) {
    return EFI_SUCCESS;
  }
  if (DrawW > Ctx->LogicalWidth - DestX) {
    DrawW = Ctx->LogicalWidth - DestX;
  }
  if (DrawH > Ctx->LogicalHeight - DestY) {
    DrawH = Ctx->LogicalHeight - DestY;
  }

  if (!MapRect (Ctx, DestX, DestY, DrawW, DrawH, &Px, &Py, &Pw, &Ph)) {
    return EFI_SUCCESS;
  }

  if (Ctx->RotationDeg == 0 && DrawW == BufW && DrawH == BufH) {
    return Ctx->Gop->Blt (
        Ctx->Gop, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)LogicalBuf,
        EfiBltBufferToVideo, 0, 0, Px, Py, Pw, Ph,
        Pw * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  }

  if (Pw > ((UINT32)0x10000000U / (Ph ? Ph : 1U))) {
    return EFI_OUT_OF_RESOURCES;
  }
  PhysCount = Pw * Ph;
  PhysBuf = AllocatePool (PhysCount * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (PhysBuf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  for (Ly = 0; Ly < DrawH; Ly++) {
    for (Lx = 0; Lx < DrawW; Lx++) {
      UINT32 AbsPx, AbsPy;
      MapPoint (Ctx, DestX + Lx, DestY + Ly, &AbsPx, &AbsPy);
      RelPx = AbsPx - Px;
      RelPy = AbsPy - Py;
      PhysBuf[RelPy * Pw + RelPx] = LogicalBuf[Ly * BufW + Lx];
    }
  }

  Status = Ctx->Gop->Blt (
      Ctx->Gop, PhysBuf, EfiBltBufferToVideo,
      0, 0, Px, Py, Pw, Ph,
      Pw * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));

  FreePool (PhysBuf);
  return Status;
}

EFI_STATUS
CustomGopDrawCharScaled (
  IN CUSTOM_GOP_CTX *Ctx,
  IN UINT32 X,
  IN UINT32 Y,
  IN CHAR8 Ch,
  IN UINT32 Scale,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL FgColor,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL BgColor
  )
{
  UINT32 GlyphIdx;
  UINT32 CellW;
  UINT32 CellH;
  UINT32 Row, Col, Sy, Sx;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Buf;
  EFI_STATUS Status;

  if (!Ctx || !Ctx->Ready || Scale == 0) {
    return EFI_INVALID_PARAMETER;
  }
  if ((UINT8)Ch < CUSTOM_FONT_FIRST_CHAR || (UINT8)Ch > CUSTOM_FONT_LAST_CHAR) {
    Ch = '?';
  }

  GlyphIdx = (UINT32)((UINT8)Ch - CUSTOM_FONT_FIRST_CHAR);
  CellW = CUSTOM_FONT_WIDTH * Scale;
  CellH = CUSTOM_FONT_HEIGHT * Scale;

  Buf = AllocatePool (CellW * CellH * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (Buf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  for (Row = 0; Row < CUSTOM_FONT_HEIGHT; Row++) {
    UINT8 Bits = gCustomFont8x16[GlyphIdx][Row];
    for (Col = 0; Col < CUSTOM_FONT_WIDTH; Col++) {
      EFI_GRAPHICS_OUTPUT_BLT_PIXEL PxColor =
          (Bits & (0x80U >> Col)) ? FgColor : BgColor;
      for (Sy = 0; Sy < Scale; Sy++) {
        UINT32 DstRow = (Row * Scale + Sy) * CellW + (Col * Scale);
        for (Sx = 0; Sx < Scale; Sx++) {
          Buf[DstRow + Sx] = PxColor;
        }
      }
    }
  }

  Status = BlitLogicalBuffer (Ctx, Buf, CellW, CellH, X, Y);
  FreePool (Buf);
  return Status;
}

UINT32
CustomGopMeasureStringWidth (IN CONST CHAR8 *Str, IN UINT32 Scale)
{
  if (Str == NULL || Scale == 0) {
    return 0;
  }
  return (UINT32)AsciiStrLen (Str) * CUSTOM_FONT_WIDTH * Scale;
}

EFI_STATUS
CustomGopDrawStringScaled (
  IN CUSTOM_GOP_CTX *Ctx,
  IN UINT32 X,
  IN UINT32 Y,
  IN CONST CHAR8 *Str,
  IN UINT32 Scale,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL FgColor,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL BgColor
  )
{
  UINT32 CurX = X;
  UINT32 Step;
  EFI_STATUS Status = EFI_SUCCESS;

  if (!Ctx || !Ctx->Ready || Str == NULL || Scale == 0) {
    return EFI_INVALID_PARAMETER;
  }

  Step = CUSTOM_FONT_WIDTH * Scale;
  while (*Str != '\0') {
    if (CurX >= Ctx->LogicalWidth) {
      break;
    }
    Status = CustomGopDrawCharScaled (Ctx, CurX, Y, *Str, Scale, FgColor, BgColor);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    CurX += Step;
    Str++;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
CustomGopDrawImage (
  IN CUSTOM_GOP_CTX *Ctx,
  IN CONST CUSTOM_GOP_IMAGE *Image,
  IN UINT32 DestX,
  IN UINT32 DestY,
  IN UINT32 Scale
  )
{
  UINT32 ScaledW;
  UINT32 ScaledH;
  UINT32 Y, X, Sy, Sx;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *LogicalBuf;
  EFI_STATUS Status;

  if (!Ctx || !Ctx->Ready || Image == NULL || Image->Pixels == NULL ||
      Image->Width == 0 || Image->Height == 0 || Scale == 0) {
    return EFI_INVALID_PARAMETER;
  }

  ScaledW = Image->Width * Scale;
  ScaledH = Image->Height * Scale;

  if (Scale == 1 && Ctx->RotationDeg == 0) {
    return BlitLogicalBuffer (Ctx, Image->Pixels, Image->Width, Image->Height,
                              DestX, DestY);
  }

  if (ScaledW > ((UINT32)0x10000000U / (ScaledH ? ScaledH : 1U))) {
    return EFI_OUT_OF_RESOURCES;
  }
  LogicalBuf = AllocatePool (
      ScaledW * ScaledH * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (LogicalBuf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  for (Y = 0; Y < Image->Height; Y++) {
    for (X = 0; X < Image->Width; X++) {
      EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color = Image->Pixels[Y * Image->Width + X];
      for (Sy = 0; Sy < Scale; Sy++) {
        UINT32 RowOff = (Y * Scale + Sy) * ScaledW + (X * Scale);
        for (Sx = 0; Sx < Scale; Sx++) {
          LogicalBuf[RowOff + Sx] = Color;
        }
      }
    }
  }

  Status = BlitLogicalBuffer (Ctx, LogicalBuf, ScaledW, ScaledH, DestX, DestY);
  FreePool (LogicalBuf);
  return Status;
}

CONST CHAR8 *
CustomGopPixelFormatName (IN EFI_GRAPHICS_PIXEL_FORMAT Format)
{
  switch (Format) {
  case PixelRedGreenBlueReserved8BitPerColor:
    return "RGBX8888";
  case PixelBlueGreenRedReserved8BitPerColor:
    return "BGRX8888";
  case PixelBitMask:
    return "BitMask";
  case PixelBltOnly:
    return "BltOnly";
  default:
    return "Unknown";
  }
}
