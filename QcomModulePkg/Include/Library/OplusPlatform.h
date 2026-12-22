/*
 * Oplus / OnePlus SM8850 (Canoe) OEM boot-handoff compatibility definitions.
 *
 * All protocols and fields match stock ABL (原厂abl.img / LinuxLoader.efi).
 * Security status reporting is strictly truthful (real lock/secure/AVB state).
 *
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#ifndef __OPLUS_PLATFORM_H__
#define __OPLUS_PLATFORM_H__

#include <Uefi.h>

/* Oplus private UEFI protocol GUIDs (verified from stock ABL). */
#define EFI_OPLUS_PROJECT_PROTOCOL_GUID                                        \
  {                                                                            \
    0x903c579d, 0xebde, 0x19e0,                                                \
    {                                                                          \
      0x39, 0xa7, 0x43, 0xb9, 0x5f, 0xa7, 0x3f, 0x91                           \
    }                                                                          \
  }

#define OPLUS_GDPR_REGION_PROTOCOL_GUID                                        \
  {                                                                            \
    0xdefa1687, 0xe9da, 0x401c,                                                \
    {                                                                          \
      0x56, 0x8f, 0x1a, 0x7f, 0x4e, 0xa2, 0x23, 0x36                           \
    }                                                                          \
  }

#define OPPO_PHOENIX_PROTOCOL_GUID                                             \
  {                                                                            \
    0x7d2a39f3, 0x0f8c, 0x47a0,                                                \
    {                                                                          \
      0x9b, 0x51, 0xf2, 0x69, 0xb4, 0xba, 0xf9, 0x93                           \
    }                                                                          \
  }

/* OplusSec QSEECom TA UUID (loaded via QseecomStartAppByGuid). */
#define OPLUS_SEC_TA_GUID                                                      \
  {                                                                            \
    0xe11dda6a, 0x651b, 0x4ab4,                                                \
    {                                                                          \
      0xb8, 0xc5, 0x30, 0xb3, 0x52, 0xb4, 0x72, 0xe2                           \
    }                                                                          \
  }

/* OplusSec RPMB boot_info wire constants. */
#define OPLUS_SEC_MAX_MSG_LEN        4096U
#define OPLUS_SEC_CMD_READ_BOOTINFO  9U
#define OPLUS_SEC_CMD_WRITE_BOOTINFO 10U
#define OPLUS_RPMB_BOOT_INFO_SIZE    1024U
#define OPLUS_RPMB_HASH_OFFSET       0x3E0U /* 992 bytes hashed -> [992..1023] */
#define OPLUS_RPMB_SHA256_SIZE       32U
#define OPLUS_BOOTLOADER_PATCHLEVEL  "2026-05-15"

/* oplusreserve1 tail-relative sector offsets (LBA = Offset + LastLba - 0x7FF). */
#define OPLUS_RESERVE1_MAX_OFFSET    0x800U
#define OPLUS_RES1_DEBUG_UART_SEC    0x429U
#define OPLUS_RES1_NVID_SEC_PRIMARY  0x459U
#define OPLUS_RES1_NVID_SEC_BACKUP   0x48DU
#define OPLUS_RES1_KPOC_SEC_UFS      0x48AU
#define OPLUS_RES1_KPOC_SEC_EMMC     0x233EU
#define OPLUS_RES1_ESCAPE_MODE_SEC   0x522U
#define OPLUS_RES1_MD_BUFSIZE_SEC    0x524U

/* Verified vtable layout for EFI_OPLUS_PROJECT_PROTOCOL. */
typedef EFI_STATUS (EFIAPI *OPLUS_GET_U32_FN) (OUT UINT32 *Value);
typedef EFI_STATUS (EFIAPI *OPLUS_GET_U8_FN) (OUT UINT8 *Value);
typedef VOID (EFIAPI *OPLUS_SET_U8_FN) (IN UINT8 Value);
typedef UINT32 (EFIAPI *OPLUS_GET_STATE_FN) (VOID);
typedef UINT8 (EFIAPI *OPLUS_GET_FEATURE_FN) (IN UINT32 Index);

typedef struct {
  UINT64 Reserved00;                      /* +0x00 */
  OPLUS_GET_U32_FN GetProject;            /* +0x08 */
  UINT64 Reserved10;                      /* +0x10 */
  OPLUS_GET_U32_FN GetPcbVersion;         /* +0x18 */
  UINT64 Reserved20;                      /* +0x20 */
  OPLUS_GET_U8_FN GetRegion;              /* +0x28 */
  OPLUS_SET_U8_FN SetBootMode;            /* +0x30 */
  OPLUS_GET_U8_FN GetBootMode;            /* +0x38 */
  UINT64 Reserved40[2];                   /* +0x40..0x48 */
  OPLUS_GET_STATE_FN GetKasanState;       /* +0x50 */
  UINT64 Reserved58[3];                   /* +0x58..0x68 */
  OPLUS_GET_U8_FN GetGaugeId;             /* +0x70 */
  UINT64 Reserved78;                      /* +0x78 */
  OPLUS_GET_STATE_FN IsMidPlatSkuSupp;    /* +0x80 */
  OPLUS_GET_FEATURE_FN GetMidPlatFeature; /* +0x88 */
} EFI_OPLUS_PROJECT_PROTOCOL;

