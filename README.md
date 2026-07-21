# Kurs

> **Status: Beta.** Things mostly work but expect rough edges.

ESP32 multi-tool firmware for a 128x128 ST7735 display + 3-button UI (Up/Down/Select). Built with PlatformIO/Arduino, fully open source - pin mapping and hardware options are just build flags in `platformio.ini`, so adapting it to your own wiring/board is mostly a matter of changing a few `-D` values, not touching the code.

## Credits

A large part of this - the overall multi-tool menu concept, and several of the BLE payload formats/attacks - is based on and ported from [**Bruce**](https://github.com/pr3y/Bruce), an open-source ESP32 multi-tool firmware. Go check out the original project.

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

---

## На русском

> **Статус: бета.** В целом всё работает, но местами возможны шероховатости.

Прошивка-мультитул для ESP32 с дисплеем ST7735 128x128 и управлением на 3 кнопки (Вверх/Вниз/Выбор). Собирается через PlatformIO/Arduino, полностью открытый исходный код - распиновка и аппаратные настройки задаются простыми build-флагами в `platformio.ini`, так что адаптировать прошивку под свою плату/распиновку можно, почти не трогая код - достаточно поменять несколько значений `-D`.

### Благодарности

Значительная часть проекта - общая концепция мультитул-меню и часть форматов/атак BLE - основана на и портирована из [**Bruce**](https://github.com/pr3y/Bruce), открытой ESP32-прошивки мультитула. Загляните в оригинальный проект.

### Железо

- Плата ESP32
- SPI TFT-дисплей ST7735 128x128
- 3 кнопки (Prev/Next/Select)
- Модуль nRF24L01 (опционально, для инструментов NRF24)
- Датчик DHT22 (опционально)
- Делитель напряжения батареи на ADC-пине (опционально, для индикатора заряда)

Распиновка и прочие настройки под конкретную плату задаются как build-флаги в [`platformio.ini`](platformio.ini) (`TFT_*`, `UP_BTN`/`DW_BTN`/`SEL_BTN`, `NRF24_*`, `DHTPIN`, `BATTERY_PIN` и т.д.) - подставьте свои значения под вашу схему.

### Возможности

- **WiFi** - подключение/отключение, информация о сети, Fox Hunt (поиск точки доступа по RSSI), сканирование локальной сети, WiFi-атаки
- **BLE** - Find Device (отслеживание устройства по RSSI в реальном времени), BLE Scanner, BLE Hunter (пассивная статистика трафика), BLE Spam (спам попапами iOS/Android/Windows/Samsung с настраиваемой скоростью/мощностью), iBeacon
- **NRF24** - инструменты 2.4ГГц через модуль nRF24L01
- **Игры** - Snake, Pong, Reflex, Flappy, Simon, Breakout с сохранением рекордов
- **Прочее** - показания DHT22, заставка Matrix Rain, фонарик, таймер, заметки, файловый менеджер на флеше, азбука Морзе, генератор паролей
- **Config** - яркость, тема (9 пресетов + свой цвет), часы, тайм-аут экрана, ориентация, отключение анимаций, экран "О программе", перезагрузка

### Сборка

Нужен [PlatformIO](https://platformio.org/).

```sh
pio run -e esp32dev              # собрать
pio run -e esp32dev -t upload    # прошить (добавьте --upload-port /dev/ttyUSB0 при необходимости)
```

Прошивка использует один раздел приложения на 3MB (без OTA) плюс раздел LittleFS для файлового менеджера - см. `board_build.partitions = huge_app.csv` в `platformio.ini`.

### Структура проекта

```
src/            исходники прошивки (именно отсюда PlatformIO реально собирает проект)
include/        публичные заголовки (соглашение PlatformIO, сейчас не используется)
lib/            приватные библиотеки (соглашение PlatformIO, сейчас не используется)
test/           заглушки тестов PlatformIO (сейчас не используется)
platformio.ini  конфигурация сборки, распиновка, зависимости библиотек
```
