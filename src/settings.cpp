#include "globals.h"
#include "settings.h"
#include "display.h"
#include "mykeyboard.h"
#include <EEPROM.h>
#include <cstdio>
#include <cstring>
#include <time.h>

#define MINBRIGHT 25

// ---------------------------------------------------------------------------
// Brightness
// ---------------------------------------------------------------------------

// Last brightness percent (0-100) actually applied. Used by wakeScreen() to
// restore the correct level after an auto screen-off, without touching EEPROM.
static int currentBrightness = 100;

// Maps a brightness percentage (0-100) to a raw PWM duty on the backlight pin.
// Single source of truth for the backlight curve so setBrightness(), the fade
// helper and wakeScreen() all agree on what "50%" physically means.
static int brightnessToDuty(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return MINBRIGHT + (int)round((255 - MINBRIGHT) * pct / 100.0);
}

// Smoothly ramps the backlight PWM from one duty to another. Blocking, but only
// ever runs for a couple hundred ms on sleep/wake, so it doesn't interfere with
// normal interaction. Using PWM (analogWrite) the whole way is what makes the
// fade possible - the old code hard-switched the pin with digitalWrite, which
// also silently stopped working once analogWrite() had bound LEDC to the pin.
static void fadeBacklight(int fromDuty, int toDuty, uint16_t durationMs) {
    const int steps = 24;
    if (fromDuty == toDuty) {
        analogWrite(BACKLIGHT_PIN, toDuty);
        return;
    }
    for (int i = 0; i <= steps; i++) {
        int d = fromDuty + (toDuty - fromDuty) * i / steps;
        analogWrite(BACKLIGHT_PIN, d);
        delay(durationMs / steps);
    }
    analogWrite(BACKLIGHT_PIN, toDuty);
}

void setBrightness(int bright, bool save) {
    if (bright > 100) bright = 100;
    if (bright < 0) bright = 0;
    currentBrightness = bright;

    analogWrite(BACKLIGHT_PIN, brightnessToDuty(bright));

    if (save) {
        EEPROM.begin(EEPROMSIZE);
        EEPROM.write(EEPROM_BRIGHTNESS_ADDR, bright);
        EEPROM.commit();
        EEPROM.end();
    }
}

// Loads the saved brightness (if any) and applies it to the backlight pin.
// Note: a stored value of 0 is treated as "never configured" rather than
// "0% brightness" (see setBrightnessMenu's "0%" option, which stores 1 to
// avoid this ambiguity) and falls back to full brightness.
void getBrightness() {
    EEPROM.begin(EEPROMSIZE);
    int bright = EEPROM.read(EEPROM_BRIGHTNESS_ADDR);
    EEPROM.end();

    if (bright > 100 || bright == 0) bright = 100;
    setBrightness(bright, false); // reuse the single source of truth for the bl curve
}

// ---------------------------------------------------------------------------
// Rotation
// ---------------------------------------------------------------------------

// set == false: load and apply the saved rotation (used at startup).
// set == true : advance to the next rotation, persist it, and apply it.
int gsetRotation(bool set) {
    EEPROM.begin(EEPROMSIZE);
    int curRot = EEPROM.read(EEPROM_ROTATION_ADDR);
    if (curRot > 3) curRot = ROTATION;

    if (set) {
        curRot = (curRot + 1) % 4;
        EEPROM.write(EEPROM_ROTATION_ADDR, curRot);
        EEPROM.commit();
    }
    EEPROM.end();

    rotation = curRot;
    tft.setRotation(rotation);

    if (set) returnToMenu = true; // only force a redraw when it actually changed
    return rotation;
}

// ---------------------------------------------------------------------------
// Screen auto-off (idle timeout)
// ---------------------------------------------------------------------------
// This is the part that was missing before: setScreenTimeoutMenu() saved a
// value to EEPROM, but nothing ever loaded it back at boot, and nothing ever
// *acted* on it. The functions below do both.

static unsigned long lastActivityMs = 0;
static bool screenAsleep = false;

// Loads the saved screen-timeout setting at startup. Mirrors getBrightness()/
// gsetRotation() so every persisted setting has a matching "load at boot"
// counterpart. Call this once from setup(), next to getBrightness().
void getScreenTimeout() {
    EEPROM.begin(EEPROMSIZE);
    int t = EEPROM.read(EEPROM_SCREEN_TIMEOUT_ADDR);
    EEPROM.end();

    // A fresh/unwritten EEPROM cell typically reads back as 0xFF (255), and
    // anything absurdly large is obviously not a real setting either -
    // treat both as "never configured" and default to the feature being off.
    if (t < 0 || t > 240) t = 0;
    screenTimeout = t;
    lastActivityMs = millis();
}

