/*
 * Oplus / OnePlus SM8850 (Canoe) OEM boot-handoff compatibility helpers.
 *
 * Implements fault-tolerant access to:
 *   - EFI_OPLUS_PROJECT_PROTOCOL / OPLUS_GDPR_REGION_PROTOCOL
 *   - Read-only oplusreserve1 tail-relative metadata sectors
 *   - ChipInfo serial / chipid / fstab variant / RPMB / secure_type reporting
 *   - Truthful OplusSec QSEECom TA RPMB boot_info updates
 *
 * Never modifies oplusreserve1, never spoofs lock/AVB state, never asserts.
 *
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/LinuxLoaderLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/OplusPlatform.h>
#include <Library/PartitionTableUpdate.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/EFIChipInfo.h>
#include <Protocol/EFIPmicPon.h>
#include <Protocol/EFIQseecom.h>
#include <Protocol/EFIScm.h>
#include <Protocol/Hash2.h>
#include <Protocol/scm_sip_interface.h>
#include <Guid/GlobalVariable.h>

STATIC_ASSERT (OFFSET_OF (EFI_OPLUS_PROJECT_PROTOCOL, GetProject) == 0x08,
               "GetProject offset mismatch");
STATIC_ASSERT (OFFSET_OF (EFI_OPLUS_PROJECT_PROTOCOL, GetPcbVersion) == 0x18,
               "GetPcbVersion offset mismatch");
STATIC_ASSERT (OFFSET_OF (EFI_OPLUS_PROJECT_PROTOCOL, GetRegion) == 0x28,
               "GetRegion offset mismatch");
STATIC_ASSERT (OFFSET_OF (EFI_OPLUS_PROJECT_PROTOCOL, SetBootMode) == 0x30,
               "SetBootMode offset mismatch");
STATIC_ASSERT (OFFSET_OF (EFI_OPLUS_PROJECT_PROTOCOL, GetBootMode) == 0x38,
               "GetBootMode offset mismatch");
STATIC_ASSERT (OFFSET_OF (EFI_OPLUS_PROJECT_PROTOCOL, GetKasanState) == 0x50,
               "GetKasanState offset mismatch");
STATIC_ASSERT (OFFSET_OF (EFI_OPLUS_PROJECT_PROTOCOL, GetGaugeId) == 0x70,
               "GetGaugeId offset mismatch");
STATIC_ASSERT (OFFSET_OF (EFI_OPLUS_PROJECT_PROTOCOL, IsMidPlatSkuSupp) == 0x80,
               "IsMidPlatSkuSupp offset mismatch");
STATIC_ASSERT (OFFSET_OF (EFI_OPLUS_PROJECT_PROTOCOL, GetMidPlatFeature) == 0x88,
               "GetMidPlatFeature offset mismatch");
STATIC_ASSERT (OFFSET_OF (OPLUS_GDPR_REGION_PROTOCOL, GetRegionId) == 0x1A8,
               "GDPR GetRegionId offset mismatch");
STATIC_ASSERT (sizeof (OPLUS_RPMB_BOOT_INFO) == OPLUS_RPMB_BOOT_INFO_SIZE,
               "OPLUS_RPMB_BOOT_INFO must be 1024 bytes");
STATIC_ASSERT (OFFSET_OF (OPLUS_RPMB_BOOT_INFO, PatchLevel) == 0x3C,
               "PatchLevel offset mismatch");
STATIC_ASSERT (OFFSET_OF (OPLUS_RPMB_BOOT_INFO, Sha256) == OPLUS_RPMB_HASH_OFFSET,
               "Sha256 offset mismatch");

STATIC EFI_GUID mOplusProjectProtocolGuid = EFI_OPLUS_PROJECT_PROTOCOL_GUID;
STATIC EFI_GUID mOplusGdprRegionProtocolGuid = OPLUS_GDPR_REGION_PROTOCOL_GUID;
STATIC EFI_GUID mOplusSecTaGuid = OPLUS_SEC_TA_GUID;

STATIC EFI_OPLUS_PROJECT_PROTOCOL *mOplusProject = NULL;
STATIC BOOLEAN mOplusProjectProbed = FALSE;

STATIC CHAR8   mAvbPubKeySha256Hex[OPLUS_RPMB_SHA256_SIZE * 2 + 1] = {0};
STATIC BOOLEAN mAvbPubKeySha256Valid = FALSE;

STATIC EFI_OPLUS_PROJECT_PROTOCOL *
LocateOplusProject (VOID)
{
  EFI_STATUS Status;

  if (!mOplusProjectProbed) {
    mOplusProjectProbed = TRUE;
    Status = gBS->LocateProtocol (&mOplusProjectProtocolGuid, NULL,
                                  (VOID **)&mOplusProject);
    if (EFI_ERROR (Status) || mOplusProject == NULL) {
      mOplusProject = NULL;
      DEBUG ((EFI_D_WARN,
              "Oplus: EFI_OPLUS_PROJECT_PROTOCOL unavailable (%r)\n", Status));
    }
  }
  return mOplusProject;
}

BOOLEAN
OplusIsProjectProtocolAvailable (VOID)
{
  return (LocateOplusProject () != NULL);
}

UINT32
OplusGetProject (VOID)
{
  EFI_OPLUS_PROJECT_PROTOCOL *Proj = LocateOplusProject ();
  UINT32 Value = 0;

  if (Proj == NULL || Proj->GetProject == NULL) {
    return 0;
  }
  if (EFI_ERROR (Proj->GetProject (&Value))) {
    return 0;
  }
  return Value;
}

UINT32
OplusGetPcbVersion (VOID)
{
  EFI_OPLUS_PROJECT_PROTOCOL *Proj = LocateOplusProject ();
  UINT32 Value = 0;

  if (Proj == NULL || Proj->GetPcbVersion == NULL) {
    return 0;
  }
  if (EFI_ERROR (Proj->GetPcbVersion (&Value))) {
    return 0;
  }
  return Value;
}

UINT8
OplusGetRegion (VOID)
{
  EFI_OPLUS_PROJECT_PROTOCOL *Proj = LocateOplusProject ();
  UINT8 Value = 0;

  if (Proj == NULL || Proj->GetRegion == NULL) {
    return 0;
  }
  if (EFI_ERROR (Proj->GetRegion (&Value))) {
    return 0;
  }
  return Value;
}

VOID
OplusSetBootMode (IN UINT8 Mode)
{
  EFI_OPLUS_PROJECT_PROTOCOL *Proj = LocateOplusProject ();

  if (Proj == NULL || Proj->SetBootMode == NULL) {
    return;
  }
  Proj->SetBootMode (Mode);
}

UINT8
OplusGetBootMode (VOID)
{
  EFI_OPLUS_PROJECT_PROTOCOL *Proj = LocateOplusProject ();
  UINT8 Value = 0;

  if (Proj == NULL || Proj->GetBootMode == NULL) {
    return 0;
  }
  if (EFI_ERROR (Proj->GetBootMode (&Value))) {
    return 0;
  }
  return Value;
}

UINT32
OplusGetKasanState (VOID)
{
  EFI_OPLUS_PROJECT_PROTOCOL *Proj = LocateOplusProject ();

  if (Proj == NULL || Proj->GetKasanState == NULL) {
    return 0;
  }
  return Proj->GetKasanState ();
}

UINT8
OplusGetGaugeId (VOID)
{
  EFI_OPLUS_PROJECT_PROTOCOL *Proj = LocateOplusProject ();
  UINT8 Value = 0;

  if (Proj == NULL || Proj->GetGaugeId == NULL) {
    return 0;
  }
  if (EFI_ERROR (Proj->GetGaugeId (&Value))) {
    return 0;
  }
  return Value;
}

UINT32
OplusGetGdprRegionId (VOID)
{
  OPLUS_GDPR_REGION_PROTOCOL *Gdpr = NULL;
  EFI_STATUS Status;
  UINT32 RegionId = 0;

  Status = gBS->LocateProtocol (&mOplusGdprRegionProtocolGuid, NULL,
                                (VOID **)&Gdpr);
  if (EFI_ERROR (Status) || Gdpr == NULL || Gdpr->GetRegionId == NULL) {
    return 0;
  }
  if (EFI_ERROR (Gdpr->GetRegionId (&RegionId))) {
    return 0;
  }
  return RegionId;
}

UINT8
OplusGetMidPlatFeatureInfo (IN UINT32 Index)
{
  EFI_OPLUS_PROJECT_PROTOCOL *Proj = LocateOplusProject ();

  if (Proj == NULL || Proj->GetMidPlatFeature == NULL) {
    return 0;
  }
  return Proj->GetMidPlatFeature (Index);
}

BOOLEAN
OplusIsSkuSupported (VOID)
{
  EFI_OPLUS_PROJECT_PROTOCOL *Proj = LocateOplusProject ();
  UINT32 Project = OplusGetProject ();

  if (Proj == NULL) {
    return FALSE;
  }
  if (Proj->IsMidPlatSkuSupp != NULL && Proj->IsMidPlatSkuSupp () == 0) {
    return (OplusGetMidPlatFeatureInfo (0) != 0);
  }

  /* Match stock ABL sub_33AE8 project list. */
  if ((Project >= 0x66A9U && Project <= 0x66ADU) &&
      (((1U << (Project - 0x66A9U)) & 0x13U) != 0)) {
    return TRUE;
  }
  if ((Project >= 0x61A9U && Project <= 0x61ABU) ||
      Project == 0x60FFU || Project == 0x611FU || Project == 0x6271U) {
    return TRUE;
  }
  return FALSE;
}

