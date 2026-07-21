#ifndef IR_CODES_H
#define IR_CODES_H

#include <Arduino.h>

struct PowerCode {
    uint8_t protocol;
    uint32_t code;
    uint8_t bits;
};

// Заглушка: кодов нет, ничего не отправляется
const PowerCode powerCodes[] PROGMEM = {};

#endif