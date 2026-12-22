/*
 * Custom Fastboot Menu Renderer (UEFI GOP based, modular & rotation-aware)
 *
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include "AutoGen.h"
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/Board.h>
#include <Library/CustomFbUiConfig.h>
#include <Library/CustomGopGfx.h>
#include <Library/CustomLogoData.h>
#include <Library/DebugLib.h>
#include <Library/DeviceInfo.h>
#include <Library/DrawUI.h>
#include <Library/FastbootMenu.h>
#include <Library/MenuKeysDetection.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Uefi.h>

typedef struct {
  CONST CHAR8 *Label;
  CONST CHAR8 *Detail;
  INTN Action;
} CUSTOM_MENU_ITEM;

STATIC CONST CUSTOM_MENU_ITEM mMenuItems[] = {
  { "Reboot System",        "Cold reset to normal boot",        RESTART  },
  { "Reboot to Bootloader", "Reboot into stock OEM Fastboot",   FASTBOOT },
  { "Reboot to Recovery",   "Reboot into Recovery mode",        RECOVER  },
  { "Power Off",            "Shut down the device",             POWEROFF },
};

STATIC CUSTOM_GOP_CTX mGopCtx;
STATIC CUSTOM_FB_UI_STATUS mUiStatus;
STATIC BOOLEAN mUiStatusValid = FALSE;
STATIC BOOLEAN mUiDrawn = FALSE;
STATIC BOOLEAN mCountdownDrawn = FALSE;
STATIC BOOLEAN mBootingTextDrawn = FALSE;
STATIC UINT32 mLastRemainingSec = 0xFFFFFFFFU;
STATIC UINT32 mSelectedIdx = 0;

/* Cached geometry for the centered OnePlus boot notice UI. */
typedef struct {
  UINT32 Scale;
  UINT32 LineH;
  UINT32 BlockX;
  UINT32 BlockY;
  UINT32 BlockW;
  UINT32 Opt3AY;
  UINT32 BootLineY;
} BOOT_NOTICE_LAYOUT;

STATIC BOOT_NOTICE_LAYOUT mBootLayout;

/* 21x11 pixel-art <!> warning icon matching example.jpg proportions. */
#define WARN_ICON_W 21U
#define WARN_ICON_H 11U
STATIC CONST CHAR8 *mWarnIcon[WARN_ICON_H] = {
  "........#####........",
  ".....##.#####.##.....",
  "....##..#####..##....",
  "...##...#####...##...",
  "..##.....###.....##..",
  ".##......###......##.",
  ".##......###......##.",
  "..##.............##..",
  "...##....###....##...",
  "....##...###...##....",
  ".....##..###..##.....",
};

/* Cached layout coordinates so partial updates avoid full-screen redraws. */
typedef struct {
  UINT32 Pad;
  UINT32 HeaderH;
  UINT32 FooterH;
  UINT32 TitleScale;
  UINT32 SubScale;
  UINT32 BodyScale;
  UINT32 MenuScale;
  UINT32 HintScale;
  UINT32 LogoScale;
  UINT32 InfoX;
  UINT32 InfoY;
  UINT32 InfoW;
  UINT32 InfoH;
  UINT32 BadgeX;
  UINT32 BadgeY;
  UINT32 BadgeW;
  UINT32 BadgeH;
  UINT32 MenuX;
  UINT32 MenuY;
  UINT32 MenuW;
  UINT32 MenuItemH;
  UINT32 MenuGap;
} UI_LAYOUT;

STATIC UI_LAYOUT mLayout;

STATIC UINT32
ClampScale (IN UINT32 Desired, IN UINT32 MaxChars, IN UINT32 AvailWidth)
{
  UINT32 Scale = Desired;
  if (Scale == 0) {
    Scale = 1;
  }
  while (Scale > 1 && (MaxChars * 8U * Scale) > AvailWidth) {
    Scale--;
  }
  return Scale;
}

