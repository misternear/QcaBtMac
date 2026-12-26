# QcaBtMac

macOS IOKit USB firmware loader kext for Qualcomm Atheros **QCA9377 / QCA6174 (Rome)** Bluetooth controllers (configured out of the box for Lite-On `04ca:3015`, ROM `0x00000302`).

> [!WARNING]
> **AI-Generated ("Vibecoded") Kernel Extension:** This driver was completely vibecoded with an AI assistant rather than written by an experienced macOS kernel developer. Because it runs in kernel space, bugs may cause kernel panics, USB bus hangs, or system instability—use at your own risk and keep a working backup EFI/bootable recovery USB handy.

**Previously tested environment:** macOS **15.7.5** (Build `24G624`, `x86_64`) on an Acer Aspire E5-575 with a Lite-On QCA9377 (`04ca:3015`, ROM `0x00000302`) combo card. On macOS **15.8.3** (build `24H241`), the revised driver attached after a warm reboot with firmware already active (`pre=0xe0`, `post=0xe0`). macOS reported Bluetooth on with firmware `v602 c0`. Fresh firmware upload and sleep/wake recovery have only been tested with simulated USB responses.

---

## Overview & How It Works

Qualcomm Rome USB Bluetooth controllers boot in a minimal ROM bootloader state (`Firmware Version: v0 c0`) and cannot function as standard HCI Bluetooth adapters until their RAM patch (`rampatch`) and board Non-Volatile Memory configuration (`nvm`) are uploaded over USB.

`QcaBtMac.kext` handles firmware initialization during boot and wake:

1. The `QCA9377_LiteOn_04ca_3015_Bootloader` personality matches an `IOUSBHostDevice` by vendor and product ID. It uses `IOMatchCategory = QcaBtUSBDevice` and a base `IOProbeScore` of 5000.
2. The loader queries the ROM and build with vendor request `0x09` and reads the patch and configuration flags with `0x05`. It skips firmware components already present.
3. For [Rome 3.2](https://code.googlesource.com/linux/torvalds/linux/+/21e4675d9305f6ccd20b95d943882d607c8ae288/drivers/bluetooth/btusb.c), the loader sends a 28-byte rampatch header and a 4-byte NVM header via vendor request `0x01`. The remaining bytes travel in chunks of up to 4096 bytes over the bulk OUT endpoint on interface 0. A stalled chunk gets one retry only if no bytes transferred and the stall cleared.
4. The loader verifies the patch before sending NVM. It sets `FirmwareLoaded` only after confirming both status flags. It closes the device before registering any unpublished interfaces. Rome transitions to HCI mode automatically. The loader leaves HCI commands to macOS.
5. After a system wake, a background task reopens the USB device if available, checks the flags again and reloads missing firmware. It leaves an intact controller running.

---

## Hardware Specificity (Same Chipset, Different OEM Board/Controller)

Having the same QCA9377 or QCA6174 silicon **does not guarantee out-of-the-box compatibility** across different laptop OEMs. Controller and board compatibility depends on three layers:

1. **OEM USB Vendor & Product ID (`QcaBtMac.kext/Contents/Info.plist`):**
   - USB Bluetooth controllers expose **different USB `idVendor:idProduct` pairs depending on the module OEM** (Lite-On, Foxconn/Hon Hai, AzureWave, Dell, Lenovo, etc.).
   - `Info.plist` currently matches **only** Lite-On `04ca:3015` (decimal `idVendor = 1226`, `idProduct = 12309`).
   - **What to change:** Check your controller's USB ID in macOS (`ioreg -p IOUSB -l`) or Linux (`lsusb`), convert the hex VID/PID to **decimal**, and update `QCA9377_LiteOn_04ca_3015_Bootloader` inside `QcaBtMac.kext/Contents/Info.plist`.
2. **Chip ROM Revision (`firmware/rampatch_usb_<rom>.bin`):**
   - At runtime, `QcaBtMac` selects firmware strictly by matching `ver.romVersion` against compiled profiles (`QcaBtPayload::selectProfile`).
   - Only **`0x00000302`** (`rampatch_usb_00000302.bin` + `nvm_usb_00000302.bin`) is bundled in `firmware/`. If an upload is needed for an unknown ROM, initialization stops with `no_profile_rom=0x...`. Before adding another profile, verify its header sizes and transfer protocol against the constants in `src/QcaBtUSBDevice.hpp`.
3. **Board-Specific NVM Parameters (`firmware/nvm_usb_<rom>.bin`):**
   - The `.nvm` binary stores board-level RF calibration, reference clock (XTAL), Wi-Fi/Bluetooth coexistence signaling, and default `BD_ADDR` settings tailored to the physical module layout. OEM boards with different RF front-ends or coexistence wiring may require their vendor-specific `.nvm` payload.

---

## Requirements

- **Tested OS:** macOS 15.7.5 (Build `24G624`, `x86_64`)
- **Build Dependencies:**
  - Xcode Command Line Tools (`clang++`, `xcrun`, `make`)
  - A checkout of [thekunalthakur/Ath10kMac](https://github.com/thekunalthakur/Ath10kMac), which bundles both `MacKernelSDK` (headers and `libkmod*.a` libraries) and `scripts/check-kext-symbols.py` (the symbol verifier run by the `Makefile`)
- **Runtime Dependencies:**
  - [Lilu.kext](https://github.com/acidanthera/Lilu)
  - [BlueToolFixup.kext](https://github.com/acidanthera/BrcmPatchRAM)

---

## Building from Source

1. Clone the [thekunalthakur/Ath10kMac](https://github.com/thekunalthakur/Ath10kMac) repository next to this one. It supplies the `MacKernelSDK` headers/libraries and the `scripts/check-kext-symbols.py` verifier that the `Makefile` expects:
   ```sh
   git clone https://github.com/thekunalthakur/Ath10kMac.git ../Ath10kMac
   ```
   The Makefile looks for `../Ath10kMac` first and falls back to `~/Desktop/git/Ath10kMac`. You can override the location with `ATH10K` as shown below.
2. *(Optional)* If adding another ROM profile, place `rampatch_usb_<8-hex-rom>.bin` and `nvm_usb_<8-hex-rom>.bin` inside `firmware/` and regenerate `src/QcaBtPayload.hpp` (`make kext` also runs this step automatically):
   ```sh
   make prepare-firmware
   ```
3. Compile and verify the kext bundle:
   ```sh
   make kext ATH10K="$PWD/../Ath10kMac"
   ```
   The compiled kext is written to `build/out/QcaBtMac.kext`.

---

## Installation (OpenCore)

1. **Copy Kexts:**
   Place `Lilu.kext`, `BlueToolFixup.kext`, and `QcaBtMac.kext` into `EFI/OC/Kexts/`.
2. **Register in `EFI/OC/config.plist` (`Kernel -> Add`):**
   Ensure `Lilu.kext` loads first, followed by `BlueToolFixup.kext` and `QcaBtMac.kext`. Disable any other Bluetooth firmware loader matching this controller, including `QCABluetoothFirmware.kext`.
3. **USB Port Mapping:**
   Ensure the internal USB port hosting the Bluetooth controller (e.g., `PortNum = 5` on Acer Aspire E5-575) is mapped as **Internal (`255` / `0xFF`)** in your USBMap/UTBMap kext.
4. **Boot Arguments & NVRAM (`NVRAM -> Add -> 7C436110-AB2A-4BBB-A880-FE41995C9F82`):**
   For SMBIOS models that do not natively use USB Bluetooth controllers (such as `MacBookPro13,1`), add:
   - **`boot-args`:** `-btlfxboardid -btlfxallowanyaddr`
   - **`bluetoothExternalDongleFailed` (Data):** `00`
   - **`bluetoothInternalControllerInfo` (Data):** `0000000000000000000000000000` (14 zero bytes)
5. **Cold Boot:**
   Shut down the machine completely (do **not** use a warm restart) and power it back on.

---

## Verification & Diagnostics

- **Check IOReg Initialization Stage:**
  ```sh
  ioreg -r -c IOUSBHostDevice -l -w0 | grep -E "QcaBtMac|FirmwareLoaded"
  ```
  For example, a successful initialization can set `QcaBtMacStage` to
  ```text
  ok_rom=0x302_pre=0x20_post=0xe0_bld=0x111
  ```
  Here `post=0xe0` confirms the `0x80` RAM patch and `0x40` sysconfig bits. The build number may vary. A `verify_rampatch_err` or `verify_firmware_err` stage means the driver could not confirm the required status flags.
- **Check wake recovery** with the same command after sleep. `QcaBtMacWake` starts at `armed` if the notification handler registered. After wake, `intact` means the firmware survived and `recovered` means a reload succeeded. `QcaBtMacWakeRecoveries` counts successful reloads for this USB device instance. `open_failed` means the device could not be opened. For `failed`, check `QcaBtMacStage` for the error.
- **Check macOS Bluetooth Stack:**
  ```sh
  system_profiler SPBluetoothDataType
  ```
  Confirm `State: On`, a valid MAC `Address` (not `NULL`), and `Firmware Version: v602 c0` (or equivalent non-zero RAM firmware build).

---

## Known Bugs, Limitations & Quirks

### 1. USB controller missing after a warm reboot

Check `ioreg -r -c IOUSBHostDevice -l -w0` for `idVendor = 1226` and `idProduct = 12309` on the same device. The device name alone can be misleading. On the E5-575, check `ioreg -r -n HS05 -l -w0` as well. Check for a child with the matching IDs, the port's `kPortStatEnumerationFailureCount` and any `QcaBtMacStage` error before shutting down. If the controller appears, the loader can check its firmware. If it is absent, macOS has no USB device for the loader to attach to. This has been observed on the Acer Aspire E5-575 after a warm restart. A full shutdown and cold boot may restore enumeration.

### 2. `bluetoothd` `SIGBUS` / Disconnect Flicker After Boot (APFS Hash Mismatch)
- **Symptom:** Bluetooth scanning works right after booting, but connecting to devices (such as Classic audio / TWS earbuds) or waiting too long after boot causes Bluetooth to toggle off briefly and immediately turn back on without connecting.
- **Likely cause on the tested Acer:** Crash reports on macOS 15.8.3 (`24H241`) show 22 `SIGBUS` / `KERN_MEMORY_ERROR` faults in the executable mapping of `/usr/sbin/bluetoothd`. All 22 reports record an APFS compressed data hash mismatch and a failed page-in. The faults occurred within three 64 KiB file regions that also contain pages modified by [BlueToolFixup](https://github.com/acidanthera/BrcmPatchRAM/blob/master/BrcmPatchRAM/BlueToolFixup.cpp). All five x86_64 code pages with mismatched hashes matched known runtime changes when checked against the embedded code directory. This is consistent with a [reported interaction between runtime patches and APFS compressed page reads](https://github.com/retropineaple/ForbiddenItlwm/blob/main/docs/TROUBLESHOOTING.md#bluetooth-turns-off-after-some-hours-and-bluetoothd-crash-reports-say-kern_memory_error). The signature result on a running patched system alone does not establish disk corruption.
### 3. Sleep and wake

Recovery requires a responsive USB device and access to interface 0 for uploads. If the port loses power and the controller never reappears, check the internal USB port mapping and platform sleep configuration. A newly enumerated device starts a fresh initialization and recovery count.

### 4. Continuity and AirDrop

The firmware loader provides no support for AirDrop, Handoff, Universal Clipboard or Apple Watch Unlock. A successful firmware upload only confirms the controller's patch and configuration flags.
