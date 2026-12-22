/*
 * Custom Bootloader UEFI Application Entry Point
 * Target: SM8850 (Canoe) / OnePlus Pad
 *
 * Key design goals:
 *   1. ZERO GBL / efisp chainloading logic -> impossible to self-recurse.
 *   2. 5-second GOP boot window on normal startup:
 *        - Volume Down (SCAN_DOWN) -> enter Custom Fastboot immediately
 *        - Power (SCAN_SUSPEND / '\r' / '\n', debounced) -> boot Android now
 *        - Timeout (no input) -> continue booting Android OS directly
 *   3. Oplus OEM boot-handoff compatibility (DTBO match, cmdline/bootconfig,
 *      truthful AVB/Keymint/OplusSec RPMB status reporting).
 *   4. Fault-tolerant optional protocol probing & fallback to Fastboot on error.
 *
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include "AutoGen.h"
#include "BootLinux.h"
#include "BootStats.h"
#include "LinuxLoaderLib.h"
#include "Library/ThreadStack.h"
#include <Protocol/EFIUsbDevice.h>
#include <FastbootLib/FastbootMain.h>
#include <Library/Board.h>
#include <Library/CustomFbUiConfig.h>
#include <Library/Debug.h>
#include <Library/DebugLib.h>
#include <Library/DeviceInfo.h>
#include <Library/FastbootMenu.h>
#include <Library/HypervisorMvCalls.h>
#include <Library/OplusPlatform.h>
#include <Library/PartitionTableUpdate.h>
#include <Library/PrintLib.h>
#include <Library/Recovery.h>
#include <Library/StackCanary.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/EFICardInfo.h>
#include <Protocol/EFIResetReason.h>

#define DEFAULT_STACK_CHK_GUARD 0xc0c0c0c0
#define CUSTOM_BOOT_WINDOW_MS   5000U

/* Keep BootLib symbols that reference these globals happy. */
BccParams_t BccParamsRecvdFromAVB = {{0}};
UINT64 FlashlessBootImageAddr = 0;
STATIC UINT32 BootDeviceType = EFI_MAX_FLASH_TYPE;

BOOLEAN
IsABRetryCountUpdateRequired (VOID)
{
  /* Avoid unintended A/B slot decrement during custom loader testing/boot. */
  return FALSE;
}

UINT32
GetBootDeviceType (VOID)
{
  UINTN DataSize = sizeof (BootDeviceType);
  EFI_STATUS Status;

  if (BootDeviceType == EFI_MAX_FLASH_TYPE) {
    Status = gRT->GetVariable (
        L"SharedImemBootCfgVal", &gQcomTokenSpaceGuid, NULL, &DataSize,
        &BootDeviceType);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_WARN,
              "CustomBL: SharedImemBootCfgVal unavailable (%r), skipping\n",
              Status));
    }
  }

  return BootDeviceType;
}