STATIC VOID
ComputeLayout (VOID)
{
  UINT32 W = mGopCtx.LogicalWidth;
  UINT32 H = mGopCtx.LogicalHeight;
  UINT32 Pad = (W >= 1600) ? 48U : (W >= 900 ? 28U : 16U);
  UINT32 InnerW = (W > 2 * Pad) ? (W - 2 * Pad) : W;
  UINT32 LogoScale = CUSTOM_FB_LOGO_SCALE;
  UINT32 HeaderH;
  UINT32 FooterH;
  UINT32 BodyScale;
  UINT32 MenuScale;
  UINT32 LineH;
  UINT32 CurY;

  if (W >= 1800 && H >= 1200 && LogoScale == 1 && gCustomLogo.Width <= 128) {
    LogoScale = 2;
  }

  mLayout.Pad = Pad;
  mLayout.LogoScale = LogoScale;
  {
    UINT32 LogoSpan = gCustomLogo.Width * LogoScale + 32U;
    UINT32 TextAvail = (InnerW > LogoSpan) ? (InnerW - LogoSpan) : InnerW;
    mLayout.TitleScale = ClampScale (CUSTOM_FB_FONT_SCALE_TITLE, 20, TextAvail);
    mLayout.SubScale = ClampScale (CUSTOM_FB_FONT_SCALE_SUBTITLE, 34, TextAvail);
  }
  BodyScale = ClampScale (CUSTOM_FB_FONT_SCALE_BODY, 54, InnerW - 40);
  MenuScale = ClampScale (CUSTOM_FB_FONT_SCALE_MENU, 30, InnerW - 80);
  mLayout.HintScale = ClampScale (CUSTOM_FB_FONT_SCALE_HINT, 48, InnerW - 20);

  mLayout.BodyScale = BodyScale;
  mLayout.MenuScale = MenuScale;

  HeaderH = gCustomLogo.Height * LogoScale + Pad;
  if (HeaderH < (16U * mLayout.TitleScale + 16U * mLayout.SubScale + 32U)) {
    HeaderH = 16U * mLayout.TitleScale + 16U * mLayout.SubScale + 32U;
  }
  FooterH = 16U * mLayout.HintScale + 28U;
  mLayout.HeaderH = HeaderH;
  mLayout.FooterH = FooterH;

  LineH = 16U * BodyScale + 12U;
  CurY = HeaderH + Pad / 2;

  mLayout.InfoX = Pad;
  mLayout.InfoY = CurY;
  mLayout.InfoW = InnerW;
  mLayout.InfoH = LineH * 6 + 32U;

  mLayout.BadgeW = (InnerW > 420U) ? 380U : (InnerW / 2);
  mLayout.BadgeH = 16U * BodyScale + 20U;
  mLayout.BadgeX = mLayout.InfoX + mLayout.InfoW - mLayout.BadgeW - 20U;
  mLayout.BadgeY = mLayout.InfoY + 18U;

  CurY += mLayout.InfoH + Pad / 2;
  mLayout.MenuX = Pad;
  mLayout.MenuY = CurY;
  mLayout.MenuW = InnerW;
  mLayout.MenuItemH = 16U * MenuScale + 26U;
  mLayout.MenuGap = 12U;

  /* Shrink menu height slightly if screen is short. */
  while ((mLayout.MenuY + (UINT32)ARRAY_SIZE (mMenuItems) * (mLayout.MenuItemH + mLayout.MenuGap) + mLayout.FooterH + 8U) > H &&
         mLayout.MenuItemH > (16U * mLayout.MenuScale + 8U)) {
    mLayout.MenuItemH -= 4U;
    if (mLayout.MenuGap > 4U) {
      mLayout.MenuGap -= 2U;
    }
  }
}

STATIC VOID
FormatStatusTag (IN EFI_STATUS Status, OUT CHAR8 *Buf, IN UINTN Len)
{
  if (Status == EFI_SUCCESS) {
    AsciiSPrint (Buf, Len, "OK");
  } else if (Status == EFI_NOT_READY) {
    AsciiSPrint (Buf, Len, "PENDING");
  } else {
    AsciiSPrint (Buf, Len, "MISSING(%r)", Status);
  }
}

