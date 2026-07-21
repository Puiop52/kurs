#include "nrf24.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"
#include <SPI.h>
#include <vector>

SPIClass nrfSPI(HSPI);
RF24 radio(NRF24_CE_PIN, NRF24_SS_PIN, 4000000);
JamConfig jamConfig;
static bool nrf_ready = false;

// Shared display strings for the jamConfig fields - used by both nrf_info()
// and nrf_settings() so the two screens can never drift out of sync with
// each other. Index order matches the RF24 library's own enum values
// (rf24_pa_dbm_e / rf24_datarate_e), so jamConfig.paLevel/dataRate can index
// straight into these without a translation table.
static const char* kPaNames[4]       = {"MIN", "LOW", "HIGH", "MAX"};
static const char* kDataRateNames[3] = {"1Mbps", "2Mbps", "250kbps"};
static const char* kStrategyNames[2] = {"CW", "Flood"};

// ─── Инициализация ─────────────────────────────────
bool nrf24_begin() {
    if (nrf_ready) return true;

    nrfSPI.begin(NRF24_SCK, NRF24_MISO, NRF24_MOSI, NRF24_SS_PIN);
    delay(5);

    if (!radio.begin(&nrfSPI)) {
        return false;
    }

    radio.setPALevel(RF24_PA_MAX);
    radio.setDataRate(RF24_250KBPS);
    radio.setCRCLength(RF24_CRC_16);
    radio.setChannel(76);
    radio.setAddressWidth(5);
    radio.setAutoAck(false);
    radio.setRetries(0,0);
    radio.setPayloadSize(32);
    nrf_ready = true;
    return true;
}

void nrf_end() {
    if (!nrf_ready) return;
    radio.stopConstCarrier();
    radio.flush_tx();
    radio.powerDown();
    nrfSPI.end();
    nrf_ready = false;
}

// ─── Сканирование каналов ──────────────────────────
// Возвращает vector<int> с номерами каналов, где обнаружена активность
std::vector<int> nrf_scan_active_channels(int start = 0, int end = 125, int samples = 5, int threshold_percent = 25) {
    std::vector<int> active;
    if (!nrf_ready && !nrf24_begin()) return active;

    // Настройка для сканирования
    radio.setAutoAck(false);
    radio.disableCRC();
    radio.setAddressWidth(2);
    radio.setDataRate(RF24_1MBPS);
    radio.setPayloadSize(32);

    for (int ch = start; ch <= end; ch++) {
        radio.setChannel(ch);
        int hits = 0;
        for (int i = 0; i < samples; i++) {
            radio.startListening();
            delayMicroseconds(256);          // время для обнаружения
            if (radio.testRPD()) hits++;
            radio.stopListening();
        }
        if ((hits * 100 / samples) >= threshold_percent) {
            active.push_back(ch);
        }
    }
    return active;
}

// ─── Применение настроек джаммера к радио ──────────
// Единственное место, которое переводит jamConfig в реальные вызовы RF24.
// Раньше каждый джаммер хардкодил RF24_PA_MAX/RF24_2MBPS и полностью
// игнорировал jamConfig - меню Settings не имело никакого эффекта. Вызывается
// перед стартом каждого джаммера и заново после любого сканирования (сканер
// меняет ширину адреса/скорость/размер payload под себя).
static void applyJamRadioConfig() {
    radio.setPALevel((rf24_pa_dbm_e)jamConfig.paLevel);
    radio.setDataRate((rf24_datarate_e)jamConfig.dataRate);
    radio.setAddressWidth(5);
    radio.setPayloadSize(2);
    radio.setAutoAck(false);
}

// Следующий индекс канала для перебора: по кругу, либо - если включён Random
// Hop в настройках - случайный (не повторяющий текущий). Второй toggle,
// который раньше существовал только в UI и ни на что не влиял.
static int nextHopIndex(int cur, int count) {
    if (count <= 1) return 0;
    if (!jamConfig.randomHop) return (cur + 1) % count;
    int next;
    do { next = random(count); } while (next == cur);
    return next;
}

