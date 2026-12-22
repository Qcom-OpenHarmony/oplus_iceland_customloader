/*
 * Lightweight UEFI GOP rendering module with 0/90/180/270 rotation mapping,
 * scalable 8x16 ASCII bitmap text, filled rectangles, and embedded image blitting.
 *
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#ifndef _CUSTOM_GOP_GFX_H_
#define _CUSTOM_GOP_GFX_H_

#include <Uefi.h>
#include <Protocol/GraphicsOutput.h>

typedef struct {
  UINT32 Width;
  UINT32 Height;
  CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Pixels;
} CUSTOM_GOP_IMAGE;

typedef struct {
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
  UINT32 NativeWidth;
  UINT32 NativeHeight;
  UINT32 LogicalWidth;
  UINT32 LogicalHeight;
  UINT32 RotationDeg;
  EFI_GRAPHICS_PIXEL_FORMAT PixelFormat;
  BOOLEAN Ready;
} CUSTOM_GOP_CTX;

EFI_STATUS
CustomGopInit (OUT CUSTOM_GOP_CTX *Ctx, IN UINT32 RotationDeg);

VOID
CustomGopClear (
  IN CUSTOM_GOP_CTX *Ctx,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  );

EFI_STATUS
CustomGopFillRect (
  IN CUSTOM_GOP_CTX *Ctx,
  IN UINT32 X,
  IN UINT32 Y,
  IN UINT32 W,
  IN UINT32 H,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  );

EFI_STATUS
CustomGopDrawRectBorder (
  IN CUSTOM_GOP_CTX *Ctx,
  IN UINT32 X,
  IN UINT32 Y,
  IN UINT32 W,
  IN UINT32 H,
  IN UINT32 Thickness,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  );

EFI_STATUS
CustomGopDrawCharScaled (
  IN CUSTOM_GOP_CTX *Ctx,
  IN UINT32 X,
  IN UINT32 Y,
  IN CHAR8 Ch,
  IN UINT32 Scale,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL FgColor,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL BgColor
  );

EFI_STATUS
CustomGopDrawStringScaled (
  IN CUSTOM_GOP_CTX *Ctx,
  IN UINT32 X,
  IN UINT32 Y,
  IN CONST CHAR8 *Str,
  IN UINT32 Scale,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL FgColor,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL BgColor
  );

UINT32
CustomGopMeasureStringWidth (IN CONST CHAR8 *Str, IN UINT32 Scale);

EFI_STATUS
CustomGopDrawImage (
  IN CUSTOM_GOP_CTX *Ctx,
  IN CONST CUSTOM_GOP_IMAGE *Image,
  IN UINT32 DestX,
  IN UINT32 DestY,
  IN UINT32 Scale
  );

CONST CHAR8 *
CustomGopPixelFormatName (IN EFI_GRAPHICS_PIXEL_FORMAT Format);

#endif /* _CUSTOM_GOP_GFX_H_ */