STATIC VOID
RenderInfoCard (VOID)
{
  CHAR8 Line[128];
  CHAR8 UsbDevTag[40];
  CHAR8 UsbFnTag[40];
  CHAR8 HwName[32];
  CHAR8 SerialBuf[64];
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL BadgeBg = FB_COLOR_WARN_BG;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL BadgeFg = FB_COLOR_WARN;
  UINT32 LineH = 16U * mLayout.BodyScale + 12U;
  UINT32 Tx = mLayout.InfoX + 24U;
  UINT32 Ty = mLayout.InfoY + 20U;
  CONST CHAR8 *StateStr = "INITIALIZING...";

  CustomGopFillRect (&mGopCtx, mLayout.InfoX, mLayout.InfoY,
                     mLayout.InfoW, mLayout.InfoH, FB_COLOR_CARD_BG);
  CustomGopDrawRectBorder (&mGopCtx, mLayout.InfoX, mLayout.InfoY,
                           mLayout.InfoW, mLayout.InfoH, 2U, FB_COLOR_CARD_BORDER);

  if (mUiStatusValid) {
    StateStr = (mUiStatus.StateText[0] != '\0') ? mUiStatus.StateText : "UNKNOWN";
    if (mUiStatus.FastbootReady) {
      BadgeBg = FB_COLOR_OK_BG;
      BadgeFg = FB_COLOR_OK;
    } else if (mUiStatus.UsbStartStatus != EFI_NOT_READY &&
               EFI_ERROR (mUiStatus.UsbStartStatus)) {
      BadgeBg = FB_COLOR_ERR_BG;
      BadgeFg = FB_COLOR_ERR;
    }
    FormatStatusTag (mUiStatus.UsbDevStatus, UsbDevTag, sizeof (UsbDevTag));
    FormatStatusTag (mUiStatus.UsbFnStatus, UsbFnTag, sizeof (UsbFnTag));
    AsciiStrnCpyS (SerialBuf, sizeof (SerialBuf),
                   mUiStatus.Serial[0] ? mUiStatus.Serial : "N/A",
                   sizeof (SerialBuf) - 1);
  } else {
    AsciiSPrint (UsbDevTag, sizeof (UsbDevTag), "PENDING");
    AsciiSPrint (UsbFnTag, sizeof (UsbFnTag), "PENDING");
    AsciiSPrint (SerialBuf, sizeof (SerialBuf), "N/A");
  }

  /* Status badge in top-right of info card */
  CustomGopFillRect (&mGopCtx, mLayout.BadgeX, mLayout.BadgeY,
                     mLayout.BadgeW, mLayout.BadgeH, BadgeBg);
  CustomGopDrawRectBorder (&mGopCtx, mLayout.BadgeX, mLayout.BadgeY,
                           mLayout.BadgeW, mLayout.BadgeH, 2U, BadgeFg);
  {
    UINT32 StrW = CustomGopMeasureStringWidth (StateStr, mLayout.BodyScale);
    UINT32 Bx = mLayout.BadgeX + ((mLayout.BadgeW > StrW) ? (mLayout.BadgeW - StrW) / 2U : 8U);
    UINT32 By = mLayout.BadgeY + (mLayout.BadgeH - 16U * mLayout.BodyScale) / 2U;
    CustomGopDrawStringScaled (&mGopCtx, Bx, By, StateStr, mLayout.BodyScale,
                               BadgeFg, BadgeBg);
  }

  ZeroMem (HwName, sizeof (HwName));
  BoardHwPlatformName (HwName, sizeof (HwName));
  if (HwName[0] == '\0') {
    AsciiSPrint (HwName, sizeof (HwName), "canoe");
  }

  AsciiSPrint (Line, sizeof (Line), "STATUS   : %a", StateStr);
  CustomGopDrawStringScaled (&mGopCtx, Tx, Ty, Line, mLayout.BodyScale,
                             BadgeFg, FB_COLOR_CARD_BG);
  Ty += LineH;

  AsciiSPrint (Line, sizeof (Line), "DISPLAY  : %ux%u (native %a)",
               mGopCtx.NativeWidth, mGopCtx.NativeHeight,
               CustomGopPixelFormatName (mGopCtx.PixelFormat));
  CustomGopDrawStringScaled (&mGopCtx, Tx, Ty, Line, mLayout.BodyScale,
                             FB_COLOR_TEXT_MAIN, FB_COLOR_CARD_BG);
  Ty += LineH;

  AsciiSPrint (Line, sizeof (Line), "ROTATION : %u deg (logical %ux%u)",
               mGopCtx.RotationDeg, mGopCtx.LogicalWidth, mGopCtx.LogicalHeight);
  CustomGopDrawStringScaled (&mGopCtx, Tx, Ty, Line, mLayout.BodyScale,
                             FB_COLOR_ACCENT, FB_COLOR_CARD_BG);
  Ty += LineH;

  AsciiSPrint (Line, sizeof (Line), "PLATFORM : %a / %a", PRODUCT_NAME, HwName);
  CustomGopDrawStringScaled (&mGopCtx, Tx, Ty, Line, mLayout.BodyScale,
                             FB_COLOR_TEXT_MAIN, FB_COLOR_CARD_BG);
  Ty += LineH;

  AsciiSPrint (Line, sizeof (Line), "SERIAL   : %a", SerialBuf);
  CustomGopDrawStringScaled (&mGopCtx, Tx, Ty, Line, mLayout.BodyScale,
                             FB_COLOR_TEXT_MUTED, FB_COLOR_CARD_BG);
  Ty += LineH;

  AsciiSPrint (Line, sizeof (Line), "USB      : UsbDev=%a  UsbFn=%a",
               UsbDevTag, UsbFnTag);
  CustomGopDrawStringScaled (&mGopCtx, Tx, Ty, Line, mLayout.BodyScale,
                             FB_COLOR_TEXT_MUTED, FB_COLOR_CARD_BG);
}

