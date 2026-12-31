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
#include <FastbootLib/FastbootCmds.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DrawUI.h>
#include <Library/FastbootMenu.h>
#include <Library/LinuxLoaderLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MenuKeysDetection.h>
#include <Library/PartitionTableUpdate.h>
#include <Library/PrintLib.h>
#include <Library/ShutdownServices.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextInEx.h>
#include <Uefi.h>

STATIC EFI_EVENT mKeyTimerEvent = NULL;
STATIC UINT32 mCurrentOption = 0;
STATIC volatile INTN mPendingAction = NOACTION;
STATIC volatile BOOLEAN mActionInProgress = FALSE;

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

STATIC EFI_STATUS
ZeroFillPartition (IN EFI_BLOCK_IO_PROTOCOL *BlockIo)
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINT64 PartitionSize;
  UINT32 BlockSize;
  UINTN ChunkSize;
  UINTN Pages;
  VOID *ZeroBuf;
  UINT64 Remaining;
  EFI_LBA Lba = 0;

  if (BlockIo == NULL || BlockIo->Media == NULL ||
      BlockIo->WriteBlocks == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  BlockSize = BlockIo->Media->BlockSize;
  PartitionSize = GetPartitionSize (BlockIo);
  if (BlockSize == 0 || PartitionSize == 0 ||
      (PartitionSize % BlockSize) != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }

  ChunkSize = 64U * 1024U;
  if (ChunkSize > PartitionSize) {
    ChunkSize = (UINTN)PartitionSize;
  }
  ChunkSize = (ChunkSize / BlockSize) * BlockSize;
  if (ChunkSize == 0) {
    ChunkSize = BlockSize;
  }

  Pages = EFI_SIZE_TO_PAGES (ChunkSize);
  ZeroBuf = AllocatePages (Pages);
  if (ZeroBuf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  ZeroMem (ZeroBuf, ChunkSize);

  Remaining = PartitionSize;
  while (Remaining > 0) {
    UINTN WriteSize = (Remaining > ChunkSize) ? ChunkSize : (UINTN)Remaining;
    Status = BlockIo->WriteBlocks (BlockIo, BlockIo->Media->MediaId,
                                   Lba, WriteSize, ZeroBuf);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_ERROR,
              "CustomFB: ZeroFill WriteBlocks LBA=%lu size=%u failed: %r\n",
              Lba, WriteSize, Status));
      break;
    }
    Lba += WriteSize / BlockSize;
    Remaining -= WriteSize;
  }

  FreePages (ZeroBuf, Pages);

  if (!EFI_ERROR (Status) && BlockIo->FlushBlocks != NULL) {
    Status = BlockIo->FlushBlocks (BlockIo);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_ERROR, "CustomFB: ZeroFill FlushBlocks failed: %r\n",
              Status));
    }
  }

  return Status;
}