STATIC EFI_STATUS
TryGetRebootReason (OUT UINT32 *ResetReason)
{
  EFI_RESETREASON_PROTOCOL *RstReasonIf = NULL;
  EFI_STATUS Status;

  if (ResetReason == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  *ResetReason = NORMAL_MODE;

  Status = gBS->LocateProtocol (&gEfiResetReasonProtocolGuid, NULL,
                                (VOID **)&RstReasonIf);
  if (EFI_ERROR (Status) || RstReasonIf == NULL ||
      RstReasonIf->GetResetReason == NULL) {
    DEBUG ((EFI_D_WARN,
            "CustomBL: ResetReason protocol unavailable (%r), defaulting NORMAL\n",
            Status));
    return Status;
  }

  Status = RstReasonIf->GetResetReason (RstReasonIf, ResetReason, NULL, NULL);
  if (!EFI_ERROR (Status) &&
      RstReasonIf->Revision >= EFI_RESETREASON_PROTOCOL_REVISION &&
      RstReasonIf->ClearResetReason != NULL) {
    (VOID)RstReasonIf->ClearResetReason (RstReasonIf);
  }
  return Status;
}

EFI_STATUS EFIAPI __attribute__ ((no_sanitize ("safe-stack")))
LinuxLoaderEntry (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_STATUS Status;
  EFI_MEM_CARDINFO_PROTOCOL *CardInfo = NULL;
  BOOLEAN MultiSlotBoot = FALSE;
  BOOLEAN BootIntoFastboot = FALSE;
  BOOLEAN BootIntoRecovery = FALSE;
  BOOLEAN BootReasonAlarm = FALSE;
  BOOLEAN StorageReady = FALSE;
  UINT32 BootReason = NORMAL_MODE;
  UINT8 SilentBootMode = NON_SILENT_MODE;
  CHAR8 ErrBuf[96];

  DEBUG ((EFI_D_INFO, "CustomBootloader Build Info: %a %a\n", __DATE__, __TIME__));
  DEBUG ((EFI_D_INFO, "CustomBootloader Entry: 0x%llx (anti-loop, 5s prompt)\n",
          (UINTN)LinuxLoaderEntry));

  BootStatsSetInitTimeStamp ();

  Status = InitThreadUnsafeStack ();
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_WARN,
            "CustomBL: InitThreadUnsafeStack failed (%r), continuing\n",
            Status));
  }

  StackGuardChkSetup ();
  BootStatsSetTimeStamp (BS_BL_START);

  Status = gBS->LocateProtocol (
      &gEfiMemCardInfoProtocolGuid, NULL, (VOID **)&CardInfo);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_WARN,
            "CustomBL: MemCardInfo protocol missing (%r), forcing Fastboot\n",
            Status));
    BootIntoFastboot = TRUE;
  } else {
    StorageReady = TRUE;
    Status = DeviceInfoInit ();
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_WARN,
              "CustomBL: DeviceInfoInit failed (%r), continuing\n", Status));
    }

    Status = EnumeratePartitions ();
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_WARN,
              "CustomBL: EnumeratePartitions failed (%r), forcing Fastboot\n",
              Status));
      BootIntoFastboot = TRUE;
    } else {
      UpdatePartitionEntries ();
      MultiSlotBoot = PartitionHasMultiSlot ((CONST CHAR16 *)L"boot");
      if (MultiSlotBoot) {
        FindPtnActiveSlot ();
      }
    }
  }

  Status = TryGetRebootReason (&BootReason);
  if (!EFI_ERROR (Status)) {
    switch (BootReason) {
    case FASTBOOT_MODE:
      BootIntoFastboot = TRUE;
      break;
    case RECOVERY_MODE:
      BootIntoRecovery = TRUE;
      break;
    case ALARM_BOOT:
      BootReasonAlarm = TRUE;
      break;
    case SILENT_MODE:
      SilentBootMode = SILENT_MODE;
      break;
    case NON_SILENT_MODE:
      SilentBootMode = NON_SILENT_MODE;
      break;
    case FORCED_SILENT:
      SilentBootMode = FORCED_SILENT;
      break;
    case FORCED_NON_SILENT:
      SilentBootMode = FORCED_NON_SILENT;
      break;
    default:
      break;
    }
  }

  if (StorageReady && !BootIntoFastboot) {
    Status = RecoveryInit (&BootIntoRecovery);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_VERBOSE, "CustomBL: RecoveryInit ignored (%r)\n", Status));
    }

    /* Match stock ABL (0x59f4-0x5a18): sync Oplus boot mode to recovery (1). */
    if (BootIntoRecovery && OplusGetBootMode () != 34U) {
      DEBUG ((EFI_D_INFO,
              "CustomBL: Syncing Oplus boot mode to recovery (1)\n"));
      OplusSetBootMode (1U);
    }
  }

  Status = BoardInit ();
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_WARN,
            "CustomBL: BoardInit incomplete (%r), continuing\n", Status));
  }

  if (!GetVmData ()) {
    DEBUG ((EFI_D_INFO, "CustomBL: VM Hyp calls not present\n"));
  }

#ifdef CUSTOM_FB_ONLY
  BootIntoFastboot = TRUE;
#endif

  if (!BootIntoFastboot) {
    CUSTOM_BOOT_ACTION Action = CustomFbWaitForBootKey (CUSTOM_BOOT_WINDOW_MS);
    if (Action == CUSTOM_BOOT_ACTION_FASTBOOT) {
      DEBUG ((EFI_D_INFO, "CustomBL: VOL- pressed -> entering Fastboot\n"));
      BootIntoFastboot = TRUE;
    } else {
      BootInfo Info;
      ZeroMem (&Info, sizeof (Info));
      Info.MultiSlotBoot = MultiSlotBoot;
      Info.BootIntoRecovery = BootIntoRecovery;
      Info.BootReasonAlarm = BootReasonAlarm;
      Info.FlashlessBoot = FALSE;
      Info.SilentBootMode = SilentBootMode;

      CustomFbShowBootStatus (
          BootIntoRecovery ? CUSTOM_BOOT_REC_TEXT : CUSTOM_BOOT_NOW_TEXT,
          FALSE);
      DEBUG ((EFI_D_INFO,
              "CustomBL: Loading Android (multi_slot=%d recovery=%d)\n",
              MultiSlotBoot, BootIntoRecovery));

      Status = LoadImageAndAuth (&Info, FALSE, FALSE
#ifndef USE_DUMMY_BCC
                                 , &BccParamsRecvdFromAVB
#endif
                                );
      if (Status == EFI_SUCCESS) {
        Status = BootLinux (&Info);
      }

      /* Any load/boot failure falls back cleanly to Fastboot (zero boot loop). */
      DEBUG ((EFI_D_ERROR,
              "CustomBL: Android boot failed (%r), falling back to Fastboot\n",
              Status));
      AsciiSPrint (ErrBuf, sizeof (ErrBuf),
                   "Boot failed (%r) -> Fastboot", Status);
      CustomFbShowBootStatus (ErrBuf, TRUE);
      MicroSecondDelay (1500000);
    }
  }

  /* Enter Fastboot (no GBL / efisp chainloading). */
  DEBUG ((EFI_D_INFO, "CustomBL: Entering FastbootInitialize()\n"));
  Status = FastbootInitialize ();
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "CustomBL: FastbootInitialize returned %r\n", Status));
  }

  __stack_chk_guard = DEFAULT_STACK_CHK_GUARD;
  DeInitThreadUnsafeStack ();

  return Status;
}