STATIC VOID
RenderMenuItem (IN UINT32 Index, IN BOOLEAN Selected)
{
  UINT32 Y;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Bg;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Fg;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Border;
  CHAR8 Line[96];
  UINT32 Ty;

  if (Index >= ARRAY_SIZE (mMenuItems)) {
    return;
  }

  Y = mLayout.MenuY + Index * (mLayout.MenuItemH + mLayout.MenuGap);
  Bg = Selected ? FB_COLOR_SEL_BG : FB_COLOR_ITEM_BG;
  Fg = Selected ? FB_COLOR_SEL_TEXT : FB_COLOR_TEXT_MAIN;
  Border = Selected ? FB_COLOR_ACCENT : FB_COLOR_CARD_BORDER;

  CustomGopFillRect (&mGopCtx, mLayout.MenuX, Y,
                     mLayout.MenuW, mLayout.MenuItemH, Bg);
  CustomGopDrawRectBorder (&mGopCtx, mLayout.MenuX, Y,
                           mLayout.MenuW, mLayout.MenuItemH, Selected ? 3U : 1U,
                           Border);

  AsciiSPrint (Line, sizeof (Line), "%a %a",
               Selected ? ">" : " ", mMenuItems[Index].Label);
  Ty = Y + (mLayout.MenuItemH - 16U * mLayout.MenuScale) / 2U;
  CustomGopDrawStringScaled (&mGopCtx, mLayout.MenuX + 20U, Ty, Line,
                             mLayout.MenuScale, Fg, Bg);

  if (mLayout.MenuW >= 900U) {
    UINT32 DetailW = CustomGopMeasureStringWidth (
        mMenuItems[Index].Detail, mLayout.BodyScale);
    if (mLayout.MenuW > DetailW + 64U &&
        (CustomGopMeasureStringWidth (Line, mLayout.MenuScale) + DetailW + 80U) < mLayout.MenuW) {
      UINT32 Dx = mLayout.MenuX + mLayout.MenuW - DetailW - 24U;
      UINT32 Dy = Y + (mLayout.MenuItemH - 16U * mLayout.BodyScale) / 2U;
      CustomGopDrawStringScaled (&mGopCtx, Dx, Dy, mMenuItems[Index].Detail,
                                 mLayout.BodyScale,
                                 Selected ? FB_COLOR_TEXT_MAIN : FB_COLOR_TEXT_MUTED,
                                 Bg);
    }
  }
}

