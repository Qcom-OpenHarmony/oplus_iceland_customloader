/*
 * Built-in 8x16 printable ASCII bitmap font (0x20..0x7E).
 * Auto-generated from DejaVuSansMono-Bold.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#ifndef _CUSTOM_FONT_8X16_H_
#define _CUSTOM_FONT_8X16_H_

#include <Uefi.h>

#define CUSTOM_FONT_WIDTH       8U
#define CUSTOM_FONT_HEIGHT      16U
#define CUSTOM_FONT_FIRST_CHAR  0x20U
#define CUSTOM_FONT_LAST_CHAR   0x7EU
#define CUSTOM_FONT_GLYPH_COUNT (CUSTOM_FONT_LAST_CHAR - CUSTOM_FONT_FIRST_CHAR + 1U)

extern CONST UINT8 gCustomFont8x16[CUSTOM_FONT_GLYPH_COUNT][CUSTOM_FONT_HEIGHT];

#endif /* _CUSTOM_FONT_8X16_H_ */
