/** @file

  Copyright (c) 2013-2014, ARM Ltd. All rights reserved.<BR>

  This program and the accompanying materials
  are licensed and made available under the terms and conditions of the BSD
License
  which accompanies this distribution.  The full text of the license may be
found at
  http://opensource.org/licenses/bsd-license.php

  THE PROGRAM IS DISTRIBUTED UNDER THE BSD LICENSE ON AN "AS IS" BASIS,
  WITHOUT WARRANTIES OR REPRESENTATIONS OF ANY KIND, EITHER EXPRESS OR IMPLIED.

**/

/* Copyright (c) 2015-2020, The Linux Foundation. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 * * Redistributions of source code must retain the above copyright
 *  notice, this list of conditions and the following disclaimer.
 *  * Redistributions in binary form must reproduce the above
 * copyright notice, this list of conditions and the following
 * disclaimer in the documentation and/or other materials provided
 *  with the distribution.
 *   * Neither the name of The Linux Foundation nor the names of its
 * contributors may be used to endorse or promote products derived
 * from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED "AS IS" AND ANY EXPRESS OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR
 * BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE
 * OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN
 * IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

/*
 * Changes from Qualcomm Innovation Center are provided under the following license:
 *
 * Copyright (c) 2022-2023 Qualcomm Innovation Center, Inc. All rights reserved.
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted (subject to the limitations in the
 *  disclaimer below) provided that the following conditions are met:
 *
 *      * Redistributions of source code must retain the above copyright
 *        notice, this list of conditions and the following disclaimer.
 *
 *      * Redistributions in binary form must reproduce the above
 *        copyright notice, this list of conditions and the following
 *        disclaimer in the documentation and/or other materials provided
 *        with the distribution.
 *
 *      * Neither the name of Qualcomm Innovation Center, Inc. nor the names of its
 *        contributors may be used to endorse or promote products derived
 *        from this software without specific prior written permission.
 *
 *  NO EXPRESS OR IMPLIED LICENSES TO ANY PARTY'S PATENT RIGHTS ARE
 *  GRANTED BY THIS LICENSE. THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT
 *  HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED
 *   WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 *  MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 *  IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
 *  ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 *  DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE
 *  GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 *  INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER
 *  IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
 *  OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN
 *  IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/Debug.h>
#include <Library/FastbootMenu.h>
#include <Library/LinuxLoaderLib.h>
#include <Library/MenuKeysDetection.h>
#include <Library/PcdLib.h>
#include <Library/StackCanary.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/EFIUsbDevice.h>

#include "BootStats.h"
#include "FastbootCmds.h"
#include "FastbootMain.h"
#include "UsbDescriptors.h"

#define USB_BUFF_SIZE USB_BUFFER_SIZE

/* Global fastboot data */
static FastbootDeviceData Fbd;
static USB_DEVICE_DESCRIPTOR_SET DescSet;
static FASTBOOT_DIAG_INFO mDiagInfo;

STATIC
CONST
struct {
  EFI_USB_BOS_DESCRIPTOR BosDescriptor;
  EFI_USB_USB_20_EXTENSION_DESCRIPTOR Usb2ExtDescriptor;
  EFI_USB_SUPERSPEED_USB_DESCRIPTOR SsUsbDescriptor;
  EFI_USB_SUPERSPEEDPLUS_USB_DESCRIPTOR SspUsbDescriptor;
} BinaryObjectStore = {
    // BOS Descriptor
    {
        sizeof (EFI_USB_BOS_DESCRIPTOR), // Descriptor Size
        USB_DESC_TYPE_BOS,               // Descriptor Type
        sizeof (BinaryObjectStore),      // Total Length
        3                                // Number of device capabilities
    },
    // USB2 Extension Desc
    {
        sizeof (EFI_USB_USB_20_EXTENSION_DESCRIPTOR), // Descriptor Size
        USB_DESC_TYPE_DEVICE_CAPABILITY,   // Device Capability Type descriptor
        USB_DEV_CAP_TYPE_USB_20_EXTENSION, // USB 2.0 Extension Capability Type
        0x6                                // Supported device level features
    },
    // Super Speed Device Capability Desc
    {
        sizeof (EFI_USB_SUPERSPEED_USB_DESCRIPTOR), // Descriptor Size
        USB_DESC_TYPE_DEVICE_CAPABILITY, // Device Capability Type descriptor
        USB_DEV_CAP_TYPE_SUPERSPEED_USB, // SuperSpeed Device Capability Type
        0x00,                            // Supported device level features
        0x0E, // Speeds Supported by the device: SS, HS and FS
        0x01, // Functionality support
        0x07, // U1 Device Exit Latency
        0x65  // U2 Device Exit Latency
    },
    // Super Speed Plus Device Capability Desc
    {
        sizeof (EFI_USB_SUPERSPEEDPLUS_USB_DESCRIPTOR), // Descriptor Size
        USB_DESC_TYPE_DEVICE_CAPABILITY, // Device Capability Type descriptor
        USB_DEV_CAP_TYPE_SUPERSPEEDPLUS_USB, //SuperSpeedPlus Device Capability
        0x00, // Reserved
        0x00000001, // Attributes
        0x1100, // Functionality Support
        0x00, // Reserved
        {0x000A4030, 0x000A40B0}, // Sublink Speed Attribute
    }
};