STATIC VOID
RenderFullScreen (VOID)
{
  UINT32 W = mGopCtx.LogicalWidth;
  UINT32 H = mGopCtx.LogicalHeight;
  UINT32 LogoX;
  UINT32 LogoY;
  UINT32 TitleX;
  UINT32 TitleY;
  UINT32 i;
  UINT32 HintW;
  UINT32 FooterY;

  CustomGopClear (&mGopCtx, FB_COLOR_BG);

  /* Header panel + accent bar */
  CustomGopFillRect (&mGopCtx, 0, 0, W, mLayout.HeaderH, FB_COLOR_HEADER_BG);
  CustomGopFillRect (&mGopCtx, 0, mLayout.HeaderH - 4U, W, 4U, FB_COLOR_ACCENT);

  LogoX = mLayout.Pad;
  LogoY = (mLayout.HeaderH - 4U - gCustomLogo.Height * mLayout.LogoScale) / 2U;
  CustomGopDrawImage (&mGopCtx, &gCustomLogo, LogoX, LogoY, mLayout.LogoScale);

  TitleX = LogoX + gCustomLogo.Width * mLayout.LogoScale + 28U;
  TitleY = (mLayout.HeaderH - 4U -
            (16U * mLayout.TitleScale + 10U + 16U * mLayout.SubScale)) / 2U;
  CustomGopDrawStringScaled (&mGopCtx, TitleX, TitleY, CUSTOM_FB_TITLE_TEXT,
                             mLayout.TitleScale, FB_COLOR_TEXT_MAIN,
                             FB_COLOR_HEADER_BG);
  CustomGopDrawStringScaled (&mGopCtx, TitleX,
                             TitleY + 16U * mLayout.TitleScale + 10U,
                             CUSTOM_FB_SUBTITLE_TEXT, mLayout.SubScale,
                             FB_COLOR_ACCENT, FB_COLOR_HEADER_BG);

  RenderInfoCard ();

  for (i = 0; i < (UINT32)ARRAY_SIZE (mMenuItems); i++) {
    RenderMenuItem (i, (i == mSelectedIdx));
  }

  /* Footer hint bar */
  FooterY = H - mLayout.FooterH;
  CustomGopFillRect (&mGopCtx, 0, FooterY, W, mLayout.FooterH, FB_COLOR_FOOTER_BG);
  CustomGopFillRect (&mGopCtx, 0, FooterY, W, 2U, FB_COLOR_CARD_BORDER);
  HintW = CustomGopMeasureStringWidth (CUSTOM_FB_FOOTER_HINT, mLayout.HintScale);
  CustomGopDrawStringScaled (
      &mGopCtx,
      (W > HintW) ? (W - HintW) / 2U : 12U,
      FooterY + (mLayout.FooterH - 16U * mLayout.HintScale) / 2U,
      CUSTOM_FB_FOOTER_HINT, mLayout.HintScale,
      FB_COLOR_TEXT_MUTED, FB_COLOR_FOOTER_BG);

  mUiDrawn = TRUE;
}

VOID
CustomFbUiSetStatus (IN CONST CUSTOM_FB_UI_STATUS *StatusInfo)
{
  if (StatusInfo == NULL) {
    return;
  }
  CopyMem (&mUiStatus, StatusInfo, sizeof (mUiStatus));
  mUiStatusValid = TRUE;
}

VOID
CustomFbUiRefreshStatus (VOID)
{
  if (!mGopCtx.Ready) {
    return;
  }
  if (!mUiDrawn) {
    RenderFullScreen ();
  } else {
    RenderInfoCard ();
  }
}

UINT32
CustomFbUiGetOptionCount (VOID)
{
  return (UINT32)ARRAY_SIZE (mMenuItems);
}

INTN
CustomFbUiGetOptionAction (IN UINT32 OptionIndex)
{
  if (OptionIndex >= ARRAY_SIZE (mMenuItems)) {
    return -1;
  }
  return mMenuItems[OptionIndex].Action;
}

