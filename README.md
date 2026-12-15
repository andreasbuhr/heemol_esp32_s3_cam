# Gas meter camera (heemol ESP32-S3 CAM)

Goal: read an analog gas meter with a camera and send the reading to Home Assistant.

**Status:** hello world. The firmware prints board information and a heartbeat over USB.
A separate `camera_test` app takes pictures. Wi-Fi and Home Assistant are not implemented yet.

## Hardware

Read from the connected board:

| Item  | Value                                  |
|-------|----------------------------------------|
| Chip  | ESP32-S3 rev v0.2, dual core, 240 MHz  |
| Flash | 16 MB                                  |
| PSRAM | 8 MB, octal                            |
| USB   | Built-in USB Serial/JTAG (USB-C)       |
| Camera | OV3660                                |

### Pins

The camera pins are confirmed with `camera_test`. The SD card pins have the pull-up resistors
expected for a card slot, but no card has been tried yet. The LED pins are not confirmed.
All of them were taken from the `freenove-esp32s3-n16r8` target of the AI-on-the-edge-device SLFork,
which is meant for pin-compatible ESP32-S3-CAM boards.

| Function                | GPIO                           |
|-------------------------|--------------------------------|
| Camera XCLK / PCLK      | 15 / 13                        |
| Camera VSYNC / HREF     | 6 / 7                          |
| Camera SDA / SCL        | 4 / 5                          |
| Camera Y2..Y9           | 11, 9, 8, 10, 12, 18, 17, 16   |
| SD card CLK / CMD / D0  | 39 / 38 / 40                   |
| Status LED              | 2                              |
| RGB LED (WS2812)        | 48                             |

## Build and flash

Requires [ESP-IDF](https://docs.espressif.com/projects/esp-idf/) v5.3 (tested with v5.3.4).

```bash
. ~/development/esp-idf/export.sh
idf.py build
idf.py -p /dev/cu.usbmodem101 flash monitor
```

Leave the monitor with `Ctrl+]`. If flashing cannot connect, hold the BOOT/IO0 button
while pressing reset, then try again.

Board settings live in `sdkconfig.defaults`. After changing them, delete the generated
`sdkconfig` and rebuild.

## Camera test

Flash the test app, then save a picture to `capture.jpg`:

```bash
idf.py -C camera_test -p /dev/cu.usbmodem101 flash
uv run --with pyserial camera_test/capture.py /dev/cu.usbmodem101
```

This replaces the hello world firmware on the board.

## Board self-test

Tests memory, Wi-Fi reception, the camera, the LEDs and the SD slot wiring. It takes about
two minutes and then keeps cycling the LEDs so that they can be checked by eye:

```bash
idf.py -C board_test -p /dev/cu.usbmodem101 flash
uv run --with pyserial board_test/run.py /dev/cu.usbmodem101
```

Results from 2026-12-15, without an SD card:

| Test                  | Result                                                             |
|-----------------------|--------------------------------------------------------------------|
| PSRAM                 | 8064 KB written and read twice, no errors                          |
| Flash                 | Works at 8 MB and at the end of 16 MB                              |
| Camera                | All pictures complete, up to 2048x1536 at 11 per second            |
| Camera and Wi-Fi scan | 60 s, 823 pictures, no errors or restarts, chip at 51 °C           |
| Wi-Fi reception       | Weak: strongest network at -75 dBm                                 |
| Lens focus            | Nearby objects are blurry, needs adjusting for the meter distance  |
| SD slot               | Pull-ups present on GPIO 38, 39 and 40, no card tried              |
| LEDs                  | Not visible to the camera, check by eye                            |

## Factory firmware

`backup/factory_flash_16MB.bin` is a full copy of the flash as delivered (a camera web
server demo by the manufacturer). To restore it:

```bash
uvx esptool --port /dev/cu.usbmodem101 write-flash 0 backup/factory_flash_16MB.bin
```

SHA-256: `60d7e2a491806591e7b334b884211bf0ec0badce931fb3f10db53a83fbc78ee4`

## Using AI-on-the-edge-device

- [jomjol/AI-on-the-edge-device](https://github.com/jomjol/AI-on-the-edge-device) has no
  ESP32-S3 release as of v16.1.0
  ([issue](https://github.com/jomjol/AI-on-the-edge-device/issues/3927)).
- [Slider0007's fork](https://github.com/Slider0007/AI-on-the-edge-device) (SLFork) ships
  ESP32-S3 builds. `freenove-esp32s3-n16r8` matches this board's chip, flash and PSRAM.
- It needs a FAT32 SD card of at most 32 GB for its configuration, web pages and models.
- Its license allows private, non-commercial use only.
