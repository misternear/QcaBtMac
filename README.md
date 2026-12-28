# QcaBtMac

macOS IOKit USB firmware loader kext for Qualcomm Atheros **QCA9377 / QCA6174 (Rome)** Bluetooth controllers (configured out of the box for Lite-On `04ca:3015`, ROM `0x00000302`).

> [!WARNING]
> **AI-Generated ("Vibecoded") Kernel Extension:** This driver was completely vibecoded with an AI assistant rather than written by an experienced macOS kernel developer. Because it runs in kernel space, bugs may cause kernel panics, USB bus hangs, or system instability—use at your own risk and keep a working backup EFI/bootable recovery USB handy.

**Hardware test.** On an Acer Aspire E5-575 running macOS 15.8.3 (`24H241`), the Lite-On QCA9377 (`04ca:3015`) survived a warm restart. QcaBtMac detected both firmware components already active and macOS reported Bluetooth on with firmware `v602 c0`.

A later boot verified a fresh firmware upload on the same machine (`pre=0x20`, `post=0xe0`). With BlueToolFixup disabled, the experimental USB compatibility setting and BlueTool configuration below brought Bluetooth online after restarting `bluetoothd`. Bluetooth also started on a subsequent boot. Wake recovery was intermittent. Extended audio testing remains open.

---

## Overview & How It Works

Qualcomm Rome USB Bluetooth controllers boot in a minimal ROM bootloader state (`Firmware Version: v0 c0`) and cannot function as standard HCI Bluetooth adapters until their RAM patch (`rampatch`) and board Non-Volatile Memory configuration (`nvm`) are uploaded over USB.

`QcaBtMac.kext` handles firmware initialization during boot and wake:

1. The `QCA9377_LiteOn_04ca_3015_Bootloader` personality matches an `IOUSBHostDevice` by vendor and product ID. It uses `IOMatchCategory = QcaBtUSBDevice` and a base `IOProbeScore` of 5000.
2. The loader queries the ROM and build with vendor request `0x09` and reads the patch and configuration flags with `0x05`. It skips firmware components already present.
3. For [Rome 3.2](https://code.googlesource.com/linux/torvalds/linux/+/21e4675d9305f6ccd20b95d943882d607c8ae288/drivers/bluetooth/btusb.c), the loader sends a 28-byte rampatch header and a 4-byte NVM header via vendor request `0x01`. The remaining bytes travel in chunks of up to 4096 bytes over the bulk OUT endpoint on interface 0. A stalled chunk gets one retry only if no bytes transferred and the stall cleared.
4. The loader verifies the patch before sending NVM. It sets `FirmwareLoaded` only after confirming both status flags. It closes the device before registering any unpublished interfaces. Rome transitions to HCI mode automatically. The loader leaves HCI commands to macOS.
5. When USB enumerates the controller again on wake, the new driver instance verifies firmware during attachment. An instance that stayed attached through sleep schedules a background check if the USB device is available. It reloads firmware only when the status flags require it.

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

- **Tested on Intel macOS** 15.8.3 (`24H241`) for the warm restart above and 15.7.5 (`24G624`) for the earlier driver.
- **Build Dependencies:**
  - Xcode Command Line Tools (`clang++`, `xcrun`, `make`)
  - A checkout of [thekunalthakur/Ath10kMac](https://github.com/thekunalthakur/Ath10kMac), which bundles both `MacKernelSDK` (headers and `libkmod*.a` libraries) and `scripts/check-kext-symbols.py` (the symbol verifier run by the `Makefile`)
- **Runtime dependencies for the standard installation**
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

## Standard installation with BlueToolFixup (OpenCore)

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
5. **Restart** to load the new kext. If the controller is missing from the USB device tree, try a full shutdown and power it back on.

---

## Experimental E5-575 setup without BlueToolFixup

On the tested Acer, macOS rejected Lite-On's vendor ID. The optional setting below keeps the physical USB descriptor intact and publishes vendor ID `0x0a12` in IORegistry after firmware verification. It requires a matching USB location, Bluetooth class, Lite-On `04ca:3015` and ROM `0x302`. The default build leaves the vendor ID unchanged.

1. Back up the working EFI. Check `ioreg -r -n HS05 -l -w0` for the controller and its `locationID`. The tested port uses `339738624` (`0x14400000`).
2. Build a separate bundle and enable the option for that location. Repeat the plist step after each rebuild.
   ```sh
   make -B kext BUILD_DIR="$PWD/build/native-test"
   plutil -insert IOKitPersonalities.QCA9377_LiteOn_04ca_3015_Bootloader.QcaBtMacCompatibilityLocation -integer 339738624 build/native-test/out/QcaBtMac.kext/Contents/Info.plist
   ```
3. Install that bundle, disable BlueToolFixup in OpenCore and keep the USB port mapped as internal. The tested setup already had `bluetoothHostControllerSwitchBehavior` set to `always`.
4. On this machine, BlueTool attempted another firmware update and failed with result 3. To leave firmware loading to QcaBtMac, create the empty marker below. **This affects all Bluetooth adapters on this macOS installation.** Record whether the marker already existed before making any changes.
   ```sh
   sudo mkdir -p /private/etc/bluetool
   sudo touch /private/etc/bluetool/SkipBluetoothAutomaticFirmwareUpdate
   ```
5. Restart and check for `QcaBtMacCompatibility = host_and_legacy`, `QcaBtMacOriginalVendor = 1226` and Bluetooth on. To roll back, restore the previous EFI and remove the marker only if you created it for this test.

## Verification & Diagnostics

- **Check IOReg Initialization Stage:**
  ```sh
  ioreg -r -c IOUSBHostDevice -l -w0 | grep -E "QcaBtMac|FirmwareLoaded"
  ```
  The warm restart on the E5-575 produced this `QcaBtMacStage` value.
  ```text
  ok_rom=0x302_pre=0xe0_post=0xe0_bld=0x3e8
  ```
  Both `pre=0xe0` and `post=0xe0` include the RAM patch bit (`0x80`) and configuration bit (`0x40`), so the driver skipped the upload. The build number may vary. A `verify_rampatch_err` or `verify_firmware_err` stage means the driver could not confirm the required status flags.
- **Check wake recovery** with the same command after sleep. `QcaBtMacWake` starts at `armed` if the notification handler registered. After wake, `verified_on_attach` means this instance verified the controller at startup and received a wake without a preceding sleep. `in_use` means a retained controller had an open USB session, so this check was skipped. For retained controllers that were available, `intact` means the firmware survived and `recovered` means a reload succeeded. `QcaBtMacWakeRecoveries` counts successful reloads for this USB device instance. `open_failed` means the device could not be opened. For `failed`, check `QcaBtMacStage` for the error.
- **Check macOS Bluetooth Stack:**
  ```sh
  system_profiler SPBluetoothDataType
  ```
  Confirm `State: On`, a valid MAC `Address` (not `NULL`), and `Firmware Version: v602 c0` (or equivalent non-zero RAM firmware build).

---

## Troubleshooting

**Bluetooth shows On after wake but connections fail.** On the E5-575, the controller sometimes lost its USB connection during sleep. After firmware reloaded, `bluetoothd` sometimes left interface 0 closed and logged HCI status `1205`. Check for a `bluetoothd` client under `IOUSBHostInterface@0` in `ioreg -r -n HS05 -lw0` and test a real connection. The `verified_on_attach` status only confirms firmware verification.

**Controller missing from USB.** On the E5-575, run `ioreg -r -n HS05 -l -w0` and look for a child with `idVendor = 1226` and `idProduct = 12309`. The loader can only attach once macOS detects the device. If the controller disappears after sleep, check the internal USB port mapping and power settings.

**Bluetooth turns off during a connection.** Earlier `bluetoothd` crash reports on the test machine showed `SIGBUS` with an APFS compressed data hash mismatch. The affected file regions also contained [BlueToolFixup](https://github.com/acidanthera/BrcmPatchRAM/blob/master/BrcmPatchRAM/BlueToolFixup.cpp) runtime changes. This [reported interaction](https://github.com/retropineaple/ForbiddenItlwm/blob/main/docs/TROUBLESHOOTING.md#bluetooth-turns-off-after-some-hours-and-bluetoothd-crash-reports-say-kern_memory_error) remains unresolved. If Bluetooth turns off despite a successful firmware check, inspect `/Library/Logs/DiagnosticReports/bluetoothd*.ips` for these errors.

## Feature support

QcaBtMac loads Bluetooth firmware. It does not provide AirDrop, Handoff, Universal Clipboard or Apple Watch Unlock.