EFI_STATUS
UpdateFastbootOptionItem (UINT32 OptionItem, UINT32 *pLocation)
{
  UINT32 PrevIdx = mSelectedIdx;

  if (OptionItem >= ARRAY_SIZE (mMenuItems)) {
    return EFI_INVALID_PARAMETER;
  }

  mSelectedIdx = OptionItem;
  if (pLocation != NULL) {
    *pLocation = mLayout.MenuY + OptionItem * (mLayout.MenuItemH + mLayout.MenuGap);
  }

  if (!mGopCtx.Ready || !mUiDrawn) {
    return EFI_SUCCESS;
  }

  if (PrevIdx != mSelectedIdx) {
    RenderMenuItem (PrevIdx, FALSE);
  }
  RenderMenuItem (mSelectedIdx, TRUE);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EnsureGopReady (VOID)
{
  EFI_STATUS Status;

  if (mGopCtx.Ready) {
    return EFI_SUCCESS;
  }
  Status = CustomGopInit (&mGopCtx, CUSTOM_FB_ROTATION_DEG);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "CustomFB: GOP init failed (%r), continuing headless\n", Status));
    return Status;
  }
  ComputeLayout ();
  return EFI_SUCCESS;
}

STATIC UINT32
ComputeBootNoticeHeight (IN UINT32 Scale)
{
  UINT32 LineH = 16U * Scale + Scale * 2U;
  UINT32 IconPx = Scale * 2U;
  UINT32 IconH = WARN_ICON_H * IconPx;
  UINT32 IconGap = (LineH * 3U) / 4U;
  UINT32 SectionGap1 = (LineH * 3U) / 4U;
  UINT32 SectionGap2 = LineH;

  /* Icon + 5 white lines + dashed + 5 orange lines + dashed + bottom booting line */
  return IconH + IconGap +
         5U * LineH + SectionGap1 +
         LineH +
         5U * LineH +
         LineH + SectionGap2 +
         16U * Scale;
}

STATIC VOID
ComputeBootNoticeLayout (VOID)
{
  UINT32 W = mGopCtx.LogicalWidth;
  UINT32 H = mGopCtx.LogicalHeight;
  UINT32 MaxW = (W * 38U) / 100U;
  UINT32 MaxH = (H * 50U) / 100U;
  UINT32 S = 1U;
  UINT32 BlockW;
  UINT32 BlockH;
  UINT32 LineH;
  UINT32 IconPx;
  UINT32 IconH;
  UINT32 IconGap;
  UINT32 SectionGap1;
  UINT32 SectionGap2;

#if (CUSTOM_BOOT_FONT_SCALE > 0)
  S = CUSTOM_BOOT_FONT_SCALE;
  while (S > 1U &&
         ((CUSTOM_BOOT_COLS * 8U * S) > ((W * 90U) / 100U) ||
          ComputeBootNoticeHeight (S) > ((H * 90U) / 100U))) {
    S--;
  }
#else
  while (S < 4U) {
    UINT32 NextS = S + 1U;
    UINT32 NextW = CUSTOM_BOOT_COLS * 8U * NextS;
    UINT32 NextH = ComputeBootNoticeHeight (NextS);
    if (NextW > MaxW || NextH > MaxH) {
      break;
    }
    S = NextS;
  }
#endif

  LineH = 16U * S + S * 2U;
  IconPx = S * 2U;
  IconH = WARN_ICON_H * IconPx;
  IconGap = (LineH * 3U) / 4U;
  SectionGap1 = (LineH * 3U) / 4U;
  SectionGap2 = LineH;

  BlockW = CUSTOM_BOOT_COLS * 8U * S;
  BlockH = ComputeBootNoticeHeight (S);

  mBootLayout.Scale = S;
  mBootLayout.LineH = LineH;
  mBootLayout.BlockW = BlockW;
  mBootLayout.BlockX = (W > BlockW) ? (W - BlockW) / 2U : 0U;
  mBootLayout.BlockY = (H > BlockH) ? (H - BlockH) / 2U : 0U;
  mBootLayout.Opt3AY = mBootLayout.BlockY + IconH + IconGap +
                       5U * LineH + SectionGap1 +
                       LineH + 3U * LineH;
  mBootLayout.BootLineY = mBootLayout.BlockY + IconH + IconGap +
                          5U * LineH + SectionGap1 +
                          LineH + 5U * LineH +
                          LineH + SectionGap2;
}