typedef struct {
  UINT8 Reserved[0x1A8];
  EFI_STATUS (EFIAPI *GetRegionId) (OUT UINT32 *RegionId); /* +0x1A8 */
} OPLUS_GDPR_REGION_PROTOCOL;

#pragma pack(push, 1)
typedef struct {
  UINT32 Reserved00;          /* +0x00 */
  UINT32 SecureBootState;     /* +0x04: 0 or 1 (real IsSecureDevice) */
  UINT32 BootMode;            /* +0x08: OplusGetBootMode() */
  UINT32 LockState;           /* +0x0C: 1=locked, 0=unlocked (TRUTHFUL) */
  UINT32 AbnormalState;       /* +0x10: !sec ? 2 : (unlocked && abnormal ? 0 : 1) */
  UINT32 RecoveryFlag;        /* +0x14: (mode==34 || mode==1) ? 2 : 0 */
  UINT32 Reserved18;          /* +0x18: 0 */
  UINT32 ClearFlag;           /* +0x1C: 0 when sec && unlocked && abnormal && mode!=34 */
  UINT8  Reserved20[0x1C];    /* +0x20..0x3B */
  CHAR8  PatchLevel[20];      /* +0x3C: NUL-terminated YYYY-MM-DD */
  UINT8  Reserved50[0x390];   /* +0x50..0x3DF */
  UINT8  Sha256[OPLUS_RPMB_SHA256_SIZE]; /* +0x3E0: SHA-256 of bytes [0..991] */
} OPLUS_RPMB_BOOT_INFO;
#pragma pack(pop)

/* Oplus project / hardware identity getters (all fault-tolerant, return 0 if absent). */
BOOLEAN OplusIsProjectProtocolAvailable (VOID);
UINT32  OplusGetProject (VOID);
UINT32  OplusGetPcbVersion (VOID);
UINT8   OplusGetRegion (VOID);
VOID    OplusSetBootMode (IN UINT8 Mode);
UINT8   OplusGetBootMode (VOID);
UINT32  OplusGetKasanState (VOID);
UINT8   OplusGetGaugeId (VOID);
UINT32  OplusGetGdprRegionId (VOID);
UINT8   OplusGetMidPlatFeatureInfo (IN UINT32 Index);
BOOLEAN OplusIsSkuSupported (VOID);
UINT32  OplusGetHardwareSku (VOID);

/* Boot mode / FTM / fstab / reserve1 helpers (read-only). */
CONST CHAR8 *OplusGetBootModeString (VOID);
CONST CHAR8 *OplusGetFtmModeString (VOID);
CONST CHAR8 *OplusGetFstabMode (VOID);
BOOLEAN      OplusIsDebugConsoleEnabled (VOID);
EFI_STATUS   OplusGetChipSerialHex (OUT CHAR8 *OutBuf, IN UINTN OutLen, IN BOOLEAN Padded64);
EFI_STATUS   OplusReadReserve1Block (IN UINT32 SectorOffset, OUT VOID *Buffer, IN UINTN BufferSize);
UINT8        OplusGetNvidRegion (VOID);
UINT32       OplusGetMdBufferSize (VOID);
BOOLEAN      OplusIsEscapeMode (VOID);

/* Security / TEE helpers (strictly truthful, non-fatal). */
EFI_STATUS OplusGetRpmbEnabled (OUT BOOLEAN *RpmbEnabled);
EFI_STATUS OplusGetSecureType (OUT CONST CHAR8 **SecureTypeStr);
VOID       OplusSetAvbPubKeySha256Hex (IN CONST UINT8 *Digest, IN UINTN DigestLen);
BOOLEAN    OplusGetAvbPubKeySha256Hex (OUT CHAR8 *OutBuf, IN UINTN OutLen);

/*
 * Update OplusSec RPMB boot_info with truthful security/lock/boot_mode state.
 * Non-fatal: returns EFI_NOT_FOUND / error if QSEECom, Hash2, or TA is absent.
 */
EFI_STATUS
OplusSetBootInfoToRpmb (IN BOOLEAN IsSecure,
                        IN BOOLEAN IsDeviceUnlocked,
                        IN UINT32  BootMode);

#endif /* __OPLUS_PLATFORM_H__ */
