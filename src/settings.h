#ifndef SETTINGS_H
#define SETTINGS_H
#include "globals.h"

// 256, not 128: the notes scratchpad (3 slots, see EEPROM_NOTE*_ADDR below)
// alone needs ~100 bytes, and the old 128-byte size had only ~10 bytes free
// after the WiFi password/theme/high-score fields already there. This is the
// single source of truth for the size - platformio.ini must NOT also define
// -D EEPROMSIZE, or the two can silently drift apart.
#define EEPROMSIZE 256
#define ROTATION 0

// ---------------------------------------------------------------------------
// EEPROM layout
// ---------------------------------------------------------------------------
// Keep every persisted setting's address listed here so future additions
// don't accidentally collide with an existing one.
// Note: EEPROM_THEME_ADDR (30) is defined in globals.h alongside the theme
// enum it belongs to.
#define EEPROM_ROTATION_ADDR       0
#define EEPROM_BRIGHTNESS_ADDR     2
#define EEPROM_SCREEN_TIMEOUT_ADDR 20
// Up to 63 chars + null terminator -> reserves addresses 40..103.
#define EEPROM_WIFI_PWD_ADDR       40
// 2 bytes (big-endian RGB565) - only meaningful when the saved theme index is
// THEME_CUSTOM (see globals.h). Reads as 0xFFFF on a never-configured EEPROM,
// which is harmlessly interpreted as white.
#define EEPROM_CUSTOM_COLOR_ADDR   106
// 2 bytes (big-endian uint16_t) - Snake's best score.
#define EEPROM_SNAKE_HIGHSCORE_ADDR 110
// 2 bytes (big-endian uint16_t) - Reflex's best score.
#define EEPROM_REFLEX_HIGHSCORE_ADDR 112
// 2 bytes (big-endian uint16_t) - Flappy's best score.
#define EEPROM_FLAPPY_HIGHSCORE_ADDR 114
// 2 bytes (big-endian uint16_t) - Pong's total match wins (Pong has no single
// "high score" - it's a match to 5 - so this is its equivalent bragging stat).
#define EEPROM_PONG_WINS_ADDR 116
// 2 bytes (big-endian uint16_t) - Simon's best score.
#define EEPROM_SIMON_HIGHSCORE_ADDR 118
// 2 bytes (big-endian uint16_t) - Breakout's best score.
#define EEPROM_BREAKOUT_HIGHSCORE_ADDR 120
// 1 byte - which main-menu tab to open on boot (see kMainMenuCount in main.cpp).
#define EEPROM_LAST_TAB_ADDR 122
// 1 byte - menu-slide/boot-animation toggle (0 = off, otherwise on). Sits in
// the gap between the high-score fields and the notes block (123-129 free).
#define EEPROM_ANIMATIONS_ADDR 123
// 3 notes, 32 chars + null terminator each (33 bytes/slot) -> 130..228.
#define EEPROM_NOTE0_ADDR 130
#define EEPROM_NOTE1_ADDR 163
#define EEPROM_NOTE2_ADDR 196
#define EEPROM_NOTE_MAXLEN 32

extern int rotation;

void setBrightness(int bright, bool save = false);
void getBrightness();
int gsetRotation(bool set = false);

void setBrightnessMenu();
void setScreenTimeoutMenu();
void setThemeMenu();
void setCustomThemeMenu(); // live hue picker, saved as THEME_CUSTOM

// Menu-slide/boot-animation toggle (see `animationsEnabled` in globals.h).
void getAnimationsSetting(); // load at boot, mirrors getBrightness()
void setAnimationsMenu();

// ---------------------------------------------------------------------------
// Clock (software clock, ticked from millis() - no RTC chip required)
// ---------------------------------------------------------------------------
void setClock();                           // "Clock" submenu: show / set / sync
void setClockTimeMenu();                   // interactive HH:MM editor
void syncClockFromWifi();                  // best-effort NTP sync, requires wifiConnected
void setClockTime(int h, int m);           // set the time directly from your own code
void getClockTime(int &h, int &m, int &s); // read the current software time
void updateTimeStr(struct tm timeInfo);    // low level: apply a struct tm, refresh timeStr
void runClockLoop();                       // call once per pass of your main loop() - keeps
                                            // the clock ticking AND the screen timeout enforced
                                            // even when no menu is on screen

// ---------------------------------------------------------------------------
// Screen auto-off (idle timeout)
// ---------------------------------------------------------------------------
// screenTimeout (seconds; 0 = never) must exist as `extern int screenTimeout;`
// in globals.h - it's set via setScreenTimeoutMenu(). The functions below are
// what actually enforce it (previously nothing did).
void getScreenTimeout();   // load the saved timeout at boot, mirrors getBrightness()
void noteActivity();       // reset the idle timer without waking the screen
void feedActivity();       // call whenever user input is detected
void wakeScreen();         // force the backlight back on immediately
bool isScreenAsleep();
void checkScreenTimeout(); // call frequently - loopOptions()/drawClock()/runClockLoop() do this
bool consumeWakePress();   // true if a just-detected key press only woke the screen;
                            // callers should ignore/continue instead of acting on it

#endif