// Resets the idle timer WITHOUT waking the screen. Called from the low-level
// button debounce so that any input anywhere (even screens that don't manage
// the timeout themselves, like the on-screen keyboard) keeps the idle timer
// fresh. It must NOT wake the screen: waking is decided explicitly by the input
// loops via consumeWakePress(), so the first press after sleep is consumed as a
// wake instead of being acted on.
void noteActivity() {
    lastActivityMs = millis();
}

// Call whenever user input is detected (a button press, entering a menu...).
// Resets the idle timer and wakes the screen if it was asleep.
void feedActivity() {
    lastActivityMs = millis();
    if (screenAsleep) wakeScreen();
}

// Fades the backlight back up to the last brightness the user actually chose.
// The framebuffer was never cleared while "asleep" (only the backlight was
// faded down), so nothing needs to be redrawn.
void wakeScreen() {
    if (!screenAsleep) return;
    screenAsleep = false;
    fadeBacklight(0, brightnessToDuty(currentBrightness), 200); // smooth fade in
}

bool isScreenAsleep() { return screenAsleep; }

// Call this frequently (every menu loop iteration and from runClockLoop()).
// Fades the backlight down to off once `screenTimeout` seconds have passed with
// no activity. screenTimeout == 0 means "never" (the "Off" menu option).
void checkScreenTimeout() {
    if (screenTimeout <= 0 || screenAsleep) return;
    if (millis() - lastActivityMs >= (unsigned long)screenTimeout * 1000UL) {
        screenAsleep = true;
        fadeBacklight(brightnessToDuty(currentBrightness), 0, 450); // smooth fade out
    }
}

// Helper for input loops: call this right after detecting ANY key press.
// Returns true if the screen was asleep (and this press was consumed just to
// wake it up) - in that case the caller should ignore the press instead of
// treating it as navigation/selection.
bool consumeWakePress() {
    bool wasAsleep = screenAsleep;
    feedActivity();
    return wasAsleep;
}

// ---------------------------------------------------------------------------
// Clock (software clock driven by millis(); no RTC chip assumed)
// ---------------------------------------------------------------------------

static int clkHour = 0, clkMinute = 0, clkSecond = 0;
static unsigned long clkLastTickMs = 0;

static void refreshTimeStr() {
    char buf[6];
    snprintf(buf, sizeof(buf), "%02d:%02d", clkHour, clkMinute);
    strncpy(timeStr, buf, 5);
    timeStr[5] = '\0';
}

// Low-level setter: apply a struct tm (e.g. from NTP) and refresh timeStr.
void updateTimeStr(struct tm timeInfo) {
    clkHour       = timeInfo.tm_hour;
    clkMinute     = timeInfo.tm_min;
    clkSecond     = timeInfo.tm_sec;
    clkLastTickMs = millis();
    clock_set     = true;
    refreshTimeStr();
}

// Convenience setter for the manual "Set Time" menu.
void setClockTime(int h, int m) {
    struct tm t = {};
    t.tm_hour = ((h % 24) + 24) % 24;
    t.tm_min  = ((m % 60) + 60) % 60;
    t.tm_sec  = 0;
    updateTimeStr(t);
}

void getClockTime(int &h, int &m, int &s) {
    h = clkHour;
    m = clkMinute;
    s = clkSecond;
}

// Advances the software clock based on elapsed real time and enforces the
// screen timeout. Call this once per pass of your main loop() so both keep
// working even when no menu/clock screen is open. (Menus also call
// checkScreenTimeout() directly, since their own while-loops block the main
// loop() while they're open.)
void runClockLoop() {
    if (clock_set) {
        unsigned long now = millis();
        while (now - clkLastTickMs >= 1000UL) {
            clkLastTickMs += 1000UL;
            if (++clkSecond >= 60) {
                clkSecond = 0;
                if (++clkMinute >= 60) {
                    clkMinute = 0;
                    clkHour = (clkHour + 1) % 24;
                }
                refreshTimeStr();
            }
        }
    }
    checkScreenTimeout();
}

