/*
 * Fault-tolerant hardware key detection module for Custom Fastboot.
 *
 * Supports:
 *   - EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL (ConsoleInHandle or LocateProtocol)
 *   - Fallback to gST->ConIn->ReadKeyStroke (handles SM8850 Canoe power key as '\r')
 *
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include "AutoGen.h"
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DrawUI.h>
#include <Library/FastbootMenu.h>
#include <Library/MenuKeysDetection.h>
#include <Library/ShutdownServices.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextInEx.h>
#include <Uefi.h>

STATIC EFI_EVENT mKeyTimerEvent = NULL;
STATIC UINT32 mCurrentOption = 0;

EFI_STATUS
CustomFbPollSingleKey (OUT UINT32 *ScanCodeOut, OUT CHAR16 *CharOut)
{
  EFI_STATUS Status;
  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL *InputEx = NULL;
  EFI_KEY_DATA KeyData;
  EFI_INPUT_KEY Key;

  if (ScanCodeOut == NULL || CharOut == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  *ScanCodeOut = SCAN_NULL;
  *CharOut = 0;

  /* 1. Try SimpleTextInputEx on ConsoleInHandle, then global LocateProtocol */
  if (gST != NULL && gST->ConsoleInHandle != NULL) {
    Status = gBS->HandleProtocol (gST->ConsoleInHandle,
                                  &gEfiSimpleTextInputExProtocolGuid,
                                  (VOID **)&InputEx);
    if (EFI_ERROR (Status)) {
      InputEx = NULL;
    }
  }
  if (InputEx == NULL) {
    Status = gBS->LocateProtocol (&gEfiSimpleTextInputExProtocolGuid, NULL,
                                  (VOID **)&InputEx);
    if (EFI_ERROR (Status)) {
      InputEx = NULL;
    }
  }

  if (InputEx != NULL && InputEx->ReadKeyStrokeEx != NULL) {
    ZeroMem (&KeyData, sizeof (KeyData));
    Status = InputEx->ReadKeyStrokeEx (InputEx, &KeyData);
    if (Status == EFI_SUCCESS) {
      *ScanCodeOut = KeyData.Key.ScanCode;
      *CharOut = KeyData.Key.UnicodeChar;
      return EFI_SUCCESS;
    }
    if (Status != EFI_NOT_READY) {
      /* Fall through to ConIn if ReadKeyStrokeEx misbehaves */
      DEBUG ((EFI_D_VERBOSE, "KeyPoll: ReadKeyStrokeEx=%r\n", Status));
    } else {
      return EFI_NOT_READY;
    }
  }

  /* 2. Fallback to standard EFI_SIMPLE_TEXT_INPUT_PROTOCOL */
  if (gST != NULL && gST->ConIn != NULL && gST->ConIn->ReadKeyStroke != NULL) {
    ZeroMem (&Key, sizeof (Key));
    Status = gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
    if (Status == EFI_SUCCESS) {
      *ScanCodeOut = Key.ScanCode;
      *CharOut = Key.UnicodeChar;
      return EFI_SUCCESS;
    }
    return Status;
  }

  return EFI_NOT_FOUND;
}

STATIC VOID
ExecuteAction (IN INTN Action)
{
  switch (Action) {
  case RESTART:
    DEBUG ((EFI_D_INFO, "CustomFB: Action -> Reboot System\n"));
    RebootDevice (NORMAL_MODE);
    break;
  case FASTBOOT:
    DEBUG ((EFI_D_INFO, "CustomFB: Action -> Reboot to Bootloader\n"));
    RebootDevice (FASTBOOT_MODE);
    break;
  case RECOVER:
    DEBUG ((EFI_D_INFO, "CustomFB: Action -> Reboot to Recovery\n"));
    RebootDevice (RECOVERY_MODE);
    break;
  case POWEROFF:
    DEBUG ((EFI_D_INFO, "CustomFB: Action -> Power Off\n"));
    ShutdownDevice ();
    break;
  default:
    break;
  }
}

STATIC VOID
HandleKeyAction (IN UINT32 ScanCode, IN CHAR16 UnicodeChar)
{
  UINT32 Count = CustomFbUiGetOptionCount ();

  if (Count == 0) {
    return;
  }

  if (ScanCode == SCAN_UP) {
    mCurrentOption = (mCurrentOption == 0) ? (Count - 1U) : (mCurrentOption - 1U);
    (VOID)UpdateFastbootOptionItem (mCurrentOption, NULL);
    return;
  }

  if (ScanCode == SCAN_DOWN) {
    mCurrentOption = (mCurrentOption + 1U) % Count;
    (VOID)UpdateFastbootOptionItem (mCurrentOption, NULL);
    return;
  }

  /* On Qualcomm SM8850 Canoe, Power arrives as '\r' or SCAN_SUSPEND. */
  if (ScanCode == SCAN_SUSPEND || UnicodeChar == CHAR_CARRIAGE_RETURN ||
      UnicodeChar == CHAR_LINEFEED) {
    ExecuteAction (CustomFbUiGetOptionAction (mCurrentOption));
  }
}

STATIC VOID
StartTimer (VOID)
{
  if (mKeyTimerEvent != NULL) {
    /* 50 ms periodic single-shot re-arm (100 ns units). */
    EFI_STATUS Status = gBS->SetTimer (mKeyTimerEvent, TimerRelative, 500000);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_ERROR, "CustomFB: SetTimer failed: %r\n", Status));
      ExitMenuKeysDetection ();
    }
  }
}

