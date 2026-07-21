#include "dht_sensor.h"
#include "game.h"
#include "ble_scan.h"
#include "ble_spam.h"
#include "screensaver.h"
#include "lan_scan.h"
#include "notes.h"
#include "ibeacon.h"
#include "fs_manager.h"
#include "morse.h"
#include <EEPROM.h>
#include "globals.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"
#include "wifi_common.h"
#include "wifi_atks.h"
#include "nrf24.h"

static int  menuIndex = 0;
static bool redraw    = true;

static constexpr int kMainMenuCount = 7;

// ---------------------------------------------------------------------------
// Secret code: Next,Next,Prev,Prev,Next,Prev on the main menu. Only tracks
// Prev/Next (not Sel), so entering it never collides with Sel's normal
// "open this tab" action - the tab-switching that happens as a side effect
// of entering the code is expected, same as a game's cheat-code entry.
// ---------------------------------------------------------------------------
namespace {
    constexpr char kSecretCode[] = "NNPPNP";
    constexpr int  kSecretLen    = sizeof(kSecretCode) - 1;
    char secretHistory[kSecretLen] = {0};
}

static void easterEgg() {
    randomSeed(micros());
    tft.fillScreen(TFT_BLACK);
    for (int i = 0; i < 24; i++) {
        tft.setTextColor(blend565(TFT_BLACK, TFT_GREEN, (uint8_t)random(100, 255)), TFT_BLACK);
        tft.setCursor(random(WIDTH - 8), random(HEIGHT - 8));
        tft.print((char)('0' + random(10)));
        delay(18);
    }
    delay(300);

    tft.fillScreen(TFT_BLACK);
    tft.setTextSize(FP);
    tft.setTextColor(TFT_GREEN, TFT_BLACK);
    tft.drawCentreString("CHEAT CODE ACCEPTED", WIDTH / 2, 50, SMOOTH_FONT);
    tft.drawCentreString("You found the secret!", WIDTH / 2, 64, SMOOTH_FONT);
    delay(2000);

    tft.fillScreen(BGCOLOR);
    redraw = true;
}

static void recordSecretInput(char c) {
    memmove(secretHistory, secretHistory + 1, kSecretLen - 1);
    secretHistory[kSecretLen - 1] = c;
    if (memcmp(secretHistory, kSecretCode, kSecretLen) == 0) {
        memset(secretHistory, 0, sizeof(secretHistory));
        easterEgg();
    }
}

static void waitForRelease(int pin) {
    while (digitalRead(pin) == LOW) delay(5);
}

// ---------------------------------------------------------------------------
// System Info: live-updating status screen (RAM/Flash/Battery gauges, ticking
// uptime, WiFi state, chip identity). Previously this drew a static snapshot
// as a stack of tft.println() rows at fixed y-coordinates going up to y=138 -
// past the bottom of the 128px-tall panel, so the WiFi/IP line was never
// actually visible on real hardware. Rebuilt to fit the real 128x128 frame,
// refresh live (like the Clock/DHT screens), and respect the screen timeout.
// ---------------------------------------------------------------------------
namespace {
    constexpr int SYS_SPRITE_Y = 26;
    constexpr int SYS_SPRITE_H = 128 - SYS_SPRITE_Y;
}

// Small horizontal gauge shared by the RAM/Flash/Battery rows below. Kept
// local to this screen (nowhere else needs a linear bar - the DHT screen
// uses circular arc gauges instead).
static void drawInfoBar(TFT_eSprite &spr, int x, int y, int w, int h, float pct, uint16_t color) {
    spr.drawRoundRect(x, y, w, h, h / 2, blend565(BGCOLOR, FGCOLOR, 60));
    int fillW = (int)((w - 4) * constrain(pct, 0.0f, 1.0f));
    if (fillW > 0) spr.fillRoundRect(x + 2, y + 2, fillW, h - 4, (h - 4) / 2, color);
}