STATIC EFI_STATUS
LocatePartitionHandles (IN CHAR16 *PartitionName,
                        OUT HandleInfo *HandleInfoList,
                        IN OUT UINT32 *MaxHandles)
{
  EFI_STATUS Status;
  PartiSelectFilter Filter;
  UINT32 Attribs;

  if (PartitionName == NULL || HandleInfoList == NULL ||
      MaxHandles == NULL || *MaxHandles == 0) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (&Filter, sizeof (Filter));
  Filter.PartitionLabel = PartitionName;

  Attribs = BLK_IO_SEL_PARTITIONED_GPT |
            BLK_IO_SEL_MEDIA_TYPE_NON_REMOVABLE |
            BLK_IO_SEL_MATCH_PARTITION_LABEL;

  Status = GetBlkIOHandles (Attribs, &Filter, HandleInfoList, MaxHandles);
  if (EFI_ERROR (Status)) {
    *MaxHandles = 0;
    return Status;
  }
  if (*MaxHandles == 0) {
    return EFI_NOT_FOUND;
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
ErasePartitionHandles (IN CONST CHAR16 *PartitionName,
                       IN HandleInfo *HandleInfoList,
                       IN UINT32 HandleCount)
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINT32 Idx;

  if (HandleInfoList == NULL || HandleCount == 0) {
    return EFI_NOT_FOUND;
  }

  for (Idx = 0; Idx < HandleCount; Idx++) {
    EFI_BLOCK_IO_PROTOCOL *BlockIo = HandleInfoList[Idx].BlkIo;
    EFI_HANDLE *Handle = HandleInfoList[Idx].Handle;
    UINT64 Size;

    if (BlockIo == NULL || BlockIo->Media == NULL || Handle == NULL) {
      DEBUG ((EFI_D_ERROR, "CustomFB: Invalid BlockIo/Handle for %s[%u]\n",
              PartitionName, Idx));
      return EFI_VOLUME_CORRUPTED;
    }

    if (BlockIo->Media->ReadOnly) {
      DEBUG ((EFI_D_ERROR, "CustomFB: Partition %s[%u] is read-only\n",
              PartitionName, Idx));
      return EFI_WRITE_PROTECTED;
    }

    Size = GetPartitionSize (BlockIo);
    DEBUG ((EFI_D_INFO,
            "CustomFB: Erasing partition %s[%u] (size=%lu bytes, blk=%u)\n",
            PartitionName, Idx, Size, BlockIo->Media->BlockSize));

    Status = ErasePartition (BlockIo, Handle);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_WARN,
              "CustomFB: ErasePartition(%s[%u]) failed (%r), falling back to zero-fill\n",
              PartitionName, Idx, Status));
      Status = ZeroFillPartition (BlockIo);
      if (EFI_ERROR (Status)) {
        DEBUG ((EFI_D_ERROR,
                "CustomFB: ZeroFillPartition(%s[%u]) failed (%r)\n",
                PartitionName, Idx, Status));
        return Status;
      }
    } else if (BlockIo->FlushBlocks != NULL) {
      EFI_STATUS FlushStatus = BlockIo->FlushBlocks (BlockIo);
      if (EFI_ERROR (FlushStatus)) {
        DEBUG ((EFI_D_WARN,
                "CustomFB: FlushBlocks(%s[%u]) after erase returned %r\n",
                PartitionName, Idx, FlushStatus));
      }
    }
  }

  return EFI_SUCCESS;
}

