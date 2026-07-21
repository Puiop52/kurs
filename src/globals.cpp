#include "globals.h"
#include "settings.h" // EEPROMSIZE, EEPROM_THEME_ADDR
#include <EEPROM.h>

// ---------------------------------------------------------------------------
// Global state
// ---------------------------------------------------------------------------
uint16_t FGCOLOR = 0x7800;  // Purple (default theme)
uint16_t BGCOLOR = 0x0000;  // Black
uint16_t ALCOLOR = 0xF800;  // Red

int WIDTH  = 128;
int HEIGHT = 128;
int rotation = 0;

TFT_eSPI    tft    = TFT_eSPI();
TFT_eSprite sprite = TFT_eSprite(&tft);
TFT_eSprite draw   = TFT_eSprite(&tft);

bool wifiConnected        = false;
bool BLEConnected         = false;
bool isConnectedWireguard = false;
bool returnToMenu         = false;
bool animationsEnabled    = true;

std::vector<std::pair<std::string, std::function<void()>>> options;

int  screenTimeout = 0;

char timeStr[10] = "--:--";
bool clock_set   = false;

// ---------------------------------------------------------------------------
// Theme palette table. Index must line up with the ThemeIndex enum in
// globals.h. Adding a theme means adding one row here (and bumping
// THEME_COUNT), instead of editing a switch statement.
// THEME_CUSTOM has no row here on purpose - setTheme() special-cases it and
// loads the color from EEPROM instead (see setCustomThemeColor() below).
// ---------------------------------------------------------------------------
static const uint16_t kThemePalette[THEME_COUNT] = {
    [THEME_PURPLE] = 0x7800,
    [THEME_RED]    = 0xF800,
    [THEME_BLUE]   = 0x001F,
    [THEME_GREEN]  = 0x07E0,
    [THEME_YELLOW] = 0xFFE0,
    [THEME_CYAN]   = 0x07FF,
    [THEME_ORANGE] = 0xFD20,
    [THEME_PINK]   = 0xFB56,
    [THEME_WHITE]  = 0xFFFF,
};

void backToMenu() {
    returnToMenu = true;
}

static uint16_t loadCustomColor() {
    EEPROM.begin(EEPROMSIZE);
    uint16_t hi = EEPROM.read(EEPROM_CUSTOM_COLOR_ADDR);
    uint16_t lo = EEPROM.read(EEPROM_CUSTOM_COLOR_ADDR + 1);
    EEPROM.end();
    return (hi << 8) | lo; // reads as 0xFFFF (white) on a never-configured EEPROM
}

void setTheme(uint8_t themeIndex) {
    if (themeIndex >= THEME_COUNT) {
        return; // invalid index: ignore instead of writing garbage to EEPROM
    }

    FGCOLOR = (themeIndex == THEME_CUSTOM) ? loadCustomColor() : kThemePalette[themeIndex];

    if (!EEPROM.begin(EEPROMSIZE)) {
        return; // failed to open EEPROM: keep the in-memory color change,
                 // but don't attempt to persist it
    }
    EEPROM.write(EEPROM_THEME_ADDR, themeIndex);
    EEPROM.commit();
    EEPROM.end();

    returnToMenu = true; // force a redraw with the new theme
}

// Applies a color picked live (setCustomThemeMenu's hue wheel) and persists
// both the color itself and THEME_CUSTOM as the active theme index, so it
// survives a reboot the same way the fixed presets do.
void setCustomThemeColor(uint16_t color565) {
    FGCOLOR = color565;

    EEPROM.begin(EEPROMSIZE);
    EEPROM.write(EEPROM_THEME_ADDR, THEME_CUSTOM);
    EEPROM.write(EEPROM_CUSTOM_COLOR_ADDR, color565 >> 8);
    EEPROM.write(EEPROM_CUSTOM_COLOR_ADDR + 1, color565 & 0xFF);
    EEPROM.commit();
    EEPROM.end();

    returnToMenu = true;
}