STATIC VOID
DrawWarnIcon (IN UINT32 X, IN UINT32 Y, IN UINT32 PxSize,
              IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color)
{
  UINT32 Row;
  UINT32 Col;

  for (Row = 0; Row < WARN_ICON_H; Row++) {
    CONST CHAR8 *Line = mWarnIcon[Row];
    Col = 0;
    while (Col < WARN_ICON_W) {
      UINT32 Start;
      if (Line[Col] != '#') {
        Col++;
        continue;
      }
      Start = Col;
      while (Col < WARN_ICON_W && Line[Col] == '#') {
        Col++;
      }
      CustomGopFillRect (&mGopCtx,
                         X + Start * PxSize,
                         Y + Row * PxSize,
                         (Col - Start) * PxSize,
                         PxSize,
                         Color);
    }
  }
}

STATIC VOID
DrawBootNoticeStaticScreen (IN UINT32 InitialSec)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Bg = GOP_RGB (0x00, 0x00, 0x00);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL White = FB_COLOR_TEXT_MAIN;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Orange = FB_COLOR_WARN;
  UINT32 S;
  UINT32 LineH;
  UINT32 X;
  UINT32 Y;
  UINT32 IconPx;
  UINT32 IconGap;
  UINT32 SectionGap1;
  CHAR8 Opt3ABuf[64];

  ComputeBootNoticeLayout ();
  S = mBootLayout.Scale;
  LineH = mBootLayout.LineH;
  X = mBootLayout.BlockX;
  Y = mBootLayout.BlockY;
  IconPx = S * 2U;
  IconGap = (LineH * 3U) / 4U;
  SectionGap1 = (LineH * 3U) / 4U;

  CustomGopClear (&mGopCtx, Bg);

  /* Orange pixelated <!> icon */
  DrawWarnIcon (X, Y, IconPx, Orange);
  Y += WARN_ICON_H * IconPx + IconGap;

  /* White OnePlus R&D notice + truthful lock state */
  CustomGopDrawStringScaled (&mGopCtx, X, Y, CUSTOM_BOOT_NOTICE_L1, S, White, Bg);
  Y += LineH;
  CustomGopDrawStringScaled (&mGopCtx, X, Y, CUSTOM_BOOT_NOTICE_L2, S, White, Bg);
  Y += LineH;
  CustomGopDrawStringScaled (&mGopCtx, X, Y, CUSTOM_BOOT_NOTICE_L3, S, White, Bg);
  Y += LineH;
  CustomGopDrawStringScaled (&mGopCtx, X, Y, CUSTOM_BOOT_NOTICE_L4, S, White, Bg);
  Y += LineH;
  CustomGopDrawStringScaled (&mGopCtx, X, Y,
                             IsUnlocked () ? "UNLOCKED" : "LOCKED",
                             S, White, Bg);
  Y += LineH + SectionGap1;

  /* Top dashed divider */
  CustomGopDrawStringScaled (&mGopCtx, X, Y, CUSTOM_BOOT_DASH_LINE, S, Orange, Bg);
  Y += LineH;

  /* Orange option list */
  CustomGopDrawStringScaled (&mGopCtx, X, Y, CUSTOM_BOOT_OPT_1, S, Orange, Bg);
  Y += LineH;
  CustomGopDrawStringScaled (&mGopCtx, X, Y, CUSTOM_BOOT_OPT_2A, S, Orange, Bg);
  Y += LineH;
  CustomGopDrawStringScaled (&mGopCtx, X, Y, CUSTOM_BOOT_OPT_2B, S, Orange, Bg);
  Y += LineH;
  AsciiSPrint (Opt3ABuf, sizeof (Opt3ABuf), CUSTOM_BOOT_OPT_3A_FMT, InitialSec);
  CustomGopDrawStringScaled (&mGopCtx, X, Y, Opt3ABuf, S, Orange, Bg);
  Y += LineH;
  CustomGopDrawStringScaled (&mGopCtx, X, Y, CUSTOM_BOOT_OPT_3B, S, Orange, Bg);
  Y += LineH;

  /* Bottom dashed divider */
  CustomGopDrawStringScaled (&mGopCtx, X, Y, CUSTOM_BOOT_DASH_LINE, S, Orange, Bg);

  mCountdownDrawn = TRUE;
  mBootingTextDrawn = FALSE;
  mUiDrawn = FALSE;
  mLastRemainingSec = InitialSec;
}