FastbootDeviceData *GetFastbootDeviceData (VOID)
{
  return &Fbd;
}

CONST FASTBOOT_DIAG_INFO *FastbootGetDiagInfo (VOID)
{
  return &mDiagInfo;
}

STATIC VOID
SyncDiagToUi (VOID)
{
  CUSTOM_FB_UI_STATUS UiStatus;

  ZeroMem (&UiStatus, sizeof (UiStatus));
  UiStatus.FastbootReady = mDiagInfo.Ready;
  UiStatus.UsbDevStatus = mDiagInfo.UsbDevStatus;
  UiStatus.UsbFnStatus = mDiagInfo.UsbFnStatus;
  UiStatus.UsbStartStatus = mDiagInfo.UsbStartStatus;
  AsciiStrnCpyS (UiStatus.Serial, sizeof (UiStatus.Serial),
                 mDiagInfo.Serial, sizeof (UiStatus.Serial) - 1);
  AsciiStrnCpyS (UiStatus.StateText, sizeof (UiStatus.StateText),
                 mDiagInfo.StateText, sizeof (UiStatus.StateText) - 1);
  CustomFbUiSetStatus (&UiStatus);
}

/* Dummy function needed for event notification callback */
STATIC VOID
DummyNotify (IN EFI_EVENT Event, IN VOID *Context)
{
}