// Interactive HH:MM editor. Prev/Next adjust the highlighted field, Sel
// confirms it and moves on (or saves, on the minute field), Esc cancels.
void setClockTimeMenu() {
    int h, m, s;
    getClockTime(h, m, s);
    int field = 0; // 0 = hour, 1 = minute
    bool redraw = true;
    delay(200);
    feedActivity();

    while (true) {
        if (redraw) {
            drawSetTime(h, m, field);
            redraw = false;
        }

        checkScreenTimeout();

        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            backToMenu();
            return;
        }
        if (checkPrevPress()) {
            if (consumeWakePress()) continue;
            if (field == 0) h = (h == 0) ? 23 : h - 1;
            else            m = (m == 0) ? 59 : m - 1;
            redraw = true;
        }
        if (checkNextPress()) {
            if (consumeWakePress()) continue;
            if (field == 0) h = (h + 1) % 24;
            else            m = (m + 1) % 60;
            redraw = true;
        }
        if (checkSelPress()) {
            if (consumeWakePress()) continue;
            if (field == 0) {
                field = 1;
                redraw = true;
            } else {
                setClockTime(h, m);
                backToMenu();
                return;
            }
        }
        delay(10);
    }
}

// Best-effort NTP sync. Only attempts it if WiFi is already connected
// elsewhere in the firmware - this function doesn't manage the WiFi
// connection itself.
void syncClockFromWifi() {
    if (!wifiConnected) {
        displayError("WiFi not connected");
        delay(1200);
        backToMenu();
        return;
    }

    displayError("Syncing...");
    // TODO: set this to your timezone's UTC offset in seconds (and DST
    // offset) - currently configured for UTC.
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");

    struct tm timeInfo;
    if (getLocalTime(&timeInfo, 5000)) {
        updateTimeStr(timeInfo);
        displayError("Time synced!");
    } else {
        displayError("Sync failed");
    }
    delay(1200);
    backToMenu();
}

void setClock() {
    options = {
        {"Show Clock",  [=]() { drawClock(); }},
        {"Set Time",    [=]() { setClockTimeMenu(); }},
        {"Sync (WiFi)", [=]() { syncClockFromWifi(); }},
        {"Main Menu",   [=]() { backToMenu(); }},
    };
    delay(200);
    loopOptions(options, false, true, "Clock");
}

// ---------------------------------------------------------------------------
// Other menus
// ---------------------------------------------------------------------------

static void saveScreenTimeout(int seconds) {
    screenTimeout = seconds;
    EEPROM.begin(EEPROMSIZE);
    EEPROM.write(EEPROM_SCREEN_TIMEOUT_ADDR, seconds);
    EEPROM.commit();
    EEPROM.end();
    feedActivity(); // changing the setting counts as activity too
    backToMenu();
}

void setScreenTimeoutMenu() {
    options = {
        {"Off",       [=]() { saveScreenTimeout(0); }},
        {"15 sec",    [=]() { saveScreenTimeout(15); }},
        {"30 sec",    [=]() { saveScreenTimeout(30); }},
        {"1 min",     [=]() { saveScreenTimeout(60); }},
        {"4 min",     [=]() { saveScreenTimeout(240); }},
        {"Main Menu", [=]() { backToMenu(); }},
    };
    delay(200);
    loopOptions(options, false, true, "Screen Timeout");
}

// ---------------------------------------------------------------------------
// Menu-slide / boot-animation toggle
// ---------------------------------------------------------------------------

void getAnimationsSetting() {
    EEPROM.begin(EEPROMSIZE);
    uint8_t v = EEPROM.read(EEPROM_ANIMATIONS_ADDR);
    EEPROM.end();
    // 2 = explicitly turned off. Everything else - including an unconfigured
    // cell, which (unlike a truly untouched flash byte's usual 0xFF) can read
    // back as a plain 0 depending on how this EEPROM partition was last
    // initialized - defaults to on. Using 0 itself as the "off" sentinel was
    // the bug: on a cell that had never been written, that made the fancy
    // boot animation silently default to the plain static screen instead of
    // actually defaulting on, with no menu visit ever having turned it off.
    animationsEnabled = (v != 2);
}

static void saveAnimations(bool on) {
    animationsEnabled = on;
    EEPROM.begin(EEPROMSIZE);
    EEPROM.write(EEPROM_ANIMATIONS_ADDR, on ? 1 : 2);
    EEPROM.commit();
    EEPROM.end();
    backToMenu();
}

void setAnimationsMenu() {
    options = {
        {"On",        [=]() { saveAnimations(true); }},
        {"Off",       [=]() { saveAnimations(false); }},
        {"Main Menu", [=]() { backToMenu(); }},
    };
    delay(200);
    loopOptions(options, false, true, "Animations");
}