STATIC VOID
ExecuteEraseDdrAndReboot (VOID)
{
  EFI_STATUS Status;
  EFI_STATUS BackupLocateStatus;
  HandleInfo DdrHandles[4];
  HandleInfo BackupHandles[4];
  UINT32 DdrCount = ARRAY_SIZE (DdrHandles);
  UINT32 BackupCount = ARRAY_SIZE (BackupHandles);
  BOOLEAN HasBackup = FALSE;
  CHAR8 StatusBuf[64];

  DEBUG ((EFI_D_INFO,
          "CustomFB: Action -> Erase DDR partition(including ddr_backup) and reboot\n"));

  WaitForFlashFinished ();

  CustomFbUiSetActionStatus ("ERASING DDR & DDR_BACKUP...", FALSE, FALSE);

  /* Locate ddr (required) and ddr_backup (erased whenever present). */
  ZeroMem (DdrHandles, sizeof (DdrHandles));
  Status = LocatePartitionHandles ((CHAR16 *)L"ddr", DdrHandles, &DdrCount);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "CustomFB: Partition 'ddr' locate failed: %r\n", Status));
    AsciiSPrint (StatusBuf, sizeof (StatusBuf), "DDR NOT FOUND (%r)", Status);
    CustomFbUiSetActionStatus (StatusBuf, FALSE, TRUE);
    return;
  }

  ZeroMem (BackupHandles, sizeof (BackupHandles));
  BackupLocateStatus = LocatePartitionHandles (
      (CHAR16 *)L"ddr_backup", BackupHandles, &BackupCount);
  if (!EFI_ERROR (BackupLocateStatus) && BackupCount > 0) {
    HasBackup = TRUE;
  } else if (BackupLocateStatus == EFI_NOT_FOUND) {
    DEBUG ((EFI_D_WARN,
            "CustomFB: Partition 'ddr_backup' not found; erasing 'ddr' only\n"));
  } else {
    DEBUG ((EFI_D_ERROR,
            "CustomFB: Partition 'ddr_backup' locate failed: %r\n",
            BackupLocateStatus));
    AsciiSPrint (StatusBuf, sizeof (StatusBuf),
                 "DDR_BACKUP ERR (%r)", BackupLocateStatus);
    CustomFbUiSetActionStatus (StatusBuf, FALSE, TRUE);
    return;
  }

  /* Erase ddr_backup first so a backup erase failure leaves ddr untouched. */
  if (HasBackup) {
    Status = ErasePartitionHandles (L"ddr_backup", BackupHandles, BackupCount);
    if (EFI_ERROR (Status)) {
      AsciiSPrint (StatusBuf, sizeof (StatusBuf),
                   "ERASE DDR_BACKUP FAIL (%r)", Status);
      CustomFbUiSetActionStatus (StatusBuf, FALSE, TRUE);
      return;
    }
  }

  Status = ErasePartitionHandles (L"ddr", DdrHandles, DdrCount);
  if (EFI_ERROR (Status)) {
    AsciiSPrint (StatusBuf, sizeof (StatusBuf), "ERASE DDR FAIL (%r)", Status);
    CustomFbUiSetActionStatus (StatusBuf, FALSE, TRUE);
    return;
  }

  if (HasBackup) {
    DEBUG ((EFI_D_INFO,
            "CustomFB: Erased 'ddr' and 'ddr_backup' successfully; cold rebooting for DDR training\n"));
    CustomFbUiSetActionStatus ("DDR & DDR_BACKUP ERASED - REBOOTING...", TRUE, FALSE);
  } else {
    DEBUG ((EFI_D_INFO,
            "CustomFB: Erased 'ddr' successfully (no 'ddr_backup'); cold rebooting for DDR training\n"));
    CustomFbUiSetActionStatus ("DDR ERASED - REBOOTING...", TRUE, FALSE);
  }

  MicroSecondDelay (500000);
  RebootDevice (NORMAL_MODE);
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
  case ERASE_DDR_REBOOT:
    ExecuteEraseDdrAndReboot ();
    break;
  default:
    break;
  }
}

VOID
MenuKeysProcessPendingAction (VOID)
{
  INTN Action;
  EFI_TPL OldTpl;

  OldTpl = gBS->RaiseTPL (TPL_CALLBACK);
  Action = mPendingAction;
  if (Action == NOACTION || mActionInProgress) {
    gBS->RestoreTPL (OldTpl);
    return;
  }
  mPendingAction = NOACTION;
  mActionInProgress = TRUE;
  gBS->RestoreTPL (OldTpl);

  ExecuteAction (Action);

  OldTpl = gBS->RaiseTPL (TPL_CALLBACK);
  mPendingAction = NOACTION;
  mActionInProgress = FALSE;
  gBS->RestoreTPL (OldTpl);
}

STATIC VOID
HandleKeyAction (IN UINT32 ScanCode, IN CHAR16 UnicodeChar)
{
  UINT32 Count = CustomFbUiGetOptionCount ();

  if (Count == 0 || mActionInProgress || mPendingAction != NOACTION) {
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
    INTN Action = CustomFbUiGetOptionAction (mCurrentOption);
    if (Action >= 0 && Action != NOACTION) {
      /*
       * Defer execution to TPL_APPLICATION via MenuKeysProcessPendingAction()
       * so BlockIo / EraseBlocks / WaitForEvent never run inside TPL_CALLBACK.
       */
      mPendingAction = Action;
    }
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
    MenuKeysProcessPendingAction ();
    MicroSecondDelay (50000);
  }
}

EFI_STATUS EFIAPI
MenuKeysDetectionInit (IN VOID *mMenuInfo)
{
  EFI_STATUS Status;

  mCurrentOption = 0;
  mPendingAction = NOACTION;
  mActionInProgress = FALSE;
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