STATIC EFI_STATUS FastbootUsbDeviceStart (VOID)
{
  EFI_STATUS Status;
  EFI_USB_BUS_SPEED UsbMaxSupportSpeed;
  UINTN UsbSpeedDataSize;
  USB_DEVICE_DESCRIPTOR *DevDesc;
  USB_DEVICE_DESCRIPTOR *SSDevDesc;
  VOID *Descriptors = NULL;
  VOID *SSDescriptors = NULL;
  VOID *UsbFnCheck = NULL;
  EFI_EVENT UsbConfigEvt = NULL;
  EFI_GUID UsbDeviceProtolGuid = {
      0xd9d9ce48,
      0x44b8,
      0x4f49,
      {0x8e, 0x3e, 0x2a, 0x3b, 0x92, 0x7d, 0xc6, 0xc1}};
  EFI_GUID InitUsbControllerGuid = {
      0x1c0cffce,
      0xfc8d,
      0x4e44,
      {0x8c, 0x78, 0x9c, 0x9e, 0x5b, 0x53, 0xd, 0x36}};

  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, DummyNotify,
                               NULL, &InitUsbControllerGuid, &UsbConfigEvt);
  if (EFI_ERROR (Status)) {
    DEBUG (
        (EFI_D_WARN, "Usb controller init event not signaled: %r (continuing)\n",
         Status));
  } else {
    gBS->SignalEvent (UsbConfigEvt);
    gBS->CloseEvent (UsbConfigEvt);
  }

  /* Probe EFI_USBFN_IO_PROTOCOL (diagnostic & serial identity source). */
  mDiagInfo.UsbFnStatus = gBS->LocateProtocol (
      &gEfiUsbfnIoProtocolGuid, NULL, &UsbFnCheck);
  if (EFI_ERROR (mDiagInfo.UsbFnStatus)) {
    DEBUG ((EFI_D_WARN, "EFI_USBFN_IO_PROTOCOL not found: %r\n",
            mDiagInfo.UsbFnStatus));
  } else {
    DEBUG ((EFI_D_INFO, "EFI_USBFN_IO_PROTOCOL detected OK\n"));
  }

  /* Locate the USBFastboot (EFI_USB_DEVICE_PROTOCOL) Protocol from DXE */
  Status = gBS->LocateProtocol (&UsbDeviceProtolGuid, NULL,
                                (VOID **)&Fbd.UsbDeviceProtocol);
  mDiagInfo.UsbDevStatus = Status;
  if (EFI_ERROR (Status) || Fbd.UsbDeviceProtocol == NULL) {
    DEBUG ((EFI_D_ERROR, "Could not find USB device protocol: %r\n", Status));
    mDiagInfo.UsbStartStatus = EFI_ERROR (Status) ? Status : EFI_NOT_FOUND;
    AsciiSPrint (mDiagInfo.StateText, sizeof (mDiagInfo.StateText),
                 "USB DEV MISSING (%r)", mDiagInfo.UsbStartStatus);
    return mDiagInfo.UsbStartStatus;
  }

  /* Register fastboot commands, allocate usb buffer*/
  Status = FastbootCmdsInit ();
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "Could not init fastboot cmds: %r\n", Status));
    mDiagInfo.UsbStartStatus = Status;
    AsciiSPrint (mDiagInfo.StateText, sizeof (mDiagInfo.StateText),
                 "CMD INIT FAIL (%r)", Status);
    return Status;
  }

  /* Build the descriptor for fastboot */
  Status = BuildDefaultDescriptors (&DevDesc, &Descriptors, &SSDevDesc, &SSDescriptors);
  if (EFI_ERROR (Status) || DevDesc == NULL || SSDevDesc == NULL) {
    DEBUG ((EFI_D_ERROR, "Failed to build USB descriptors: %r\n", Status));
    mDiagInfo.UsbStartStatus = EFI_ERROR (Status) ? Status : EFI_DEVICE_ERROR;
    AsciiSPrint (mDiagInfo.StateText, sizeof (mDiagInfo.StateText),
                 "DESC FAIL (%r)", mDiagInfo.UsbStartStatus);
    return mDiagInfo.UsbStartStatus;
  }
  UsbSpeedDataSize = sizeof (UsbMaxSupportSpeed);
  Status = gRT->GetVariable ((CHAR16 *)L"UsbfnMaxSpeed",
                             &gQcomTokenSpaceGuid,
                             NULL,
                             &UsbSpeedDataSize,
                             &UsbMaxSupportSpeed);

  if ((!EFI_ERROR (Status)) &&
      (UsbMaxSupportSpeed == UsbBusSpeedSuperPlus)) {
     SSDevDesc->BcdUSB = 0x0310;
  }

  DescSet.DeviceDescriptor = DevDesc;
  DescSet.Descriptors = Descriptors;
  DescSet.SSDeviceDescriptor = SSDevDesc;
  DescSet.SSDescriptors = SSDescriptors;
  DescSet.DeviceQualifierDescriptor = &DeviceQualifier;
  DescSet.BinaryDeviceOjectStore = (VOID *)&BinaryObjectStore;
  DescSet.StringDescriptorCount = 5;
  DescSet.StringDescritors = StrDescriptors;

  /* Start the usb device */
  Status = Fbd.UsbDeviceProtocol->StartEx (&DescSet);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "Error starting the usb device: %r\n", Status));
    mDiagInfo.UsbStartStatus = Status;
    AsciiSPrint (mDiagInfo.StateText, sizeof (mDiagInfo.StateText),
                 "USB START FAIL (%r)", Status);
    return EFI_NOT_STARTED;
  }

  /* Allocate buffers required to receive the data from Host*/
  Status = Fbd.UsbDeviceProtocol->AllocateTransferBuffer (USB_BUFF_SIZE,
                                                          &Fbd.gRxBuffer);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "Error Allocate RX buffer: %r\n", Status));
    mDiagInfo.UsbStartStatus = Status;
    AsciiSPrint (mDiagInfo.StateText, sizeof (mDiagInfo.StateText),
                 "RX BUF FAIL (%r)", Status);
    return EFI_OUT_OF_RESOURCES;
  }

  /* Allocate buffers required to send data from device to Host*/
  Status = Fbd.UsbDeviceProtocol->AllocateTransferBuffer (USB_BUFF_SIZE,
                                                          &Fbd.gTxBuffer);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "Error Allocate TX buffer: %r\n", Status));
    mDiagInfo.UsbStartStatus = Status;
    AsciiSPrint (mDiagInfo.StateText, sizeof (mDiagInfo.StateText),
                 "TX BUF FAIL (%r)", Status);
    return EFI_OUT_OF_RESOURCES;
  }

  mDiagInfo.UsbStartStatus = EFI_SUCCESS;
  mDiagInfo.Ready = TRUE;
  AsciiStrnCpyS (mDiagInfo.StateText, sizeof (mDiagInfo.StateText),
                 "FASTBOOT READY", sizeof (mDiagInfo.StateText) - 1);
  DEBUG ((EFI_D_INFO, "Fastboot: Processing commands\n"));

  return EFI_SUCCESS;
}