void setBrightnessMenu() {
    options = {
        {"100%", [=]() { setBrightness(100, true); backToMenu(); }},
        {"75%",  [=]() { setBrightness(75, true); backToMenu(); }},
        {"50%",  [=]() { setBrightness(50, true); backToMenu(); }},
        {"25%",  [=]() { setBrightness(25, true); backToMenu(); }},
        {"0%",   [=]() { setBrightness(1, true); backToMenu(); }}, // 1, not 0: see getBrightness() note
        {"Main Menu", [=]() { backToMenu(); }},
    };
    delay(200);
    loopOptions(options, true);
}

void setThemeMenu() {
    options = {
        {"Purple", [=]() { setTheme(THEME_PURPLE); }},
        {"Red",    [=]() { setTheme(THEME_RED); }},
        {"Blue",   [=]() { setTheme(THEME_BLUE); }},
        {"Green",  [=]() { setTheme(THEME_GREEN); }},
        {"Yellow", [=]() { setTheme(THEME_YELLOW); }},
        {"Cyan",   [=]() { setTheme(THEME_CYAN); }},
        {"Orange", [=]() { setTheme(THEME_ORANGE); }},
        {"Pink",   [=]() { setTheme(THEME_PINK); }},
        {"White",  [=]() { setTheme(THEME_WHITE); }},
        {"Custom...", [=]() { setCustomThemeMenu(); }},
        {"Main Menu", [=]() { backToMenu(); }},
    };
    loopOptions(options, false, true, "Theme");
    // No trailing returnToMenu = true here: every branch above already
    // triggers a redraw via setTheme()/setCustomThemeColor() or backToMenu().
}

// ---------------------------------------------------------------------------
// Custom theme: a live hue wheel instead of a fixed swatch list.
// ---------------------------------------------------------------------------

// h: 0-360 (wraps), s/v: 0-1. Standard HSV->RGB, quantized to RGB565.
static uint16_t hsvToRgb565(float h, float s, float v) {
    float c = v * s;
    float x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f));
    float m = v - c;
    float r, g, b;
    if      (h < 60)  { r = c; g = x; b = 0; }
    else if (h < 120) { r = x; g = c; b = 0; }
    else if (h < 180) { r = 0; g = c; b = x; }
    else if (h < 240) { r = 0; g = x; b = c; }
    else if (h < 300) { r = x; g = 0; b = c; }
    else              { r = c; g = 0; b = x; }
    uint8_t R = (uint8_t)((r + m) * 31 + 0.5f);
    uint8_t G = (uint8_t)((g + m) * 63 + 0.5f);
    uint8_t B = (uint8_t)((b + m) * 31 + 0.5f);
    return (uint16_t)((R << 11) | (G << 5) | B);
}

// Next sweeps the hue live (with an on-screen preview swatch+border in the
// new color - the rest of the chrome stays in the OLD theme color until
// confirmed, so the picker itself doesn't flash colors while you're just
// browsing); Sel saves it as THEME_CUSTOM; Prev (or the usual UP+DOWN hold)
// cancels, since there's no list to back out one level from here.
void setCustomThemeMenu() {
    static float hue = 0.0f; // remembers the last-picked hue for this session
    bool redraw = true;
    bool cancel = false;
    feedActivity();

    while (true) {
        checkScreenTimeout();

        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            cancel = true;
            break;
        }

        bool prev = checkPrevPress();
        bool next = checkNextPress();
        bool sel  = checkSelPress();
        if ((prev || next || sel) && consumeWakePress()) continue;

        if (prev) { cancel = true; break; }
        if (sel) break;
        if (next) {
            hue = fmodf(hue + 12.0f, 360.0f);
            redraw = true;
        }

        if (redraw) {
            uint16_t preview = hsvToRgb565(hue, 1.0f, 1.0f);

            tft.fillScreen(BGCOLOR);
            tft.drawRoundRect(5, 5, WIDTH - 10, HEIGHT - 10, 5, preview);
            tft.fillRoundRect(20, 36, WIDTH - 40, 46, 8, preview);

            tft.setTextSize(FP);
            tft.setTextColor(FGCOLOR, BGCOLOR);
            tft.drawCentreString("Custom Color", WIDTH / 2, 16, SMOOTH_FONT);
            tft.drawCentreString("Next: cycle hue", WIDTH / 2, 92, SMOOTH_FONT);
            tft.drawCentreString("Sel: save  Prev: cancel", WIDTH / 2, 106, SMOOTH_FONT);
            redraw = false;
        }

        drawComboProgressBar();
        delay(30);
    }

    resetComboState();
    if (!cancel) setCustomThemeColor(hsvToRgb565(hue, 1.0f, 1.0f));
    else backToMenu();
}