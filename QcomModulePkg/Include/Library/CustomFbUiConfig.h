/*
 * Custom Fastboot UI Configuration
 *
 * Edit this file (or pass -DCUSTOM_FB_ROTATION_DEG=90 via build_fastboot.sh)
 * to customize rotation, colors, font scales, and text labels.
 *
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#ifndef _CUSTOM_FB_UI_CONFIG_H_
#define _CUSTOM_FB_UI_CONFIG_H_

#include <Protocol/GraphicsOutput.h>

/*
 * Screen rotation mapping (clockwise degrees: logical UI -> physical panel).
 * Supported values: 0, 90, 180, 270.
 *
 * Example: On a portrait-native tablet panel (e.g. 2400x3392), set 90 or 270
 * to match landscape holding orientation.
 */
#ifndef CUSTOM_FB_ROTATION_DEG
#define CUSTOM_FB_ROTATION_DEG 0
#endif

#if (CUSTOM_FB_ROTATION_DEG != 0) && (CUSTOM_FB_ROTATION_DEG != 90) && \
    (CUSTOM_FB_ROTATION_DEG != 180) && (CUSTOM_FB_ROTATION_DEG != 270)
#error "CUSTOM_FB_ROTATION_DEG must be one of 0, 90, 180, 270"
#endif

/* Integer scaling factors for the built-in 8x16 ASCII bitmap font. */
#ifndef CUSTOM_FB_FONT_SCALE_TITLE
#define CUSTOM_FB_FONT_SCALE_TITLE 4
#endif

#ifndef CUSTOM_FB_FONT_SCALE_SUBTITLE
#define CUSTOM_FB_FONT_SCALE_SUBTITLE 2
#endif

#ifndef CUSTOM_FB_FONT_SCALE_BODY
#define CUSTOM_FB_FONT_SCALE_BODY 2
#endif

#ifndef CUSTOM_FB_FONT_SCALE_MENU
#define CUSTOM_FB_FONT_SCALE_MENU 3
#endif

#ifndef CUSTOM_FB_FONT_SCALE_HINT
#define CUSTOM_FB_FONT_SCALE_HINT 2
#endif

/* Logo integer scale (1 = native embedded image size). */
#ifndef CUSTOM_FB_LOGO_SCALE
#define CUSTOM_FB_LOGO_SCALE 1
#endif

/* Brand strings */
#define CUSTOM_FB_TITLE_TEXT     "CUSTOM FASTBOOT"
#define CUSTOM_FB_SUBTITLE_TEXT  "SM8850 / Canoe Standalone Loader"
#define CUSTOM_FB_FOOTER_HINT    "VOL+/VOL-: Move Select    POWER: Confirm Action"

/* Helper macro to write BGR0 UEFI GOP pixel literals from RGB hex values. */
#define GOP_RGB(r, g, b)  ((EFI_GRAPHICS_OUTPUT_BLT_PIXEL){ (UINT8)(b), (UINT8)(g), (UINT8)(r), 0x00 })

/* Color theme (Pure Black + Amber Orange + White, matching boot notice UI) */
#define FB_COLOR_BG           GOP_RGB(0x00, 0x00, 0x00)
#define FB_COLOR_HEADER_BG    GOP_RGB(0x0A, 0x0A, 0x0A)
#define FB_COLOR_CARD_BG      GOP_RGB(0x12, 0x12, 0x12)
#define FB_COLOR_CARD_BORDER  GOP_RGB(0x3A, 0x2A, 0x10)
#define FB_COLOR_ACCENT       GOP_RGB(0xF8, 0xA0, 0x10)
#define FB_COLOR_TEXT_MAIN    GOP_RGB(0xF5, 0xF5, 0xF5)
#define FB_COLOR_TEXT_MUTED   GOP_RGB(0xA3, 0xA3, 0xA3)
#define FB_COLOR_OK           GOP_RGB(0x22, 0xC5, 0x5E)
#define FB_COLOR_OK_BG        GOP_RGB(0x10, 0x28, 0x1A)
#define FB_COLOR_WARN         GOP_RGB(0xF8, 0xA0, 0x10)
#define FB_COLOR_WARN_BG      GOP_RGB(0x26, 0x18, 0x05)
#define FB_COLOR_ERR          GOP_RGB(0xEF, 0x44, 0x44)
#define FB_COLOR_ERR_BG       GOP_RGB(0x33, 0x10, 0x14)
#define FB_COLOR_SEL_BG       GOP_RGB(0xC2, 0x78, 0x03)
#define FB_COLOR_SEL_TEXT     GOP_RGB(0xFF, 0xFF, 0xFF)
#define FB_COLOR_ITEM_BG      GOP_RGB(0x0E, 0x0E, 0x0E)
#define FB_COLOR_FOOTER_BG    GOP_RGB(0x08, 0x08, 0x08)

/* Boot notice UI strings (OnePlus R&D style, centered landscape) */
#ifndef CUSTOM_BOOT_FONT_SCALE
/* 0 = auto (targets ~30-38% screen width like stock tablet warning UI) */
#define CUSTOM_BOOT_FONT_SCALE 0
#endif
#define CUSTOM_BOOT_COLS       43U
#define CUSTOM_BOOT_NOTICE_L1  "Notice: This asset belongs to OnePlus"
#define CUSTOM_BOOT_NOTICE_L2  "Internal R&D; The device is in a non-secure"
#define CUSTOM_BOOT_NOTICE_L3  "state and can't be trusted, external use is"
#define CUSTOM_BOOT_NOTICE_L4  "strictly prohibited."
#define CUSTOM_BOOT_DASH_LINE  "-------------------------------------------"
#define CUSTOM_BOOT_OPT_1      "(1) Press Power key to continue."
#define CUSTOM_BOOT_OPT_2A     "(2) Press Volume Down key to enter Fastboot"
#define CUSTOM_BOOT_OPT_2B     "    mode to manage your device."
#define CUSTOM_BOOT_OPT_3A_FMT "(3) Your device will continue to boot %u"
#define CUSTOM_BOOT_OPT_3B     "    seconds later if there is no operation."
#define CUSTOM_BOOT_NOW_TEXT   "Your device is booting now..."
#define CUSTOM_BOOT_REC_TEXT   "Your device is booting recovery..."

#endif /* _CUSTOM_FB_UI_CONFIG_H_ */