STATIC VOID EFIAPI
KeyPollCallback (IN EFI_EVENT Event, IN VOID *Context)
{
  UINT32 ScanCode = SCAN_NULL;
  CHAR16 UnicodeChar = 0;
  EFI_STATUS Status;

  Status = CustomFbPollSingleKey (&ScanCode, &UnicodeChar);
  if (Status == EFI_SUCCESS && (ScanCode != SCAN_NULL || UnicodeChar != 0)) {
    DEBUG ((EFI_D_VERBOSE, "CustomFB Key: scan=0x%x char=0x%x\n",
            ScanCode, UnicodeChar));
    HandleKeyAction (ScanCode, UnicodeChar);
  } else if (EFI_ERROR (Status) && Status != EFI_NOT_READY) {
    /* Input protocol missing/error: slow down retries rather than spinning or exiting. */
    if (mKeyTimerEvent != NULL) {
      (VOID)gBS->SetTimer (mKeyTimerEvent, TimerRelative, 5000000);
    }
    return;
  }

  StartTimer ();
}

VOID
ExitMenuKeysDetection (VOID)
{
  if (mKeyTimerEvent != NULL) {
    (VOID)gBS->SetTimer (mKeyTimerEvent, TimerCancel, 0);
    (VOID)gBS->CloseEvent (mKeyTimerEvent);
    mKeyTimerEvent = NULL;
  }
}

VOID
WaitForExitKeysDetection (VOID)
{
  /* Stay alive polling keys until ExitMenuKeysDetection() is called or device reboots. */
  while (mKeyTimerEvent != NULL) {
    MicroSecondDelay (50000);
  }
}

EFI_STATUS EFIAPI
MenuKeysDetectionInit (IN VOID *mMenuInfo)
{
  EFI_STATUS Status;

  mCurrentOption = 0;
  ExitMenuKeysDetection ();

  /*
   * Non-Fastboot callers (e.g. VerifiedBootMenu ORANGE/YELLOW/EIO warning
   * screens) pass a non-NULL OPTION_MENU_INFO and then block inside
   * WaitForExitKeysDetection(). Since LinuxLoaderEntry already runs the
   * 5-second boot window prompt, do not enter an infinite key loop here.
   */
  if (mMenuInfo != NULL) {
    DEBUG ((EFI_D_INFO,
            "CustomBL: Non-Fastboot MenuKeysDetectionInit skipped (non-blocking)\n"));
    return EFI_SUCCESS;
  }

  Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK,
                             KeyPollCallback, NULL, &mKeyTimerEvent);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_WARN,
            "CustomFB: Failed to create key polling timer: %r\n", Status));
    mKeyTimerEvent = NULL;
    return Status;
  }

  StartTimer ();
  return EFI_SUCCESS;
}

CUSTOM_BOOT_ACTION
CustomFbWaitForBootKey (IN UINT32 TimeoutMs)
{
  CONST UINT32 PollIntervalMs = 50U;
  CONST UINT32 PowerDebounceMs = 400U;
  UINT32 ElapsedMs = 0;
  UINT32 DrainIdx;
  UINT32 ScanCode = SCAN_NULL;
  CHAR16 UnicodeChar = 0;
  UINT32 RemainingSec;

  if (TimeoutMs == 0) {
    return CUSTOM_BOOT_ACTION_BOOT_NOW;
  }

  RemainingSec = (TimeoutMs + 999U) / 1000U;
  CustomFbShowBootCountdown (RemainingSec, TimeoutMs, 0);

  /* Brief settle + drain residual boot-time key strokes (e.g. power-on hold). */
  MicroSecondDelay (150000);
  for (DrainIdx = 0; DrainIdx < 16U; DrainIdx++) {
    if (CustomFbPollSingleKey (&ScanCode, &UnicodeChar) != EFI_SUCCESS) {
      break;
    }
  }

  while (ElapsedMs < TimeoutMs) {
    if (CustomFbPollSingleKey (&ScanCode, &UnicodeChar) == EFI_SUCCESS &&
        (ScanCode != SCAN_NULL || UnicodeChar != 0)) {
      DEBUG ((EFI_D_INFO,
              "BootPrompt Key @ %ums: scan=0x%x char=0x%x\n",
              ElapsedMs, ScanCode, UnicodeChar));
      if (ScanCode == SCAN_DOWN) {
        return CUSTOM_BOOT_ACTION_FASTBOOT;
      }
      if (ElapsedMs >= PowerDebounceMs &&
          (ScanCode == SCAN_SUSPEND || UnicodeChar == CHAR_CARRIAGE_RETURN ||
           UnicodeChar == CHAR_LINEFEED)) {
        return CUSTOM_BOOT_ACTION_BOOT_NOW;
      }
    }

    MicroSecondDelay (PollIntervalMs * 1000U);
    ElapsedMs += PollIntervalMs;
    if (ElapsedMs > TimeoutMs) {
      ElapsedMs = TimeoutMs;
    }
    RemainingSec = (TimeoutMs - ElapsedMs + 999U) / 1000U;
    if (RemainingSec == 0) {
      RemainingSec = 1;
    }
    if ((ElapsedMs % 100U) == 0 || ElapsedMs >= TimeoutMs) {
      CustomFbShowBootCountdown (RemainingSec, TimeoutMs, ElapsedMs);
    }
  }

  return CUSTOM_BOOT_ACTION_BOOT_NOW;
}
