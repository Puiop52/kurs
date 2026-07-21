#ifndef GLOBALS_H
#define GLOBALS_H

#include <Arduino.h>
#include <TFT_eSPI.h>
#include <functional>
#include <vector>

// ---------------------------------------------------------------------------
// Colors
// ---------------------------------------------------------------------------
extern uint16_t FGCOLOR;
extern uint16_t BGCOLOR;
extern uint16_t ALCOLOR;

// ---------------------------------------------------------------------------
// Layout / font constants
// ---------------------------------------------------------------------------
#define MAX_MENU_SIZE 4
#define FM 1
#define FP 1
#define FG 2
#define LW 6
#define LH 8

// ---------------------------------------------------------------------------
// Display objects
// ---------------------------------------------------------------------------
extern TFT_eSPI tft;
extern TFT_eSprite sprite;
extern TFT_eSprite draw;
extern int WIDTH;
extern int HEIGHT;
extern int rotation;

// ---------------------------------------------------------------------------
// Connectivity / navigation state
// ---------------------------------------------------------------------------
extern bool wifiConnected;
extern bool BLEConnected;
extern bool isConnectedWireguard;
extern bool returnToMenu;
extern std::vector<std::pair<std::string, std::function<void()>>> options;

// Menu-transition slides (slideMainMenu/slideSubmenu) and the boot screen
// check this and skip straight to the end frame when it's off - see
// getAnimationsSetting()/setAnimationsMenu() in settings.cpp for the
// persisted toggle. Defaults on to match the existing look.
extern bool animationsEnabled;

// ---------------------------------------------------------------------------
// Power / screen state
// ---------------------------------------------------------------------------
// screenTimeout: idle seconds before the backlight fades off (0 = never). The
// idle timer, sleep flag and fade live in settings.cpp (feedActivity/
// noteActivity/checkScreenTimeout/wakeScreen) - the single owner of screen
// power state.
extern int screenTimeout;

// Pin that drives the display backlight (PWM via analogWrite/LEDC). Centralized
// here so it's not a bare magic number at the call site.
#define BACKLIGHT_PIN 17

// ---------------------------------------------------------------------------
// Clock state
// ---------------------------------------------------------------------------
extern char timeStr[10];
extern bool clock_set;

// ---------------------------------------------------------------------------
// Theme handling
// ---------------------------------------------------------------------------
// EEPROM byte offset where the selected theme index is persisted. Keep this
// unique across the whole EEPROM layout to avoid clobbering unrelated
// settings.
#define EEPROM_THEME_ADDR 30

// Named indices matching the palette table in globals.cpp (setTheme's
// themeIndex parameter). Using the enum instead of raw numbers at call
// sites avoids "what does theme 3 look like?" guesswork.
// THEME_CUSTOM is special: it has no fixed palette entry - its color is
// whatever was last saved via setCustomThemeColor() (EEPROM_CUSTOM_COLOR_ADDR
// in settings.h), picked live from setCustomThemeMenu()'s hue wheel.
enum ThemeIndex : uint8_t {
    THEME_PURPLE = 0,
    THEME_RED    = 1,
    THEME_BLUE   = 2,
    THEME_GREEN  = 3,
    THEME_YELLOW = 4,
    THEME_CYAN   = 5,
    THEME_ORANGE = 6,
    THEME_PINK   = 7,
    THEME_WHITE  = 8,
    THEME_CUSTOM = 9,
    THEME_COUNT  // keep last: number of valid themes
};

void backToMenu();
void setTheme(uint8_t themeIndex);
void setCustomThemeColor(uint16_t color565); // apply + persist a live-picked custom color

extern uint16_t screenBuf[];

#endif