VOID
CustomFbShowBootCountdown (IN UINT32 RemainingSec,
                           IN UINT32 TotalMs,
                           IN UINT32 ElapsedMs)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Bg = GOP_RGB (0x00, 0x00, 0x00);
  CHAR8 Opt3ABuf[64];

  (VOID)TotalMs;
  (VOID)ElapsedMs;

  if (EFI_ERROR (EnsureGopReady ())) {
    return;
  }

  if (!mCountdownDrawn) {
    DrawBootNoticeStaticScreen (RemainingSec);
    return;
  }

  /* Update only the countdown line when the integer second changes. */
  if (RemainingSec != mLastRemainingSec) {
    CustomGopFillRect (&mGopCtx,
                       mBootLayout.BlockX,
                       mBootLayout.Opt3AY,
                       mBootLayout.BlockW,
                       16U * mBootLayout.Scale,
                       Bg);
    AsciiSPrint (Opt3ABuf, sizeof (Opt3ABuf), CUSTOM_BOOT_OPT_3A_FMT,
                 RemainingSec);
    CustomGopDrawStringScaled (&mGopCtx,
                               mBootLayout.BlockX,
                               mBootLayout.Opt3AY,
                               Opt3ABuf,
                               mBootLayout.Scale,
                               FB_COLOR_WARN,
                               Bg);
    mLastRemainingSec = RemainingSec;
  }
}

VOID
CustomFbShowBootStatus (IN CONST CHAR8 *StatusLine, IN BOOLEAN IsError)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Bg = GOP_RGB (0x00, 0x00, 0x00);
  UINT32 W;
  UINT32 H;
  UINT32 Scale;
  UINT32 StrW;

  if (StatusLine == NULL || EFI_ERROR (EnsureGopReady ())) {
    return;
  }

  if (!IsError) {
    /*
     * Stay on the exact centered OnePlus notice screen (no jump/flash) and
     * display "Your device is booting now..." at the bottom line.
     */
    if (!mCountdownDrawn) {
      DrawBootNoticeStaticScreen (0U);
    }
    if (mBootingTextDrawn) {
      return;
    }
    CustomGopFillRect (&mGopCtx,
                       mBootLayout.BlockX,
                       mBootLayout.BootLineY,
                       mBootLayout.BlockW,
                       16U * mBootLayout.Scale,
                       Bg);
    CustomGopDrawStringScaled (&mGopCtx,
                               mBootLayout.BlockX,
                               mBootLayout.BootLineY,
                               StatusLine,
                               mBootLayout.Scale,
                               FB_COLOR_TEXT_MAIN,
                               Bg);
    mBootingTextDrawn = TRUE;
    return;
  }

  /* Error banner before falling back to Fastboot. */
  W = mGopCtx.LogicalWidth;
  H = mGopCtx.LogicalHeight;
  Scale = ClampScale (3U, (UINT32)AsciiStrLen (StatusLine) + 2U, W - 48U);

  CustomGopClear (&mGopCtx, Bg);
  CustomGopFillRect (&mGopCtx, W / 8U, H / 2U - 48U, W * 3U / 4U, 96U,
                     FB_COLOR_ERR_BG);
  CustomGopDrawRectBorder (&mGopCtx, W / 8U, H / 2U - 48U, W * 3U / 4U, 96U,
                           2U, FB_COLOR_ERR);
  StrW = CustomGopMeasureStringWidth (StatusLine, Scale);
  CustomGopDrawStringScaled (&mGopCtx, (W > StrW) ? (W - StrW) / 2U : 16U,
                             H / 2U - 8U * Scale, StatusLine, Scale,
                             FB_COLOR_ERR, FB_COLOR_ERR_BG);

  mCountdownDrawn = FALSE;
  mBootingTextDrawn = FALSE;
  mUiDrawn = FALSE;
}

VOID
DisplayFastbootMenu (VOID)
{
  if (!EFI_ERROR (EnsureGopReady ())) {
    mCountdownDrawn = FALSE;
    mBootingTextDrawn = FALSE;
    mUiDrawn = FALSE;
    RenderFullScreen ();
  }

  /* Start key polling event regardless of GOP state so hardware keys work. */
  (VOID)MenuKeysDetectionInit (NULL);
}