/* API to stop USB device when booting to kernel, used for "fastboot boot" */
EFI_STATUS
FastbootUsbDeviceStop (VOID)
{
  EFI_STATUS Status = EFI_SUCCESS;

  if (Fbd.UsbDeviceProtocol != NULL) {
    if (Fbd.gTxBuffer != NULL) {
      Status = Fbd.UsbDeviceProtocol->FreeTransferBuffer (Fbd.gTxBuffer);
      if (EFI_ERROR (Status)) {
        DEBUG ((EFI_D_ERROR, "Fastboot USB: Unable to free Tx Buffer: %r\n", Status));
      }
      Fbd.gTxBuffer = NULL;
    }
    if (Fbd.gRxBuffer != NULL) {
      Status = Fbd.UsbDeviceProtocol->FreeTransferBuffer (Fbd.gRxBuffer);
      if (EFI_ERROR (Status)) {
        DEBUG ((EFI_D_ERROR, "Fastboot USB: Unable to free Rx Buffer: %r\n", Status));
      }
      Fbd.gRxBuffer = NULL;
    }
  }

  if (DescSet.Descriptors != NULL) {
    FreePool (DescSet.Descriptors);
    DescSet.Descriptors = NULL;
  }
  if (DescSet.SSDescriptors != NULL) {
    FreePool (DescSet.SSDescriptors);
    DescSet.SSDescriptors = NULL;
  }
  return Status;
}

/* Process bulk transfer out come for Rx */
STATIC EFI_STATUS
ProcessBulkXfrCompleteRx (IN USB_DEVICE_TRANSFER_OUTCOME *Uto)
{
  EFI_STATUS Status = EFI_SUCCESS;

  // switch on the transfer status
  switch (Uto->Status) {
  case UsbDeviceTransferStatusCompleteOK:
    if (FastbootCurrentState () == ExpectDataState)
      DataReady (Uto->BytesCompleted, FastbootDloadBuffer ());
    else
      DataReady (Uto->BytesCompleted, Fbd.gRxBuffer);
    break;

  case UsbDeviceTransferStatusCancelled:
    // if usb connected, retry, otherwise wait to get connected, then retry
    DEBUG ((EFI_D_ERROR, "Bulk in XFR aborted\n"));
    Status = EFI_ABORTED;
    break;

  default: // Other statuses should not occur
    Status = EFI_DEVICE_ERROR;
    break;
  }
  return Status;
}

/* Process bulk transfer out come for Tx */
STATIC EFI_STATUS
ProcessBulkXfrCompleteTx (IN USB_DEVICE_TRANSFER_OUTCOME *Uto)
{
  EFI_STATUS Status = EFI_SUCCESS;

  // Switch on the transfer status
  switch (Uto->Status) {
  case UsbDeviceTransferStatusCompleteOK:
    DEBUG ((EFI_D_VERBOSE, "UsbDeviceTransferStatusCompleteOK\n"));
    /* Just Queue the next recieve, must be a Command */
    if (FastbootCurrentState () == ExpectDataState)
      Status = Fbd.UsbDeviceProtocol->Send (ENDPOINT_IN, GetXfrSize (),
                                            FastbootDloadBuffer ());
    else
      Status = Fbd.UsbDeviceProtocol->Send (ENDPOINT_IN, GetXfrSize (),
                                            Fbd.gRxBuffer);
    break;

  case UsbDeviceTransferStatusCancelled:
    DEBUG ((EFI_D_ERROR, "Bulk in xfr aborted"));
    Status = EFI_ABORTED;
    break;

  default: // Other statuses should not occur
    DEBUG ((EFI_D_ERROR, "unhandled trasnfer status"));
    Status = EFI_DEVICE_ERROR;
    break;
  }
  return Status;
}