// Один "тик" глушения канала `ch`, поведение зависит от jamConfig.strategy:
//  - CW (0):    встроенная несущая nRF24 (startConstCarrier). Радио читает
//               регистр канала "на лету", поэтому смена канала при уже
//               запущенной несущей - это просто setChannel(), без перезапуска;
//               `carrierOn` отслеживает, запущена ли она, чтобы не дёргать
//               start/stop чаще, чем нужно (совпадает с прежним поведением).
//  - Flood (1): вместо голой несущей - непрерывная отправка мусорных пакетов.
//               Работает и там, где чистую несущую фильтруют/игнорируют, а
//               настоящий трафик - нет.
static void jamHold(uint8_t ch, bool &carrierOn) {
    radio.setChannel(ch);
    if (jamConfig.strategy == 0) {
        if (!carrierOn) {
            radio.startConstCarrier((rf24_pa_dbm_e)jamConfig.paLevel, ch);
            carrierOn = true;
        }
    } else {
        if (carrierOn) { radio.stopConstCarrier(); carrierOn = false; }
        static uint8_t junk[2] = {0xAA, 0x55};
        for (int i = 0; i < 6; i++) radio.write(junk, sizeof(junk));
    }
}

// Останавливает то, что сейчас активно (несущую или просто помечает флаг) -
// вызывать перед сменой режима/канала-сета или перед выключением радио.
static void jamStop(bool &carrierOn) {
    if (carrierOn) { radio.stopConstCarrier(); carrierOn = false; }
}

// Дышащая точка "передатчик жив" - тот же приём, что и на экране DHT, только
// напрямую на tft (эти экраны не используют спрайт).
static void drawTxPulse(int x, int y, uint32_t nowMs) {
    uint8_t breathe = (uint8_t)(255 * (0.5 + 0.5 * sin(nowMs / 350.0)));
    tft.fillCircle(x, y, 3, blend565(BGCOLOR, TFT_GREEN, 80 + breathe / 2));
}

// Единая нижняя строка статуса, показывающая, что параметры из Settings
// реально применены (PA/скорость/стратегия/hop) - раньше это никак не было
// видно оператору, а теперь наглядно доказывает, что переключатели работают.
static void drawJamConfigLine(int y) {
    tft.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
    tft.setTextSize(FP);
    String line = String(kPaNames[jamConfig.paLevel]) + " " + kDataRateNames[jamConfig.dataRate] +
                  " " + kStrategyNames[jamConfig.strategy] + (jamConfig.randomHop ? " +Hop" : "");
    tft.setCursor(12, y);
    tft.print(line);
}