void showSystemInfo() {
    drawMainBorder();

    TFT_eSprite spr = TFT_eSprite(&tft);
    spr.setColorDepth(16);
    bool hasSprite = spr.createSprite(WIDTH, SYS_SPRITE_H) != nullptr;

    feedActivity();
    uint32_t lastDraw = 0;

    while (true) {
        checkScreenTimeout();

        uint32_t now = millis();
        if (hasSprite && now - lastDraw >= 500) {
            lastDraw = now;
            spr.fillSprite(BGCOLOR);
            spr.setTextSize(FP);

            spr.setTextColor(FGCOLOR, BGCOLOR);
            spr.setCursor(0, 0);
            spr.print("Kurs v" KURS_VERSION);

            uint32_t totalRAM = ESP.getHeapSize();
            uint32_t freeRAM  = ESP.getFreeHeap();
            float ramUsedPct  = 1.0f - (float)freeRAM / totalRAM;
            spr.setCursor(0, 12);
            spr.printf("RAM   %lu/%lu KB", (unsigned long)(freeRAM / 1024), (unsigned long)(totalRAM / 1024));
            drawInfoBar(spr, 0, 21, WIDTH, 6, ramUsedPct, blend565(TFT_GREEN, TFT_RED, (uint8_t)(ramUsedPct * 255)));

            uint32_t sketchSize  = ESP.getSketchSize();
            uint32_t totalFlash  = ESP.getFlashChipSize();
            float flashUsedPct   = (float)sketchSize / totalFlash;
            spr.setCursor(0, 30);
            spr.printf("Flash %lu/%lu KB", (unsigned long)(sketchSize / 1024), (unsigned long)(totalFlash / 1024));
            drawInfoBar(spr, 0, 39, WIDTH, 6, flashUsedPct, blend565(TFT_GREEN, TFT_RED, (uint8_t)(flashUsedPct * 255)));

            int bat = getBattery();
            spr.setCursor(0, 48);
            spr.printf("Batt  %d%%", bat);
            drawInfoBar(spr, 0, 57, WIDTH, 6, bat / 100.0f, blend565(TFT_RED, TFT_GREEN, (uint8_t)(bat * 2.55f)));

            unsigned long uptime = millis() / 1000;
            char timebuf[9];
            snprintf(timebuf, sizeof(timebuf), "%02lu:%02lu:%02lu",
                    uptime / 3600, (uptime % 3600) / 60, uptime % 60);
            spr.setCursor(0, 68);
            spr.printf("CPU %dMHz  Up %s", getCpuFrequencyMhz(), timebuf);

            spr.setCursor(0, 80);
            if (wifiConnected) {
                spr.print(truncateText("WiFi " + WiFi.SSID() + " " + String(WiFi.RSSI()) + "dBm", 21));
            } else {
                spr.print("WiFi: disconnected");
            }

            spr.setCursor(0, 92);
            spr.printf("%s rev%d", ESP.getChipModel(), ESP.getChipRevision());

            spr.pushSprite(0, SYS_SPRITE_Y);
        }

        drawComboProgressBar();

        if (checkEscPress() || checkPrevPress() || checkNextPress() || checkSelPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        delay(10);
    }

    if (hasSprite) spr.deleteSprite();
}

// ---------------------------------------------------------------------------
// Flashlight - full-white, max-brightness screen. Deliberately does NOT call
// checkScreenTimeout() here: the whole point is the light staying on even
// while you're not pressing anything, so the usual idle-dim behavior would
// defeat the feature.
// ---------------------------------------------------------------------------
static void flashlightMode() {
    setBrightness(100, false); // not saved - just a temporary max for the light
    tft.fillScreen(TFT_WHITE);

    feedActivity();
    while (true) {
        if (checkEscPress() || checkPrevPress() || checkNextPress() || checkSelPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }
        delay(30);
    }

    getBrightness(); // restore whatever level was actually saved
    tft.fillScreen(BGCOLOR);
}

// ---------------------------------------------------------------------------
// Password generator - Prev/Next adjusts length (8-24, re-rolls immediately),
// Sel re-rolls at the current length. Nothing persisted; purely a one-off
// "I need a strong password right now" tool.
// ---------------------------------------------------------------------------
static void passwordGenMenu() {
    static const char charset[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!@#$%^&*?";
    int length = 12;
    randomSeed(micros());
    String pass;

    auto regen = [&]() {
        pass = "";
        for (int i = 0; i < length; i++) pass += charset[random(sizeof(charset) - 1)];
    };
    regen();

    drawMainBorder();
    feedActivity();
    bool redraw = true;

    while (true) {
        checkScreenTimeout();

        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        bool prev = checkPrevPress();
        bool next = checkNextPress();
        bool sel  = checkSelPress();
        if ((prev || next || sel) && consumeWakePress()) continue;

        if (prev) { length = (length <= 8) ? 8 : length - 1; regen(); redraw = true; }
        if (next) { length = (length >= 24) ? 24 : length + 1; regen(); redraw = true; }
        if (sel)  { regen(); redraw = true; }

        if (redraw) {
            tft.fillRect(6, 26, WIDTH - 12, HEIGHT - 32, BGCOLOR);
            tft.setTextSize(FP);
            tft.setTextColor(FGCOLOR, BGCOLOR);
            tft.drawCentreString("Password (" + String(length) + ")", WIDTH / 2, 34, SMOOTH_FONT);

            const int perLine = 12;
            for (int i = 0; i * perLine < (int)pass.length(); i++) {
                tft.drawCentreString(pass.substring(i * perLine, min((int)pass.length(), (i + 1) * perLine)),
                                     WIDTH / 2, 54 + i * 12, SMOOTH_FONT);
            }

            tft.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
            tft.drawCentreString("Prev/Next: length", WIDTH / 2, 100, SMOOTH_FONT);
            tft.drawCentreString("Sel: reroll", WIDTH / 2, 112, SMOOTH_FONT);
            redraw = false;
        }

        drawComboProgressBar();
        delay(20);
    }
}

// ---------------------------------------------------------------------------
// About screen.
// ---------------------------------------------------------------------------
static void aboutScreen() {
    drawMainBorder();

    tft.setTextSize(FG);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.drawCentreString("KURS", WIDTH / 2, 34, SMOOTH_FONT);

    tft.setTextSize(FP);
    tft.drawCentreString("v" KURS_VERSION, WIDTH / 2, 54, SMOOTH_FONT);

    tft.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
    tft.drawCentreString(String(ESP.getChipModel()) + " @ " + String(getCpuFrequencyMhz()) + "MHz",
                         WIDTH / 2, 72, SMOOTH_FONT);

    unsigned long uptime = millis() / 1000;
    char buf[16];
    snprintf(buf, sizeof(buf), "Up %02lu:%02lu:%02lu", uptime / 3600, (uptime % 3600) / 60, uptime % 60);
    tft.drawCentreString(buf, WIDTH / 2, 84, SMOOTH_FONT);

    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.drawCentreString("WiFi + BLE + NRF24", WIDTH / 2, 100, SMOOTH_FONT);
    tft.drawCentreString("multi-tool", WIDTH / 2, 112, SMOOTH_FONT);

    feedActivity();
    while (true) {
        checkScreenTimeout();
        if (checkEscPress() || checkPrevPress() || checkNextPress() || checkSelPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }
        drawComboProgressBar();
        delay(30);
    }
}

// ---------------------------------------------------------------------------
// Countdown timer - Prev/Next adjust minutes before starting, Sel starts/
// pauses, held Esc/Prev-combo exits. Flashes the screen when it hits zero.
// ---------------------------------------------------------------------------
static void timerUtility() {
    int minutes = 5;
    bool running = false;
    uint32_t targetMs = 0, remainingMs = 0;
    bool hasRemaining = false; // true while remainingMs holds a valid paused countdown to resume
    bool finished = false;
    bool redraw = true;

    drawMainBorder();
    feedActivity();

    while (true) {
        checkScreenTimeout();

        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        bool prev = checkPrevPress();
        bool next = checkNextPress();
        bool sel  = checkSelPress();
        if ((prev || next || sel) && consumeWakePress()) continue;

        if (!running && !finished) {
            if (prev) { minutes = (minutes <= 1) ? 1 : minutes - 1; hasRemaining = false; redraw = true; }
            if (next) { minutes = (minutes >= 99) ? 99 : minutes + 1; hasRemaining = false; redraw = true; }
        }
        if (sel) {
            if (finished) {
                finished = false;
                hasRemaining = false;
                redraw = true;
            } else if (!running) {
                running = true;
                targetMs = millis() + (hasRemaining ? remainingMs : (uint32_t)minutes * 60000UL);
                redraw = true;
            } else {
                running = false; // pause
                remainingMs = targetMs - millis();
                hasRemaining = true;
                redraw = true;
            }
        }
        if (prev && running) { // Prev while running = cancel back to editable state
            running = false;
            hasRemaining = false;
            minutes = 5;
            redraw = true;
        }

        if (running && (int32_t)(targetMs - millis()) <= 0) {
            running = false;
            finished = true;
            redraw = true;
        }

        if (running || finished || redraw) {
            uint32_t leftMs = finished ? 0 : (running ? (targetMs - millis()) : remainingMs);
            int totalSec = (int)(leftMs / 1000);

            tft.fillRect(0, 26, WIDTH, HEIGHT - 26, BGCOLOR);
            tft.setTextSize(FG);
            tft.setTextColor(finished ? TFT_RED : FGCOLOR, BGCOLOR);

            if (finished) {
                uint8_t flash = (uint8_t)(255 * (0.5 + 0.5 * sin(millis() / 120.0)));
                tft.setTextColor(blend565(BGCOLOR, TFT_RED, 100 + flash / 2), BGCOLOR);
                tft.drawCentreString("TIME'S UP!", WIDTH / 2, 50, SMOOTH_FONT);
            } else {
                char buf[8];
                snprintf(buf, sizeof(buf), "%02d:%02d", totalSec / 60, totalSec % 60);
                tft.drawCentreString(buf, WIDTH / 2, 50, SMOOTH_FONT);
            }

            tft.setTextSize(FP);
            tft.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
            if (finished)      tft.drawCentreString("Sel: dismiss", WIDTH / 2, 90, SMOOTH_FONT);
            else if (running)  tft.drawCentreString("Sel: pause  Prev: cancel", WIDTH / 2, 90, SMOOTH_FONT);
            else               tft.drawCentreString("Prev/Next: minutes  Sel: start", WIDTH / 2, 90, SMOOTH_FONT);

            redraw = false;
        }

        drawComboProgressBar();
        delay(finished ? 40 : 100);
    }
}

// ---------------------------------------------------------------------------
// Quick Launcher - hold Sel on the main menu (not inside any submenu) to jump
// straight to a handful of frequently-used actions.
// ---------------------------------------------------------------------------
static void quickLauncher() {
    options = {
        {"Connect WiFi", [=]() { wifiConnectMenu(); }},
        {"BLE Scanner",  [=]() { bleScannerRun(); }},
        {"System Info",  [=]() { showSystemInfo(); }},
        {"Flashlight",   [=]() { flashlightMode(); }},
        {"Cancel",       [=]() { backToMenu(); }},
    };
    delay(200);
    loopOptions(options, false, true, "Quick");
}

void setup() {
    Serial.begin(115200);

    pinMode(UP_BTN, INPUT_PULLUP);
    pinMode(DW_BTN, INPUT_PULLUP);
    pinMode(SEL_BTN, INPUT_PULLUP);

    pinMode(BACKLIGHT_PIN, OUTPUT);
    digitalWrite(BACKLIGHT_PIN, HIGH);

    tft.init();
    tft.setRotation(0);

    EEPROM.begin(EEPROMSIZE);
    uint8_t themeIdx = EEPROM.read(EEPROM_THEME_ADDR);
    uint8_t lastTab  = EEPROM.read(EEPROM_LAST_TAB_ADDR);
    EEPROM.end();
    setTheme(themeIdx);
    if (lastTab < kMainMenuCount) menuIndex = lastTab; // 0xFF (never saved) falls through to 0

    getAnimationsSetting(); // must run before bootAnimation() so it can honor the toggle
    bootAnimation();

    initFS();
    initDHT();
    getBrightness();
    getScreenTimeout();   // load idle-timeout setting + seed the activity timer
    delay(500);
}

void loop() {
    // Single owner of screen power: fades the backlight off after the idle
    // timeout (see settings.cpp). Runs on the main menu; submenus enforce it
    // from inside their own loops via loopOptions()/runClockLoop().
    checkScreenTimeout();

    // Rate-limited (once every 5 min while it stays low) so it nags rather
    // than spams. Only actually checked while sitting at the main menu, since
    // that's the only place loop() runs - submenus block here until they exit.
    static uint32_t lastBatteryWarnMs = 0;
    if (millis() - lastBatteryWarnMs > 300000UL) {
        lastBatteryWarnMs = millis();
        int bat = getBattery();
        if (bat > 0 && bat < 15) {
            displayRedStripe("Low battery: " + String(bat) + "%", TFT_WHITE, TFT_RED);
            delay(1500);
            redraw = true;
        }
    }

    if (returnToMenu) {
        returnToMenu = false;
        redraw = true;
        tft.fillScreen(BGCOLOR);
    }

    if (redraw) {
        drawMainMenu(menuIndex);
        redraw = false;
    }

    if (checkSelHold()) {
        quickLauncher();
        redraw = true;
        return;
    }

    // consumeWakePress(): if the screen was asleep, the first press just fades
    // it back on and is swallowed instead of navigating.
    if (checkPrevPress()) {
        if (consumeWakePress()) return;
        int oldIndex = menuIndex;
        menuIndex = (menuIndex == 0) ? kMainMenuCount - 1 : menuIndex - 1;
        slideMainMenu(oldIndex, menuIndex);
        recordSecretInput('P');
    }
    if (checkNextPress()) {
        if (consumeWakePress()) return;
        int oldIndex = menuIndex;
        menuIndex = (menuIndex + 1) % kMainMenuCount;
        slideMainMenu(oldIndex, menuIndex);
        recordSecretInput('N');
    }

    if (checkSelPress()) {
        if (consumeWakePress()) return;
        waitForRelease(SEL_BTN);

        EEPROM.begin(EEPROMSIZE);
        EEPROM.write(EEPROM_LAST_TAB_ADDR, (uint8_t)menuIndex);
        EEPROM.commit();
        EEPROM.end();

        options.clear();

        switch (menuIndex) {
            case 0:   // WiFi
                options = {
                    {"Connect Wifi", [=]() { wifiConnectMenu(); }},
                    {"Disconnect",   [=]() { wifiDisconnect(); }},
                    {"Net Info",     [=]() { wifiNetInfoMenu(); }},
                    {"Fox Hunt",     [=]() { wifiFoxHuntMenu(); }},
                    {"LAN Scan",     [=]() { lanScanMenu(); }},
                    {"WiFi Atks",    [=]() { wifi_atk_menu(); }},
                    {"Main Menu",    [=]() { backToMenu(); }},
                };
                break;

            case 1:   // BLE
                options = {
                    {"Find Device", [=]() { findDeviceMenu(); }},
                    {"BLE Scanner", [=]() { bleScannerRun(); }},
                    {"BLE Hunter",  [=]() { bleHunterRun(); }},
                    {"BLE Spam",    [=]() { bleSpamMenu(); }},
                    {"iBeacon",     [=]() { ibeaconMenu(); }},
                    {"Main Menu",   [=]() { backToMenu(); }},
                };
                break;

            case 2:   // Game
                gameMenu();
                break;

            case 3:   // Others
                options = {
                    {"DHT22",       [=]() { showDHT(); }},
                    {"Matrix Rain", [=]() { matrixRainScreensaver(); }},
                    {"Flashlight",  [=]() { flashlightMode(); }},
                    {"Timer",       [=]() { timerUtility(); }},
                    {"Notes",       [=]() { notesMenu(); }},
                    {"Files",       [=]() { fileManagerMenu(); }},
                    {"Morse",       [=]() { morseFlasherMenu(); }},
                    {"Password Gen",[=]() { passwordGenMenu(); }},
                    {"Main Menu",   [=]() { backToMenu(); }},
                };
                break;

            case 4:   // Config
                options = {
                    {"Brightness",     [=]() { setBrightnessMenu(); }},
                    {"Theme",          [=]() { setThemeMenu(); }},
                    {"Clock",          [=]() { setClock(); }},
                    {"Screen Timeout", [=]() { setScreenTimeoutMenu(); }},
                    {"Orientation",    [=]() { gsetRotation(true); }},
                    {"Animations",     [=]() { setAnimationsMenu(); }},
                    {"About",          [=]() { aboutScreen(); }},
                    {"Restart",        [=]() { ESP.restart(); }},
                    {"Main Menu",      [=]() { backToMenu(); }},
                };
                break;

            case 5:   // NRF
                options = {
                    {"NRF24",     [=]() { nrf24_menu(); }},
                    {"Main Menu", [=]() { backToMenu(); }},
                };
                break;

            case 6:   // System
                showSystemInfo();
                break;
        }

        // Game and System each run their own dedicated screen (with its own
        // options/loopOptions or live-redraw loop) instead of the shared
        // options list built above, so they're excluded here.
        if (menuIndex != 2 && menuIndex != 6) loopOptions(options, false, true, "Menu");
        redraw = true;
    }
}