/* Handle USB events, this will keep looking for events from USB protocol */
EFI_STATUS HandleUsbEvents (VOID)
{
  EFI_STATUS Status = EFI_SUCCESS;
  USB_DEVICE_EVENT Msg;
  USB_DEVICE_EVENT_DATA Payload;
  UINTN PayloadSize;

  /* Look for Event from Usb device protocol */
  if (Fbd.UsbDeviceProtocol == NULL) {
    return EFI_NOT_READY;
  }
  Msg = UsbDeviceEventNoEvent;
  PayloadSize = sizeof (Payload);
  Status = Fbd.UsbDeviceProtocol->HandleEvent (&Msg, &PayloadSize, &Payload);
  if (EFI_ERROR (Status)) {
    if (Status == EFI_NOT_READY) {
      return EFI_SUCCESS;
    }
    DEBUG ((EFI_D_ERROR, "UsbDeviceProtocol->HandleEvent failed: %r\n", Status));
    return Status;
  }
  if (UsbDeviceEventDeviceStateChange == Msg) {
    if (UsbDeviceStateConnected == Payload.DeviceState) {
      DEBUG ((EFI_D_VERBOSE, "Fastboot Device connected\n"));
      /* Queue receive buffer */
      Status = Fbd.UsbDeviceProtocol->Send (0x1, 511, Fbd.gRxBuffer);
    }
    if (UsbDeviceStateDisconnected == Payload.DeviceState) {
      DEBUG ((EFI_D_VERBOSE, "Fastboot Device disconnected\n"));
    }
  } else if (UsbDeviceEventTransferNotification == Msg) {
    /* Check if the transfer notification is on the Bulk EP and process it*/
    if (1 == USB_INDEX_TO_EP (Payload.TransferOutcome.EndpointIndex)) {
      /* If the direction is from host to device then process RX */
      if (USB_ENDPOINT_DIRECTION_OUT ==
          USB_INDEX_TO_EPDIR (Payload.TransferOutcome.EndpointIndex)) {

        Status = ProcessBulkXfrCompleteRx (&Payload.TransferOutcome);
        if (EFI_ERROR (Status)) {
          /* Should not happen, even if it happens we keep waiting for USB to be
           * connected */
          DEBUG ((EFI_D_ERROR,
                  "Error, should not happen! Check your USB connection"));
        }
      } else {
        /* Else the direction is from device to host,  process TX */
        Status = ProcessBulkXfrCompleteTx (&Payload.TransferOutcome);
        if (EFI_ERROR (Status)) {
          /* Should not happen, even if it happens we keep waiting for USB to be
           * connected */
          DEBUG ((EFI_D_ERROR,
                  "Error, should not happen! Check your USB connection"));
        }
      }
    }
  }
  return Status;
}

/* Initialize and start fastboot */
STATIC VOID
FlushPendingTxBeforeStop (VOID)
{
  USB_DEVICE_EVENT Msg;
  USB_DEVICE_EVENT_DATA Payload;
  UINTN PayloadSize;
  EFI_STATUS Status;
  UINTN PollIdx;

  if (Fbd.UsbDeviceProtocol == NULL ||
      Fbd.UsbDeviceProtocol->HandleEvent == NULL) {
    return;
  }

  /* Bounded wait (max ~250ms) so the host receives OKAY before USB Stop(). */
  for (PollIdx = 0; PollIdx < 50U; PollIdx++) {
    Msg = UsbDeviceEventNoEvent;
    PayloadSize = sizeof (Payload);
    ZeroMem (&Payload, sizeof (Payload));
    Status = Fbd.UsbDeviceProtocol->HandleEvent (&Msg, &PayloadSize, &Payload);
    if (EFI_ERROR (Status)) {
      if (Status != EFI_NOT_READY) {
        break;
      }
    } else if (Msg == UsbDeviceEventTransferNotification) {
      if (USB_INDEX_TO_EP (Payload.TransferOutcome.EndpointIndex) == 1 &&
          USB_INDEX_TO_EPDIR (Payload.TransferOutcome.EndpointIndex) ==
              USB_ENDPOINT_DIRECTION_IN) {
        break;
      }
    } else if (Msg == UsbDeviceEventDeviceStateChange &&
               Payload.DeviceState == UsbDeviceStateDisconnected) {
      break;
    }
    gBS->Stall (5000);
  }
}