UINT32
OplusGetHardwareSku (VOID)
{
  UINT32 Project = OplusGetProject ();
  UINT8  Region = OplusGetRegion ();
  UINT32 Flag1 = 0;
  UINT32 Flag2 = 1;

  /* Match stock ABL sub_33BC0. */
  if (Project == 0x6271U) {
    Flag1 = 1;
  } else if ((Project == 0x612DU || Project == 0x611FU) && Region == 4) {
    Flag1 = 1;
  }

  /* Match stock ABL sub_33C40. */
  if ((Project >= 0x66A9U && Project <= 0x66ADU &&
       (((1U << (Project - 0x66A9U)) & 0x13U) != 0)) ||
      Project == 0x680BU) {
    Flag2 = (Region == 3) ? 1U : 0U;
  } else if (Project >= 0x68BBU && Project <= (0x68BBU + 0x15U) &&
             (((1U << (Project - 0x68BBU)) & 0x00300001U) != 0)) {
    Flag2 = 0;
  } else if (Project == 0x6117U || Project == 0x612DU || Project == 0x64F1U) {
    Flag2 = 0;
  }

  return ((Flag1 << 3) | (Flag2 << 4) | 7U) & 0xFFU;
}

EFI_STATUS
OplusReadReserve1Block (IN UINT32 SectorOffset,
                        OUT VOID *Buffer,
                        IN UINTN  BufferSize)
{
  EFI_STATUS Status;
  PartiSelectFilter Filter;
  HandleInfo HandleInfoList[4];
  UINT32 MaxHandles = ARRAY_SIZE (HandleInfoList);
  EFI_BLOCK_IO_PROTOCOL *BlkIo;
  UINT64 LastLba;
  UINT64 TargetLba;
  UINT32 BlockSize;
  VOID *Scratch = NULL;

  if (Buffer == NULL || BufferSize == 0 ||
      SectorOffset >= OPLUS_RESERVE1_MAX_OFFSET) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (&Filter, sizeof (Filter));
  ZeroMem (HandleInfoList, sizeof (HandleInfoList));
  Filter.PartitionLabel = (CHAR16 *)L"oplusreserve1";

  Status = GetBlkIOHandles (
      BLK_IO_SEL_PARTITIONED_GPT | BLK_IO_SEL_MATCH_PARTITION_LABEL |
          BLK_IO_SEL_STRING_CASE_INSENSITIVE,
      &Filter, HandleInfoList, &MaxHandles);
  if (EFI_ERROR (Status) || MaxHandles == 0 || HandleInfoList[0].BlkIo == NULL ||
      HandleInfoList[0].BlkIo->Media == NULL) {
    return EFI_NOT_FOUND;
  }

  if (MaxHandles > 1) {
    DEBUG ((EFI_D_WARN,
            "Oplus: multiple oplusreserve1 handles (%u), skipping read\n",
            MaxHandles));
    return EFI_VOLUME_CORRUPTED;
  }

  BlkIo = HandleInfoList[0].BlkIo;
  BlockSize = BlkIo->Media->BlockSize;
  LastLba = BlkIo->Media->LastBlock;

  if (BlockSize == 0 || BlockSize > 65536U || LastLba < 0x7FFULL) {
    return EFI_DEVICE_ERROR;
  }

  TargetLba = (UINT64)SectorOffset + (LastLba - 0x7FFULL);
  if (TargetLba > LastLba) {
    return EFI_BAD_BUFFER_SIZE;
  }

  if (BufferSize >= BlockSize) {
    Status = BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, TargetLba,
                                BlockSize, Buffer);
  } else {
    Scratch = AllocateZeroPool (BlockSize);
    if (Scratch == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
    Status = BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, TargetLba,
                                BlockSize, Scratch);
    if (!EFI_ERROR (Status)) {
      CopyMem (Buffer, Scratch, BufferSize);
    }
    FreePool (Scratch);
  }

  return Status;
}

