# OTG Device

OTG Device is open-source firmware that turns MCU development boards into standard USB accessories for Gizlet OS and other hosts. It builds on [GizOS](https://github.com/GizClaw/gizos): portable apps use the GizOS Platform Abstraction Layer (PAL) and Runtime, and each firmware target combines one app with one board.

Every accessory uses a standard USB device class, so the host needs no OTG Device driver. Any supported development board can run any app it has the hardware for.

## Apps

| App | USB class | Host driver | Status |
| --- | --- | --- | --- |
| `ble` | Bluetooth controller (`E0/01/01`) | Linux `btusb`; BlueZ shows `hci0` | ESP32-S3-DevKitC-1 |
| `combo` | Composite: Bluetooth/BLE (`E0/01/01`) + Wi-Fi CDC-ECM (`02/06/00`) + UAC 1.0 Mic (`01/01/00`) | Linux `btusb` + `cdc_ether` + `snd-usb-audio` | JieLi AC7912AB OTG Dongle |

`ble` makes the board a USB Bluetooth LE adapter. The board runs only its BLE controller; the host's Bluetooth stack (BlueZ on Linux) drives it over HCI. HCI commands arrive on the control endpoint, events leave on an interrupt endpoint, and ACL data uses a bulk endpoint pair. ESP32-S3 controllers support Bluetooth LE only, not BR/EDR (classic) devices such as headsets.

`combo` exposes a single USB 2.0 composite device combining:

- **Bluetooth / BLE (`E0/01/01`, interfaces 0..1)**: dual-mode BR/EDR + BLE HCI controller driven by host BlueZ (`btusb`).
- **Wi-Fi (`CDC-ECM`, interfaces 2..3)**: standard USB Ethernet interface (`cdc_ether`) bridged at Layer 2 to the on-board 2.4 GHz Wi-Fi station so the host runs its own DHCP/IP stack. An in-band link-local UDP control responder on `169.254.79.12:7912` handles `STATUS`, `SCAN`, `CONNECT <ssid> [psk]`, `DISCONNECT`, `LED on|off|auto`, and `BUTTON`.
- **Microphone (`UAC 1.0`, interfaces 4..5)**: 16 kHz, 16-bit signed mono PCM capture from the on-board analog MEMS microphone (`snd-usb-audio` / ALSA), with standard Feature Unit mute and volume controls.

A Linux host needs `CONFIG_BT` and `CONFIG_BT_HCIBTUSB` for Bluetooth, `CONFIG_USB_NET_CDCETHER` for CDC-ECM, and `CONFIG_SND_USB_AUDIO` for UAC 1.0. macOS does not use third-party USB Bluetooth controllers, so test Bluetooth there with a raw HCI client over libusb.

## Repository layout

```text
apps/ble/                       portable HCI relay between controller and host transports
apps/combo/                     portable Wi-Fi + BT/BLE + UAC mic composite accessory app
boards/jieli/ac7912_dongle/     board package for the JieLi AC7912AB USB-C OTG dongle
libs/audio/uac_mic/             lock-free SPSC PCM ring buffer and UAC 1.0 gain/mute state
libs/audio/jieli_amic/          WL82 analog MEMS mic capture via audio_server
libs/bt/hci/                    HCI packet types, transport ports, ACL reassembly
libs/bt/esp_vhci/               ESP-IDF BLE controller through virtual HCI
libs/bt/jieli_btctrler/         WL82 dual-mode BR/EDR + BLE controller-only HCI transport
libs/usb/composite/             standard USB 2.0 BT + CDC-ECM + UAC 1.0 descriptors & framing
libs/usb/esp_tinyusb_bth/       ESP-IDF TinyUSB Bluetooth class device
libs/usb/jieli_husb_combo/      WL82 High-Speed USB (HUSB) composite device driver
libs/wifi/bridge/               Layer-2 Ethernet bridge and 169.254.79.12:7912 UDP control plane
libs/wifi/jieli_wifi_l2/        WL82 Wi-Fi STA L2 RX/TX hook and scan/connect adapter
targets/esp_idf_firmware/<app>/<manufacturer>/<board>/
                                ESP-IDF firmware entry: board + app + sdkconfig
targets/jieli_firmware/<app>/<manufacturer>/<board>/
                                JieLi WL82 standalone firmware entry: board + app + task policy
```

Targets reuse GizOS board packages whenever available. A `boards/` directory holds custom hardware that GizOS does not cover. The first directory under `targets/` names the artifact type; these firmware images are standalone and do not use H2Loader.

## Build and test

Install Bazel 9.2.0, or a Bazelisk launcher that reads `.bazelversion`. `MODULE.bazel` pins GizOS to a specific commit. To develop against a local GizOS checkout, add `common --override_module=gizos=/path/to/gizos` to an untracked `user.bazelrc`.

Run the host unit tests on an Apple silicon Mac:

```sh
bazel test --config=macos_arm64 //apps/... //libs/...
```

On Linux, use `--config=linux_x86_64` or `--config=linux_arm64` instead.

### ESP32-S3-DevKitC-1 (`ble`)

A firmware build needs the ESP-IDF revision pinned by GizOS, which is ESP-IDF 6.2 at `ddb3852`. Set `IDF_PATH`, `IDF_TOOLS_PATH` and `IDF_PYTHON_ENV_PATH`; `bunx @gizclaw/gizos setup esp-idf 6.2` installs that SDK. Then run:

```sh
bazel build --config=esp32s3 //targets/esp_idf_firmware/ble/espressif/esp32s3_devkitc_1:firmware
```

The build writes `combined_factory.bin` and `flasher_args.json` to `bazel-bin/targets/esp_idf_firmware/ble/espressif/esp32s3_devkitc_1/firmware/`.

The board has two USB-C ports. The port labeled **USB** connects to the ESP32-S3 native USB controller. While `ble` is running, TinyUSB owns that controller, so the port enumerates as `OTG Device BLE` (`303a:40e0`) rather than the built-in USB Serial/JTAG port. The port labeled **UART** carries the boot console and logs, and it is the usual flashing port.

Flash the combined image through the UART port:

```sh
esptool.py --chip esp32s3 -p <uart-port> write_flash 0x0 combined_factory.bin
```

To flash through the native USB port instead, hold **BOOT**, press **RESET**, and release **BOOT**. The ROM bootloader then exposes its own USB serial port. Press **RESET** after flashing.

The target assumes a DevKitC-1 module with octal PSRAM, which is the GizOS board default. It uses an 8 MB flash layout, which also fits modules with larger flash.

### JieLi AC7912AB OTG Dongle (`combo`)

A WL82 firmware build runs on Linux (`x86_64` or GizMoth managed `arm64`) with the pinned `fw-AC791N_SDK` (`eb04f19`) and JieLi `pi32v2` toolchain. Set `JIELI_TOOLCHAIN_ROOT`, `JIELI_POSTBUILD_ROOT`, and `JIELI_AC791N_SDK_PATH`, then run:

```sh
bazel build --config=ac791n //targets/jieli_firmware/combo/jieli/ac7912_dongle:firmware
```

The build writes `firmware.elf`, `symbols.txt`, `jl_isd.bin`, `jl_isd.fw`, `update.ufw`, and `manifest.json` to `bazel-bin/targets/jieli_firmware/combo/jieli/ac7912_dongle/firmware/`. See [boards/jieli/ac7912_dongle/README.md](boards/jieli/ac7912_dongle/README.md) for the schematic pinout and flashing notes.

## Validation

On a Linux host:

- `btusb` binds the board and `hciconfig` or `btmgmt info` lists the new controller.
- `bluetoothctl` scans, connects to a BLE peripheral and reads or writes a GATT characteristic.
- For `combo`: `cdc_ether` creates a USB Ethernet interface (configure `169.254.79.1/16` to send `STATUS`/`SCAN`/`CONNECT <ssid> <psk>`/`LED on|off|auto`/`BUTTON` over UDP to `169.254.79.12:7912`, then run DHCP once associated), and `arecord -l` lists `OTG AC7912 Mic` for 16 kHz S16LE mono capture.
- The device reappears cleanly after reconnecting USB.

Record the kernel version and any configuration it needs.

## License

Apache License 2.0. See [LICENSE](LICENSE).