EFI_STATUS FastbootInitialize (VOID)
{
  EFI_STATUS Status = EFI_SUCCESS;
  EFI_STATUS UsbStatus = EFI_SUCCESS;
  EFI_HANDLE PendingEfi = NULL;

  DEBUG ((EFI_D_INFO, "Fastboot Build Info: %a %a\n", __DATE__, __TIME__));
  BootStatsSetTimeStamp (BS_BL_START);

  ZeroMem (&mDiagInfo, sizeof (mDiagInfo));
  mDiagInfo.Ready = FALSE;
  mDiagInfo.UsbDevStatus = EFI_NOT_READY;
  mDiagInfo.UsbFnStatus = EFI_NOT_READY;
  mDiagInfo.UsbStartStatus = EFI_NOT_READY;
  AsciiStrnCpyS (mDiagInfo.StateText, sizeof (mDiagInfo.StateText),
                 "INITIALIZING USB...", sizeof (mDiagInfo.StateText) - 1);
  (VOID)FastbootGetSerialWithFallback (mDiagInfo.Serial,
                                       sizeof (mDiagInfo.Serial));

  /* Draw the custom GOP UI immediately so diagnostics are always visible. */
  SyncDiagToUi ();
  DisplayFastbootMenu ();

  /* Start the USB device enumeration */
  UsbStatus = FastbootUsbDeviceStart ();
  SyncDiagToUi ();
  CustomFbUiRefreshStatus ();

  if (EFI_ERROR (UsbStatus)) {
    DEBUG ((EFI_D_ERROR,
            "Fastboot USB start failed (%r); keeping UI + key menu alive\n",
            UsbStatus));
    WaitForExitKeysDetection ();
    ExitMenuKeysDetection ();
    FastbootUsbDeviceStop ();
    return UsbStatus;
  }

  StoreRootDeviceType ();
  /* Wait for USB events in loop while timer event handles hardware keys */
  while (1) {
    MenuKeysProcessPendingAction ();
    Status = HandleUsbEvents ();
    if (EFI_ERROR (Status) && (Status != EFI_ABORTED)) {
      DEBUG ((EFI_D_ERROR, "Error, failed to handle USB event: %r\n", Status));
      mDiagInfo.Ready = FALSE;
      AsciiSPrint (mDiagInfo.StateText, sizeof (mDiagInfo.StateText),
                   "USB ERR (%r)", Status);
      SyncDiagToUi ();
      CustomFbUiRefreshStatus ();
      break;
    }

    if (FastbootFatal ()) {
      DEBUG ((EFI_D_INFO, "Continue detected, Exiting App...\n"));
      break;
    }
  }

  PendingEfi = FastbootTakePendingEfiImage ();
  if (PendingEfi != NULL) {
    FlushPendingTxBeforeStop ();
  }

  /* Close the fastboot app and stop USB device */
  Status = FastbootCmdsUnInit ();
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "Could not uninit fastboot: %r\n", Status));
  }

  ExitMenuKeysDetection ();

  FastbootUsbDeviceStop ();

  if (PendingEfi != NULL) {
    UINTN ExitDataSize = 0;
    CHAR16 *ExitData = NULL;
    CHAR8 ErrBuf[96];

    DEBUG ((EFI_D_INFO, "Fastboot: Starting chainloaded EFI 0x%p\n",
            PendingEfi));
    Status = gBS->StartImage (PendingEfi, &ExitDataSize, &ExitData);
    if (ExitData != NULL) {
      FreePool (ExitData);
    }
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_ERROR, "Fastboot: Chainloaded EFI returned %r\n",
              Status));
      AsciiSPrint (ErrBuf, sizeof (ErrBuf), "EFI failed (%r)", Status);
      CustomFbShowBootStatus (ErrBuf, TRUE);
      gBS->Stall (1500000);
    }
  }

  return Status;
}