STATIC BOOLEAN
OplusIsAllowKpoc (VOID)
{
  CHAR8 Buf[64];
  UINT32 SectorOffset;
  EFI_STATUS Status;

  ZeroMem (Buf, sizeof (Buf));
  SectorOffset = (CheckRootDeviceType () == EMMC)
                     ? OPLUS_RES1_KPOC_SEC_EMMC
                     : OPLUS_RES1_KPOC_SEC_UFS;
  Status = OplusReadReserve1Block (SectorOffset, Buf, sizeof (Buf));
  if (EFI_ERROR (Status)) {
    return FALSE;
  }
  return (AsciiStrnCmp (Buf + 0x0E, "allow_kpoc", 10) == 0);
}

STATIC EFI_STATUS
OplusGetPonReason (OUT EFI_PM_PON_REASON_TYPE *PonReason)
{
  EFI_QCOM_PMIC_PON_PROTOCOL *PmicPon = NULL;
  EFI_STATUS Status;

  if (PonReason == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem (PonReason, sizeof (*PonReason));

  Status = gBS->LocateProtocol (&gQcomPmicPonProtocolGuid, NULL,
                                (VOID **)&PmicPon);
  if (EFI_ERROR (Status) || PmicPon == NULL || PmicPon->GetPonReason == NULL) {
    return EFI_NOT_FOUND;
  }

  return PmicPon->GetPonReason (0, PonReason);
}

CONST CHAR8 *
OplusGetBootModeString (VOID)
{
  UINT8 Mode = OplusGetBootMode ();
  EFI_PM_PON_REASON_TYPE PonReason;
  UINT8 PonByte = 0;

  switch (Mode) {
  case 1:
  case 34:
  case '.': /* 46 */
    return "recovery";
  case 3:
    return "rtc";
  case 4:
  case 5:
  case 6:
  case 62:
  case 63:
    return "reboot";
  case '\'': /* 39 */
    return "kernel";
  case '(': /* 40 */
    return "modem";
  case ')': /* 41 */
    return "android";
  case 2:
  case '*': /* 42 */
  case '+': /* 43 */
  case ',': /* 44 */
  case '-': /* 45 */
  default:
    if (!EFI_ERROR (OplusGetPonReason (&PonReason))) {
      CopyMem (&PonByte, &PonReason, sizeof (PonByte));
    }
    if ((PonByte & 0x81U) != 0) {
      return "normal";
    }
    if ((PonByte & 0x58U) != 0) {
      return OplusIsAllowKpoc () ? "charger" : "normal";
    }
    if (PonByte > 0x1FU) {
      return "charger";
    }
    if ((PonByte & 0x02U) != 0) {
      return "smpl";
    }
    return "normal";
  }
}

CONST CHAR8 *
OplusGetFtmModeString (VOID)
{
  switch (OplusGetBootMode ()) {
  case 33: return "ftmsilence";  /* '!' */
  case 34: return "ftmrecovery"; /* '"' */
  case 35: return "ftmsau";      /* '#' */
  case 36: return "ftmrf";       /* '$' */
  case 37: return "ftmwifi";     /* '%' */
  case 38: return "ftmmos";      /* '&' */
  case 42: return "factory2";    /* '*' */
  case 46: return "ftmsafe";     /* '.' */
  case 49: return "ftmaging";    /* '1' */
  default: return NULL;
  }
}

CONST CHAR8 *
OplusGetFstabMode (VOID)
{
  INT32 VmPersistIdx = GetPartitionIndex ((CHAR16 *)L"vm-persist");
  INT32 VmBootsysIdx = GetPartitionIndex ((CHAR16 *)L"vm-bootsys_a");

  /* Match stock ABL 0x8e98 logic exactly. */
  if (VmPersistIdx == INVALID_PTN) {
    return (VmBootsysIdx == INVALID_PTN) ? "novm" : "novp";
  }
  return (VmBootsysIdx == INVALID_PTN) ? "novb" : "default";
}

BOOLEAN
OplusIsDebugConsoleEnabled (VOID)
{
  CHAR8 Buf[32];

  if (OplusGetBootMode () == 38) {
    return TRUE;
  }
  ZeroMem (Buf, sizeof (Buf));
  if (!EFI_ERROR (OplusReadReserve1Block (OPLUS_RES1_DEBUG_UART_SEC, Buf,
                                          sizeof (Buf)))) {
    if (AsciiStrnCmp (Buf, "ENABLE_UART:TRUE", 16) == 0) {
      return TRUE;
    }
  }
  return FALSE;
}

EFI_STATUS
OplusGetChipSerialHex (OUT CHAR8  *OutBuf,
                       IN  UINTN   OutLen,
                       IN  BOOLEAN Padded64)
{
  EFI_CHIPINFO_PROTOCOL *ChipInfo = NULL;
  EFIChipInfoSerialNumType Serial = 0;
  EFI_STATUS Status;

  if (OutBuf == NULL || OutLen < 17) {
    return EFI_INVALID_PARAMETER;
  }
  OutBuf[0] = '\0';

  Status = gBS->LocateProtocol (&gEfiChipInfoProtocolGuid, NULL,
                                (VOID **)&ChipInfo);
  if (EFI_ERROR (Status) || ChipInfo == NULL ||
      ChipInfo->GetSerialNumber == NULL) {
    return EFI_NOT_FOUND;
  }

  Status = ChipInfo->GetSerialNumber (ChipInfo, &Serial);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (Padded64) {
    AsciiSPrint (OutBuf, OutLen, "%016lx", (UINT64)Serial);
  } else {
    AsciiSPrint (OutBuf, OutLen, "%x", Serial);
  }
  return EFI_SUCCESS;
}

STATIC UINT8
ParseNvidBits (IN CONST CHAR8 *Ptr)
{
  UINT8 Value = 0;
  UINTN Idx;

  for (Idx = 0; Idx < 8; Idx++) {
    if (Ptr[Idx] == '1') {
      Value |= (UINT8)(1U << (7U - Idx));
    } else if (Ptr[Idx] != '0') {
      return 0;
    }
  }
  return Value;
}

UINT8
OplusGetNvidRegion (VOID)
{
  CHAR8 Buf[128];
  UINT8 Nvid;

  ZeroMem (Buf, sizeof (Buf));
  if (!EFI_ERROR (OplusReadReserve1Block (OPLUS_RES1_NVID_SEC_PRIMARY, Buf,
                                          sizeof (Buf)))) {
    Nvid = ParseNvidBits (Buf);
    if (Nvid != 0) {
      return Nvid;
    }
  }

  ZeroMem (Buf, sizeof (Buf));
  if (!EFI_ERROR (OplusReadReserve1Block (OPLUS_RES1_NVID_SEC_BACKUP, Buf,
                                          sizeof (Buf)))) {
    return ParseNvidBits (Buf + 64);
  }
  return 0;
}

UINT32
OplusGetMdBufferSize (VOID)
{
  CHAR8 Buf[16];
  UINT32 Value = 0;
  UINTN Idx;

  ZeroMem (Buf, sizeof (Buf));
  if (EFI_ERROR (OplusReadReserve1Block (OPLUS_RES1_MD_BUFSIZE_SEC, Buf,
                                         sizeof (Buf)))) {
    return 0;
  }
  for (Idx = 0; Idx < sizeof (Buf); Idx++) {
    if (Buf[Idx] < '0' || Buf[Idx] > '9') {
      break;
    }
    Value = Value * 10U + (UINT32)(Buf[Idx] - '0');
    if (Value > 200U) {
      return 0;
    }
  }
  return Value;
}

BOOLEAN
OplusIsEscapeMode (VOID)
{
  CHAR8 Buf[16];

  ZeroMem (Buf, sizeof (Buf));
  if (EFI_ERROR (OplusReadReserve1Block (OPLUS_RES1_ESCAPE_MODE_SEC, Buf,
                                         sizeof (Buf)))) {
    return FALSE;
  }
  return (Buf[0] == '1');
}

STATIC EFI_STATUS
OplusReadRawSecurityState (OUT UINT32 *SecurityStateOut)
{
  QCOM_SCM_PROTOCOL *Scm = NULL;
  UINT64 Parameters[SCM_MAX_NUM_PARAMETERS] = {0};
  UINT64 Results[SCM_MAX_NUM_RESULTS] = {0};
  tz_get_secure_state_rsp_t *Rsp = (tz_get_secure_state_rsp_t *)Results;
  EFI_STATUS Status;

  if (SecurityStateOut == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Status = gBS->LocateProtocol (&gQcomScmProtocolGuid, NULL, (VOID **)&Scm);
  if (EFI_ERROR (Status) || Scm == NULL || Scm->ScmSipSysCall == NULL) {
    return EFI_NOT_FOUND;
  }

  Status = Scm->ScmSipSysCall (Scm, TZ_INFO_GET_SECURE_STATE,
                               TZ_INFO_GET_SECURE_STATE_PARAM_ID,
                               Parameters, Results);
  if (EFI_ERROR (Status) || Rsp->common_rsp.status != 1) {
    return EFI_DEVICE_ERROR;
  }

  *SecurityStateOut = Rsp->status_0;
  return EFI_SUCCESS;
}

EFI_STATUS
OplusGetRpmbEnabled (OUT BOOLEAN *RpmbEnabled)
{
  UINT32 State = 0;
  EFI_STATUS Status;

  if (RpmbEnabled == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Status = OplusReadRawSecurityState (&State);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  /* Match stock ABL 0x8e98: bit 5 clear => rpmb_enabled=1, set => 0. */
  *RpmbEnabled = ((State & 0x20U) == 0);
  return EFI_SUCCESS;
}

EFI_STATUS
OplusGetSecureType (OUT CONST CHAR8 **SecureTypeStr)
{
  UINT8 LcsState = 0;
  UINTN DataSize = sizeof (LcsState);
  EFI_STATUS VarStatus;
  UINT32 SecState = 0;
  EFI_STATUS SecStatus;
  BOOLEAN IsSecBoot;

  if (SecureTypeStr == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  VarStatus = gRT->GetVariable (L"oemLcsDevState", &gEfiGlobalVariableGuid,
                                NULL, &DataSize, &LcsState);
  if (VarStatus == EFI_NOT_FOUND) {
    return EFI_NOT_FOUND;
  }

  SecStatus = OplusReadRawSecurityState (&SecState);
  if (EFI_ERROR (SecStatus)) {
    *SecureTypeStr = "4";
    return EFI_SUCCESS;
  }

  /* Match stock ABL sub_27BF0: (SecState & 0x47) == 0x40 indicates secure. */
  IsSecBoot = ((SecState & 0x47U) == 0x40U);
  if (!IsSecBoot) {
    *SecureTypeStr = "0";
    return EFI_SUCCESS;
  }

  if (EFI_ERROR (VarStatus)) {
    *SecureTypeStr = "4";
    return EFI_SUCCESS;
  }

  *SecureTypeStr = (LcsState != 0) ? "2" : "3";
  return EFI_SUCCESS;
}

VOID
OplusSetAvbPubKeySha256Hex (IN CONST UINT8 *Digest, IN UINTN DigestLen)
{
  STATIC CONST CHAR8 Hex[] = "0123456789abcdef";
  UINTN Idx;

  if (Digest == NULL || DigestLen != OPLUS_RPMB_SHA256_SIZE) {
    mAvbPubKeySha256Valid = FALSE;
    mAvbPubKeySha256Hex[0] = '\0';
    return;
  }

  for (Idx = 0; Idx < OPLUS_RPMB_SHA256_SIZE; Idx++) {
    mAvbPubKeySha256Hex[Idx * 2]     = Hex[(Digest[Idx] >> 4) & 0x0FU];
    mAvbPubKeySha256Hex[Idx * 2 + 1] = Hex[Digest[Idx] & 0x0FU];
  }
  mAvbPubKeySha256Hex[OPLUS_RPMB_SHA256_SIZE * 2] = '\0';
  mAvbPubKeySha256Valid = TRUE;
}

BOOLEAN
OplusGetAvbPubKeySha256Hex (OUT CHAR8 *OutBuf, IN UINTN OutLen)
{
  if (!mAvbPubKeySha256Valid || OutBuf == NULL ||
      OutLen < sizeof (mAvbPubKeySha256Hex)) {
    return FALSE;
  }
  CopyMem (OutBuf, mAvbPubKeySha256Hex, sizeof (mAvbPubKeySha256Hex));
  return TRUE;
}

STATIC EFI_STATUS
OplusSha256 (IN  CONST VOID *Data,
             IN  UINTN       DataLen,
             OUT UINT8      *DigestOut)
{
  EFI_HASH2_PROTOCOL *Hash2 = NULL;
  EFI_HASH2_OUTPUT HashOut;
  UINTN HashSize = 0;
  EFI_STATUS Status;

  if (Data == NULL || DigestOut == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Status = gBS->LocateProtocol (&gEfiHash2ProtocolGuid, NULL, (VOID **)&Hash2);
  if (EFI_ERROR (Status) || Hash2 == NULL) {
    return EFI_NOT_FOUND;
  }

  Status = Hash2->GetHashSize (Hash2, &gEfiHashAlgorithmSha256Guid, &HashSize);
  if (EFI_ERROR (Status) || HashSize != OPLUS_RPMB_SHA256_SIZE) {
    return EFI_DEVICE_ERROR;
  }

  Status = Hash2->HashInit (Hash2, &gEfiHashAlgorithmSha256Guid);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Hash2->HashUpdate (Hash2, Data, DataLen);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  ZeroMem (&HashOut, sizeof (HashOut));
  Status = Hash2->HashFinal (Hash2, &HashOut);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  CopyMem (DigestOut, HashOut.Sha256Hash, OPLUS_RPMB_SHA256_SIZE);
  return EFI_SUCCESS;
}

/*
 * Wire format verified from stock ABL sub_308E0:
 *   Req: [UINT32 Len][UINT8 Payload[4096]]
 *   Rsp: [UINT32 OutLen][UINT8 Payload[4096]]
 *   First performs GetVersion: Req = { 4, 0, 0, 0, ... }.
 */
STATIC EFI_STATUS
OplusSecInvokeCommand (IN     CONST VOID *InBuf,
                       IN     UINT32      InLen,
                       OUT    VOID       *OutBuf,
                       IN OUT UINT32     *OutLen)
{
  QCOM_QSEECOM_PROTOCOL *Qseecom = NULL;
  UINT32 AppId = 0;
  UINT8 *ReqBuf = NULL;
  UINT8 *RspBuf = NULL;
  UINT32 RespPayloadLen;
  CONST UINT32 BufSize = 4U + OPLUS_SEC_MAX_MSG_LEN;
  EFI_STATUS Status;

  if (InBuf == NULL || OutBuf == NULL || OutLen == NULL ||
      InLen > OPLUS_SEC_MAX_MSG_LEN || *OutLen > OPLUS_SEC_MAX_MSG_LEN) {
    return EFI_INVALID_PARAMETER;
  }

  Status = gBS->LocateProtocol (&gQcomQseecomProtocolGuid, NULL,
                                (VOID **)&Qseecom);
  if (EFI_ERROR (Status) || Qseecom == NULL ||
      Qseecom->QseecomStartAppByGuid == NULL ||
      Qseecom->QseecomSendCmd == NULL ||
      Qseecom->QseecomShutdownApp == NULL) {
    return EFI_NOT_FOUND;
  }

  ReqBuf = AllocateZeroPool (BufSize);
  RspBuf = AllocateZeroPool (BufSize);
  if (ReqBuf == NULL || RspBuf == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto cleanup;
  }

  Status = Qseecom->QseecomStartAppByGuid (Qseecom, &mOplusSecTaGuid, &AppId);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_WARN, "OplusSec: QseecomStartAppByGuid failed (%r)\n", Status));
    goto cleanup;
  }

  /* GetVersion handshake (qword_57460 = 0x0000000000000004). */
  *(UINT32 *)ReqBuf = 4U;
  Status = Qseecom->QseecomSendCmd (Qseecom, AppId, ReqBuf, BufSize,
                                    RspBuf, BufSize);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_WARN, "OplusSec: GetVersion failed (%r)\n", Status));
    goto shutdown;
  }

  ZeroMem (ReqBuf, BufSize);
  ZeroMem (RspBuf, BufSize);
  *(UINT32 *)ReqBuf = InLen;
  CopyMem (ReqBuf + 4U, InBuf, InLen);

  Status = Qseecom->QseecomSendCmd (Qseecom, AppId, ReqBuf, BufSize,
                                    RspBuf, BufSize);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_WARN, "OplusSec: SendCmd failed (%r)\n", Status));
    goto shutdown;
  }

  RespPayloadLen = *(UINT32 *)RspBuf;
  if (RespPayloadLen > *OutLen) {
    Status = EFI_BUFFER_TOO_SMALL;
    goto shutdown;
  }

  *OutLen = RespPayloadLen;
  CopyMem (OutBuf, RspBuf + 4U, RespPayloadLen);
  Status = EFI_SUCCESS;

