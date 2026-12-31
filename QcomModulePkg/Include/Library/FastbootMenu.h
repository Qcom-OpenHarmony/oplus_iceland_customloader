/*
 * Custom Fastboot GOP UI interface.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#ifndef _FASTBOOTMENU_H_
#define _FASTBOOTMENU_H_

#include <Uefi.h>

typedef struct {
  BOOLEAN FastbootReady;
  EFI_STATUS UsbDevStatus;
  EFI_STATUS UsbFnStatus;
  EFI_STATUS UsbStartStatus;
  CHAR8 Serial[64];
  CHAR8 StateText[64];
} CUSTOM_FB_UI_STATUS;

typedef enum {
  CUSTOM_BOOT_ACTION_BOOT_NOW = 0,
  CUSTOM_BOOT_ACTION_FASTBOOT = 1,
} CUSTOM_BOOT_ACTION;

/* Legacy public APIs kept for BootLib/FastbootLib compatibility */
VOID DisplayFastbootMenu (VOID);
EFI_STATUS UpdateFastbootOptionItem (UINT32 OptionItem, UINT32 *pLocation);

/* Extended custom UI APIs */
VOID CustomFbUiSetStatus (IN CONST CUSTOM_FB_UI_STATUS *StatusInfo);
VOID CustomFbUiSetActionStatus (IN CONST CHAR8 *StateText,
                                IN BOOLEAN IsOk,
                                IN BOOLEAN IsError);
VOID CustomFbUiRefreshStatus (VOID);
UINT32 CustomFbUiGetOptionCount (VOID);
INTN CustomFbUiGetOptionAction (IN UINT32 OptionIndex);

/* 5-second boot window UI & key prompt APIs */
VOID CustomFbShowBootCountdown (IN UINT32 RemainingSec,
                                IN UINT32 TotalMs,
                                IN UINT32 ElapsedMs);
VOID CustomFbShowBootStatus (IN CONST CHAR8 *StatusLine, IN BOOLEAN IsError);
CUSTOM_BOOT_ACTION CustomFbWaitForBootKey (IN UINT32 TimeoutMs);
EFI_STATUS CustomFbPollSingleKey (OUT UINT32 *ScanCodeOut, OUT CHAR16 *CharOut);

#endif