// ─── Умная глушилка (сканирует и глушит активные) ──
void nrf_smart_jammer() {
    if (!nrf24_begin()) { displayError("NRF24 not found!"); return; }

    drawMainBorder();
    tft.setCursor(12, 30);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.print("Smart Jammer");
    tft.setCursor(12, 44);
    tft.print("Scanning...");

    feedActivity();
    auto active = nrf_scan_active_channels(0, 125, 5, 25);
    if (active.empty()) {
        displayError("No active channels found!");
        delay(1200);
        nrf_end();
        return;
    }

    applyJamRadioConfig();

    int chIdx = 0;
    bool carrierOn = false;
    uint32_t lastCW = millis();
    uint32_t lastScan = millis();
    const uint32_t rescanInterval = 10000;  // пересканировать каждые 10 сек

    jamHold(active[0], carrierOn);
    drawMainBorder();
    displayRedStripe("Running (Smart)", TFT_WHITE, TFT_GREEN);

    while (true) {
        checkScreenTimeout();

        if (checkEscPress() || checkPrevPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        // Периодическое обновление списка активных каналов
        if (millis() - lastScan > rescanInterval) {
            jamStop(carrierOn);
            delay(5);
            auto newActive = nrf_scan_active_channels(0, 125, 5, 25);
            if (!newActive.empty()) {
                active = newActive;
                chIdx = 0;
            }
            applyJamRadioConfig(); // сканер поменял ширину адреса/скорость под себя - вернуть настройки джаммера
            jamHold(active[chIdx], carrierOn);
            lastScan = millis();
            lastCW = millis();
        }

        // Перезапуск несущей каждые 3 сек (защита) - только в режиме CW
        if (jamConfig.strategy == 0 && millis() - lastCW > 3000) {
            jamStop(carrierOn);
            delayMicroseconds(100);
            jamHold(active[chIdx], carrierOn);
            lastCW = millis();
        }

        chIdx = nextHopIndex(chIdx, active.size());
        jamHold(active[chIdx], carrierOn);
        delayMicroseconds(150);

        static uint32_t lastDraw = 0;
        uint32_t now = millis();
        if (now - lastDraw >= 200) {
            lastDraw = now;
            tft.fillRect(6, 40, WIDTH - 12, 56, BGCOLOR);
            tft.setTextColor(FGCOLOR, BGCOLOR);
            tft.setTextSize(FP);
            tft.setCursor(12, 44);
            tft.printf("Targets: %d", (int)active.size());
            tft.setCursor(12, 58);
            tft.printf("CH: %d (%d MHz)", active[chIdx], 2400 + active[chIdx]);
            drawJamConfigLine(76);
            drawTxPulse(WIDTH - 14, 46, now);
        }

        drawComboProgressBar();
    }

    jamStop(carrierOn);
    nrf_end();
}

// ─── Обычная глушилка (WiFi / BLE / Full) ─────────
void nrf_jammer() {
    // Каналы WiFi (1-13 -> nRF каналы)
    const byte ch_wifi[] = {12,17,22,27,32,37,42,47,52,57,62,67,72};
    const byte ch_ble[]  = {
        2,4,6,8,10,12,14,16,18,20,22,24,26,28,30,32,
        34,36,38,40,42,44,46,48,50,52,54,56,58,60,62,
        64,66,68,70,72,74,76,78,80
    };
    byte ch_full[126];
    for (int i = 0; i < 126; i++) ch_full[i] = i;

    struct { const char *n; const byte *c; int s; uint16_t col; } modes[] = {
        {"WiFi", ch_wifi, sizeof(ch_wifi), TFT_CYAN},
        {"BLE",  ch_ble,  sizeof(ch_ble),  TFT_BLUE},
        {"Full", ch_full, 126,             TFT_RED}
    };

    if (!nrf24_begin()) { displayError("NRF24 not found!"); return; }
    applyJamRadioConfig();

    int mi = 0, hi = 0;
    bool carrierOn = false;
    bool redraw = true;
    uint32_t lastCW = millis();
    uint32_t lastScreenUpdate = 0;

    jamHold(modes[mi].c[0], carrierOn);

    drawMainBorder();
    displayRedStripe("Running...", TFT_WHITE, TFT_GREEN);
    feedActivity();

    while (true) {
        checkScreenTimeout();

        bool prev = checkPrevPress();
        bool next = checkNextPress();
        if ((prev || next) && consumeWakePress()) continue;
        if (prev) break;

        if (next) {
            jamStop(carrierOn);
            mi = (mi + 1) % 3;
            hi = 0;
            jamHold(modes[mi].c[0], carrierOn);
            lastCW = millis();
            redraw = true;
        }

        if (jamConfig.strategy == 0 && millis() - lastCW > 3000) {
            jamStop(carrierOn);
            delayMicroseconds(100);
            jamHold(modes[mi].c[hi], carrierOn);
            lastCW = millis();
        }

        hi = nextHopIndex(hi, modes[mi].s);
        jamHold(modes[mi].c[hi], carrierOn);
        delayMicroseconds(150);

        uint32_t now = millis();
        if (redraw || (now - lastScreenUpdate >= 200)) {
            lastScreenUpdate = now;
            tft.fillRect(6, 40, WIDTH - 12, 56, BGCOLOR);

            tft.fillRoundRect(12, 42, 60, 16, 8, modes[mi].col);
            tft.setTextColor(BGCOLOR, modes[mi].col);
            tft.setTextSize(FP);
            tft.setCursor(12 + 30 - (int)(strlen(modes[mi].n) * 3), 47);
            tft.print(modes[mi].n);

            tft.setTextColor(FGCOLOR, BGCOLOR);
            tft.setCursor(12, 64);
            tft.printf("CH: %d (%d MHz)", modes[mi].c[hi], 2400 + modes[mi].c[hi]);
            drawJamConfigLine(78);
            drawTxPulse(WIDTH - 14, 48, now);

            redraw = false;
        }

        drawComboProgressBar();
    }

    jamStop(carrierOn);
    nrf_end();
}

// ─── Прицельная глушилка одного канала ────────────
void nrf_channel_jammer() {
    if (!nrf24_begin()) { displayError("NRF24 not found!"); return; }
    applyJamRadioConfig();

    int ch = 0;
    bool carrierOn = false;
    uint32_t lastCW = millis();

    jamHold(ch, carrierOn);

    drawMainBorder();
    displayRedStripe("Running...", TFT_WHITE, TFT_GREEN);
    feedActivity();

    bool redraw = true;
    while (true) {
        checkScreenTimeout();

        bool prev = checkPrevPress();
        bool next = checkNextPress();
        bool sel  = checkSelPress();
        if ((prev || next || sel) && consumeWakePress()) continue;
        if (prev) break;

        if (next || sel) {
            ch = next ? (ch + 1) % 126 : (ch + 125) % 126;
            jamStop(carrierOn);
            jamHold(ch, carrierOn);
            lastCW = millis();
            redraw = true;
        }

        if (jamConfig.strategy == 0 && millis() - lastCW > 3000) {
            jamStop(carrierOn);
            delayMicroseconds(100);
            jamHold(ch, carrierOn);
            lastCW = millis();
        } else if (jamConfig.strategy == 1) {
            jamHold(ch, carrierOn); // flood: keep transmitting every tick
        }

        uint32_t now = millis();
        static uint32_t lastDraw = 0;
        if (redraw || now - lastDraw >= 200) {
            lastDraw = now;
            tft.fillRect(6, 40, WIDTH - 12, 56, BGCOLOR);
            tft.setTextColor(FGCOLOR, BGCOLOR);
            tft.setTextSize(FG);
            tft.setCursor(12, 44);
            tft.printf("CH %d", ch);
            tft.setTextSize(FP);
            tft.setCursor(12, 66);
            tft.printf("%d MHz", 2400 + ch);
            drawJamConfigLine(80);
            drawTxPulse(WIDTH - 14, 48, now);
            redraw = false;
        }

        drawComboProgressBar();
        delay(10);
    }

    jamStop(carrierOn);
    nrf_end();
}

// ─── Отправка команд ─────────────────────────────
void nrf_send_command(uint8_t cmd) {
    static uint8_t pktID = 0;
    CmdPacket pkt;
    pkt.id = ++pktID;
    pkt.cmd = cmd;

    if (!nrf_ready) nrf24_begin();
    if (!nrf_ready) return;

    radio.setAutoAck(true);
    radio.setCRCLength(RF24_CRC_16);
    radio.setDataRate(RF24_250KBPS);
    radio.setRetries(15, 15);
    radio.setPayloadSize(sizeof(CmdPacket));
    radio.stopListening();
    bool ok = radio.write(&pkt, sizeof(pkt));
    radio.startListening();
    if (!ok) Serial.println("NRF send fail");

    radio.setAutoAck(false);
    radio.setRetries(0, 0);
    radio.setPayloadSize(32);
}

// ─── Спектроанализатор ──────────────────────────
// Полный диапазон nRF24: каналы 0-125 (2.400-2.525 GHz). Раньше сканировались
// только каналы 0-79 (до 2.479 GHz) - верхняя четверть диапазона вообще не
// отображалась, при этом подписи осей утверждали "2.48G" на правом краю.
void nrf_spectrum() {
    constexpr int NUM_CH = 126;

    drawMainBorder();
    tft.setCursor(12, 30);
    tft.setTextColor(FGCOLOR);
    tft.print("Spectrum");

    if (!nrf24_begin()) { displayError("NRF24 not found!"); return; }
    radio.setAutoAck(false);
    radio.disableCRC();
    radio.setAddressWidth(2);
    radio.setDataRate(RF24_1MBPS);

    static uint8_t chData[NUM_CH] = {0};
    int topY = 44, bottomY = HEIGHT - 20, graphH = bottomY - topY;

    tft.drawLine(5, bottomY, WIDTH - 5, bottomY, FGCOLOR);
    tft.setTextSize(1);
    tft.setTextColor(FGCOLOR);
    tft.setCursor(2, bottomY + 2);          tft.print("2.400G");
    tft.setCursor(WIDTH/2 - 18, bottomY+2); tft.print("2.462G");
    tft.setCursor(WIDTH - 42, bottomY + 2); tft.print("2.525G");

    feedActivity();
    while (true) {
        checkScreenTimeout();

        if (checkEscPress() || checkPrevPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        tft.fillRect(5, topY, WIDTH - 10, graphH, BGCOLOR);
        for (int i = 0; i < NUM_CH; i++) {
            radio.setChannel(i);
            radio.startListening();
            delayMicroseconds(256);
            radio.stopListening();
            int rpd = radio.testRPD() ? 1 : 0;
            chData[i] = (chData[i] * 3 + rpd * 125) / 4;
            int lvl = chData[i];
            int x = 5 + i * (WIDTH - 10) / NUM_CH;
            // Плавный градиент по уровню активности вместо трёх жёстких порогов.
            uint16_t col = blend565(TFT_GREEN, TFT_RED, (uint8_t)constrain(lvl * 2, 0, 255));
            tft.drawFastVLine(x, bottomY - lvl, lvl, col);
        }

        drawComboProgressBar();
        delay(30);
    }
    nrf_end();
}

// ─── Информация ──────────────────────────────────
// Показывает реально применённые настройки (через applyJamRadioConfig() +
// чтение обратно с радио), а не захардкоженный текст, который раньше не
// менялся вне зависимости от того, что выбрано в Settings.
void nrf_info() {
    drawMainBorder();
    tft.setCursor(12, 30);
    tft.setTextColor(FGCOLOR);
    tft.print("NRF24 Info");

    bool ok = nrf24_begin();
    tft.setCursor(12, 50);
    tft.print("Status: ");
    tft.setTextColor(ok ? TFT_GREEN : TFT_RED, BGCOLOR);
    tft.print(ok ? "OK" : "Fail");

    if (ok) {
        applyJamRadioConfig();
        uint8_t livePa      = radio.getPALevel();
        rf24_datarate_e liveDr = radio.getDataRate();

        tft.setTextColor(FGCOLOR, BGCOLOR);
        tft.setCursor(12, 68);  tft.printf("PA level:  %s", kPaNames[livePa <= 3 ? livePa : 0]);
        tft.setCursor(12, 84);  tft.printf("Data rate: %s", kDataRateNames[liveDr]);
        tft.setCursor(12, 100); tft.printf("Strategy:  %s", kStrategyNames[jamConfig.strategy]);
        tft.setCursor(12, 116); tft.printf("Random hop: %s", jamConfig.randomHop ? "ON" : "OFF");
        nrf_end();
    } else {
        tft.setTextColor(FGCOLOR, BGCOLOR);
        tft.setCursor(12, 68); tft.print("Check wiring / power");
    }

    displayRedStripe("Press any key", TFT_WHITE, FGCOLOR);
    feedActivity();
    while (true) {
        checkScreenTimeout();
        if (checkEscPress() || checkPrevPress() || checkNextPress() || checkSelPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }
        drawComboProgressBar();
        delay(50);
    }
}

// ─── Настройки ───────────────────────────────────
void nrf_settings() {
    int idx = 0;
    bool edit = false, redraw = true;
    feedActivity();

    while (true) {
        checkScreenTimeout();

        bool prev = checkPrevPress();
        bool next = checkNextPress();
        bool sel  = checkSelPress();
        if ((prev || next || sel) && consumeWakePress()) continue;

        if (prev && !edit) { resetComboState(); break; }

        if (redraw) {
            drawMainBorder();
            tft.setCursor(12, 30);
            tft.setTextColor(FGCOLOR);
            tft.print("Settings");
            int y = 50;
            const char* items[] = {"PA Level", "Data Rate", "Strategy", "Rand Hop", "Back"};
            String vals[] = {
                kPaNames[jamConfig.paLevel],
                kDataRateNames[jamConfig.dataRate],
                kStrategyNames[jamConfig.strategy],
                jamConfig.randomHop ? "ON" : "OFF",
                ""
            };
            for (int i = 0; i < 5; i++) {
                tft.setCursor(12, y);
                if (i == idx) {
                    tft.fillRoundRect(8, y - 2, WIDTH - 16, 16, 4, edit ? TFT_GREEN : FGCOLOR);
                    tft.setTextColor(BGCOLOR, edit ? TFT_GREEN : FGCOLOR);
                } else {
                    tft.setTextColor(FGCOLOR, BGCOLOR);
                }
                tft.printf("%s: %s", items[i], vals[i].c_str());
                y += 20;
            }
            redraw = false;
        }

        if (next) {
            if (edit) {
                switch (idx) {
                    case 0: jamConfig.paLevel  = (jamConfig.paLevel  + 1) % 4; break;
                    case 1: jamConfig.dataRate = (jamConfig.dataRate + 1) % 3; break;
                    case 2: jamConfig.strategy = !jamConfig.strategy; break;
                    case 3: jamConfig.randomHop = !jamConfig.randomHop; break;
                }
            } else {
                idx = (idx + 1) % 5;
            }
            redraw = true;
        }

        if (prev && edit) {
            switch (idx) {
                case 0: jamConfig.paLevel  = (jamConfig.paLevel  + 3) % 4; break;
                case 1: jamConfig.dataRate = (jamConfig.dataRate + 2) % 3; break;
                case 2: jamConfig.strategy = !jamConfig.strategy; break;
                case 3: jamConfig.randomHop = !jamConfig.randomHop; break;
            }
            redraw = true;
        }

        if (sel) {
            if (idx == 4 && !edit) { resetComboState(); break; }
            edit = !edit;
            redraw = true;
        }

        drawComboProgressBar();
        delay(30);
    }
}

// ─── Меню ────────────────────────────────────────
void nrf24_menu() {
    options = {
        {"Smart Jam",   [=]() { nrf_smart_jammer(); }},
        {"Jammer",      [=]() { nrf_jammer(); }},
        {"CH Jammer",   [=]() { nrf_channel_jammer(); }},
        {"Spectrum",    [=]() { nrf_spectrum(); }},
        {"Info",        [=]() { nrf_info(); }},
        {"Settings",    [=]() { nrf_settings(); }},
        {"Main Menu",   [=]() { backToMenu(); }}
    };
    delay(200);
    loopOptions(options, false, true, "NRF24");
}