shutdown:
  if (EFI_ERROR (Qseecom->QseecomShutdownApp (Qseecom, AppId))) {
    DEBUG ((EFI_D_WARN, "OplusSec: QseecomShutdownApp failed\n"));
  }

cleanup:
  if (ReqBuf != NULL) {
    FreePool (ReqBuf);
  }
  if (RspBuf != NULL) {
    FreePool (RspBuf);
  }
  return Status;
}

EFI_STATUS
OplusSetBootInfoToRpmb (IN BOOLEAN IsSecure,
                        IN BOOLEAN IsDeviceUnlocked,
                        IN UINT32  BootMode)
{
  OPLUS_RPMB_BOOT_INFO BootInfo;
  UINT8 *CmdBuf = NULL;
  UINT8 *OutBuf = NULL;
  UINT8 Hash[OPLUS_RPMB_SHA256_SIZE];
  UINT32 OutLen;
  UINT32 CmdId;
  UINT64 NormalMask = (1ULL << 0) | (1ULL << 39) | (1ULL << 40) | (1ULL << 41);
  BOOLEAN IsAbnormal;
  EFI_STATUS Status;

  ZeroMem (&BootInfo, sizeof (BootInfo));
  ZeroMem (Hash, sizeof (Hash));

  CmdBuf = AllocateZeroPool (OPLUS_SEC_MAX_MSG_LEN);
  OutBuf = AllocateZeroPool (OPLUS_SEC_MAX_MSG_LEN);
  if (CmdBuf == NULL || OutBuf == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto cleanup;
  }

  /* 1. Read existing RPMB boot_info (CmdId = 9). */
  CmdId = OPLUS_SEC_CMD_READ_BOOTINFO;
  OutLen = OPLUS_SEC_MAX_MSG_LEN;
  Status = OplusSecInvokeCommand (&CmdId, sizeof (CmdId), OutBuf, &OutLen);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_WARN, "OplusRPMB: read boot_info skipped (%r)\n", Status));
    goto cleanup;
  }

  if (OutLen == (4U + OPLUS_RPMB_BOOT_INFO_SIZE) && *(UINT32 *)OutBuf == 0) {
    CopyMem (&BootInfo, OutBuf + 4U, sizeof (BootInfo));
  }

  Status = OplusSha256 (&BootInfo, OPLUS_RPMB_HASH_OFFSET, Hash);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_WARN, "OplusRPMB: SHA-256 unavailable (%r)\n", Status));
    goto cleanup;
  }
  if (CompareMem (BootInfo.Sha256, Hash, sizeof (Hash)) != 0) {
    DEBUG ((EFI_D_INFO, "OplusRPMB: existing hash mismatch, resetting struct\n"));
    ZeroMem (&BootInfo, sizeof (BootInfo));
  }

  /* 2. Populate truthful device/boot state (never spoofs lock state). */
  IsAbnormal = (BootMode > 41U) || (((1ULL << BootMode) & NormalMask) == 0);
  BootInfo.SecureBootState = IsSecure ? 1U : 0U;
  BootInfo.BootMode        = BootMode;
  BootInfo.LockState       = IsDeviceUnlocked ? 0U : 1U;
  BootInfo.AbnormalState   = !IsSecure ? 2U : ((IsDeviceUnlocked && IsAbnormal) ? 0U : 1U);
  BootInfo.RecoveryFlag    = (BootMode == 34U || BootMode == 1U) ? 2U : 0U;
  BootInfo.Reserved18      = 0U;
  if (IsSecure && IsDeviceUnlocked && IsAbnormal && BootMode != 34U) {
    BootInfo.ClearFlag = 0U;
  }

  ZeroMem (BootInfo.PatchLevel, sizeof (BootInfo.PatchLevel));
  AsciiStrCpyS (BootInfo.PatchLevel, sizeof (BootInfo.PatchLevel),
                OPLUS_BOOTLOADER_PATCHLEVEL);

  /* 3. Recompute SHA-256 over [0..991] -> [992..1023]. */
  Status = OplusSha256 (&BootInfo, OPLUS_RPMB_HASH_OFFSET, BootInfo.Sha256);
  if (EFI_ERROR (Status)) {
    goto cleanup;
  }

  /* 4. Write updated RPMB boot_info (CmdId = 10, len = 1028). */
  ZeroMem (CmdBuf, OPLUS_SEC_MAX_MSG_LEN);
  ZeroMem (OutBuf, OPLUS_SEC_MAX_MSG_LEN);
  *(UINT32 *)CmdBuf = OPLUS_SEC_CMD_WRITE_BOOTINFO;
  CopyMem (CmdBuf + 4U, &BootInfo, sizeof (BootInfo));
  OutLen = OPLUS_SEC_MAX_MSG_LEN;

  Status = OplusSecInvokeCommand (CmdBuf, 4U + sizeof (BootInfo), OutBuf, &OutLen);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_WARN, "OplusRPMB: write boot_info failed (%r)\n", Status));
    goto cleanup;
  }

  DEBUG ((EFI_D_INFO,
          "OplusRPMB: updated boot_info sec=%u mode=%u lock=%u abnormal=%u\n",
          BootInfo.SecureBootState, BootInfo.BootMode,
          BootInfo.LockState, BootInfo.AbnormalState));

cleanup:
  if (CmdBuf != NULL) {
    FreePool (CmdBuf);
  }
  if (OutBuf != NULL) {
    FreePool (OutBuf);
  }
  return Status;
}
