# JieLi AC7912AB OTG Dongle (`ac7912_dongle`)

Board support package for the custom JieLi AC7912AB (`QFN68`) USB-C OTG dongle (`AC7912-dongle-1217` schematic).

## Hardware summary

- **SoC**: JieLi `AC7912AB` (WL82 dual-core `pi32v2`, 320 MHz, 8 MB SiP SDRAM, 2.4 GHz Wi-Fi + Bluetooth 5.0 BR/EDR & BLE)
- **Crystal**: 24 MHz (`X1`)
- **SPI NOR Flash**: 8 MB `P25Q64SH` (`U8`, `PD0`/`PD1`/`PD4`/`PD5`; `WPN` and `HOLDN` tied to `V33`, so **2-line SPI `SPI=2_1_0_0`** is mandatory — never enable `CONFIG_FLASH_FOUR_WIDTH_ENABLE`)
- **Primary USB-C Data Port**: `HUSB` (`USB1`, pins 28/29 `HUSBDM`/`HUSBDP`, High-Speed USB 2.0) wired directly to Type-C `D-`/`D+`
- **Flashing Port**: `FUSB` (`USB0`, pins 36/37 `USBDM`/`USBDP`) routed to Type-C `SBU1`/`SBU2` and test pads `TP6`/`TP7` for the dedicated USB download adapter
- **Microphone**: Analog MEMS mic `MIC3` (`LMA2718T421-OA5-2`) AC-coupled into `PH9` (`MIC1P`) / `PH8` (`MIC1N`) (`LADC_CH_MIC1_P_N`, single channel)
- **Status LED (`LED2`)**: Blue LED on `PC10` (active-HIGH through 10 kOhm)
- **User Button (`K2`)**: Tactile switch on `PB1` (active-LOW; also wired to U-Boot 8-second long-press reset `RESET=PB01_08_0`)
- **Download Button (`K1`)**: Tactile switch on `PD0` (`FLASH_CLK`, Mask-ROM download trigger)
- **Debug UART**: `CON4` pin 2 = `PB3` (`UART2` TX-only at 1,000,000 baud, matching U-Boot `UTTX=PB03; UTBD=1000000`)

## Pin map

| Signal | Pin | Direction | Notes |
| --- | --- | --- | --- |
| `HUSBDM` / `HUSBDP` | Pin 28 / Pin 29 | Bidirectional | USB 2.0 High-Speed device (`USB1`) on Type-C `D-`/`D+` |
| `USBDM` / `USBDP` | Pin 36 / Pin 37 | Bidirectional | `USB0` (`FUSB`) on Type-C `SBU1`/`SBU2` + `TP6`/`TP7` (flashing) |
| `MIC1P` / `MIC1N` | `PH9` / `PH8` | Analog IN | Differential MEMS microphone `MIC3` |
| `LED2` (Blue) | `PC10` | Digital OUT | Active-HIGH status LED |
| `K2` (Button) | `PB1` | Digital IN | Active-LOW user button (internal pull-up) + 8s long-press reset |
| `K1` (BOOT) | `PD0` | Input | Hold during power-up to enter Mask-ROM USB download mode |
| `UART2 TX` | `PB3` | Digital OUT | Boot & runtime log output on `CON4` pin 2 (1 Mbps, 8N1) |
| `SPI Flash` | `PD0/PD1/PD4/PD5` | SPI | 8 MB 2-line NOR flash (`P25Q64SH`) |

## Build and flash

Build the standalone `combo` firmware (Wi-Fi + BT/BLE + UAC Mic) on Linux x86_64 or GizMoth Linux ARM64 with the pinned `fw-AC791N_SDK` and JieLi toolchain environment variables configured:

```sh
bazel build --config=ac791n //targets/jieli_firmware/combo/jieli/ac7912_dongle:firmware
```

Outputs are written to `bazel-bin/targets/jieli_firmware/combo/jieli/ac7912_dongle/firmware/`:

- `jl_isd.bin` — full extended NOR flash image
- `jl_isd.fw` — JieLi download container for the USB flashing adapter
- `update.ufw` — upgrade image
- `firmware.elf` and `symbols.txt` — linked ELF and symbol size table
