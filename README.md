# Kurs

ESP32 multi-tool firmware for a 128x128 ST7735 display + 3-button UI (Up/Down/Select). Built with PlatformIO/Arduino.

## Hardware

- ESP32 dev board
- ST7735 128x128 SPI TFT display
- 3 buttons (Prev/Next/Select)
- nRF24L01 module (optional, for the NRF24 tools)
- DHT22 sensor (optional)
- Battery voltage divider on an ADC pin (optional, for the battery indicator)

Pin mapping and other board-specific settings live in [`platformio.ini`](platformio.ini) as build flags (`TFT_*`, `UP_BTN`/`DW_BTN`/`SEL_BTN`, `NRF24_*`, `DHTPIN`, `BATTERY_PIN`, ...) - adjust those to match your wiring.

## Features

- **WiFi** - connect/disconnect, network info, Fox Hunt (RSSI proximity to an AP), LAN scan, WiFi attacks
- **BLE** - Find Device (live RSSI tracking), BLE Scanner, BLE Hunter (passive traffic stats), BLE Spam (iOS/Android/Windows/Samsung popup spam with adjustable speed/TX power), iBeacon
- **NRF24** - 2.4GHz tools via the nRF24L01 module
- **Games** - Snake, Pong, Reflex, Flappy, Simon, Breakout, with saved high scores
- **Others** - DHT22 readout, Matrix Rain screensaver, flashlight, timer, notes, flash file manager, Morse code flasher, password generator
- **Config** - brightness, theme (9 presets + custom hue picker), clock, screen timeout, orientation, animation toggle, about screen, restart

## Building

Requires [PlatformIO](https://platformio.org/).

```sh
pio run -e esp32dev              # build
pio run -e esp32dev -t upload    # flash (add --upload-port /dev/ttyUSB0 if needed)
```

The firmware uses a single 3MB app partition (no OTA) plus a LittleFS data partition for the file manager - see `board_build.partitions = huge_app.csv` in `platformio.ini`.

## Project layout

```
src/            firmware source (this is what PlatformIO actually builds)
include/        public headers (PlatformIO convention, currently unused)
lib/            private libraries (PlatformIO convention, currently unused)
test/           PlatformIO test stubs (currently unused)
platformio.ini  build configuration, pin mapping, library dependencies
```
