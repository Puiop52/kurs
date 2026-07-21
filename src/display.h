#ifndef DISPLAY_H
#define DISPLAY_H
#include "globals.h"
uint16_t blend565(uint16_t c1, uint16_t c2, uint8_t a); // linear RGB565 color blend, a: 0->c1, 255->c2
String truncateText(const String& text, int maxLen);    // "..." if longer than maxLen chars
int getBattery();                                       // 0-100, or 100 if no BATTERY_PIN

// Shared RSSI (dBm) presentation - one set of thresholds so a signal-bars icon
// and its text label can never disagree with each other (used by both the
// WiFi Net Info and BLE scanner detail screens).
int signalBarsLit(int rssi);                                    // 1-4
const char* signalQualityLabel(int rssi);                       // "Excellent".."Weak", same thresholds
void drawSignalBars(TFT_eSPI &gfx, int x, int y, int rssi, uint16_t color); // 4-bar icon; gfx: tft or a sprite (both are TFT_eSPI)

void initDisplay();
void resetTftDisplay(int x=0,int y=0,uint16_t fc=FGCOLOR,int size=FM,uint16_t bg=BGCOLOR,uint16_t screen=BGCOLOR);
void setTftDisplay(int x,int y,uint16_t fc,int size,uint16_t bg);
void displayRedStripe(String text,uint16_t fgcolor=TFT_WHITE,uint16_t bgcolor=TFT_RED);
void displayError(String txt);
void loopOptions(const std::vector<std::pair<std::string,std::function<void()>>>& options,bool bright=false,bool submenu=false,String subText="");
void drawOptions(int index,const std::vector<std::pair<std::string,std::function<void()>>>& options,uint16_t fgcolor,uint16_t bgcolor,const String& title="");
void drawSubmenu(int index,const std::vector<std::pair<std::string,std::function<void()>>>& options,String system);
void drawMainBorder();
void drawMainMenu(int index=0);
void drawBatteryStatus();
void drawWifiSmall(int x,int y);
void drawWifiSmall(TFT_eSPI &gfx, int x,int y);
void drawWifiSmall(TFT_eSPI &gfx, int x,int y, uint16_t color);
void drawWifi(int x,int y);
void drawWifi(TFT_eSPI &gfx, int x,int y);
void drawBLE(int x,int y);
void drawBLE(TFT_eSPI &gfx, int x,int y);
void drawGame(int x,int y);
void drawGame(TFT_eSPI &gfx, int x,int y);
void drawOther(int x,int y);
void drawOther(TFT_eSPI &gfx, int x,int y);
void drawCfg(int x,int y);
void drawCfg(TFT_eSPI &gfx, int x,int y);
void drawNrf(int x,int y);
void drawNrf(TFT_eSPI &gfx, int x,int y);
void drawClock();
void drawSetTime(int hour, int minute, int field); // field: 0 = hour, 1 = minute
void drawComboProgressBar();
void drawSys(int x, int y);
void drawSys(TFT_eSPI &gfx, int x, int y);
void bootAnimation();
void slideMainMenu(int fromIndex, int toIndex); // horizontal swipe transition between main-menu tabs
#endif