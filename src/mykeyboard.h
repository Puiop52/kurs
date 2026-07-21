#ifndef MYKEYBOARD_H
#define MYKEYBOARD_H

#include <Arduino.h>

// ---------------------- Настройки пинов ----------------------
#ifndef UP_BTN
  #define UP_BTN     0
#endif
#ifndef DW_BTN
  #define DW_BTN    14
#endif
#ifndef SEL_BTN
  #define SEL_BTN   12
#endif

// ---------------------- Публичный API ----------------------

// ---------------------- Публичный API ----------------------
void initButtons();        // <-- добавить
bool checkPrevPress();
bool checkNextPress();
bool checkSelPress();
bool checkEscPress();

// Raw held-state reads (debounced-glitch-filtered, but NOT edge-triggered like
// checkPrevPress()/checkNextPress() above - these report "is it down right
// now", every call, for continuous-motion controls like a Pong paddle where a
// single discrete press-release event isn't what you want).
bool isPrevHeld();
bool isNextHeld();

// Single-button long-hold on Sel (700ms) - fires once, used for "hold Sel on
// the main menu to open the Quick Launcher" without disturbing a normal tap.
bool checkSelHold();
bool isComboHeld();
float getComboProgress();
void resetComboState();
// maskInput: shows asterisks with a brief last-character reveal (like a phone
// keyboard) - pass true for password entry.
String keyboard(String mytext, int maxSize, String msg, bool maskInput = false);

// Внешние функции (объявлены в settings.h)
extern bool consumeWakePress(); // true, если нажатие «проглочено» для пробуждения

#endif