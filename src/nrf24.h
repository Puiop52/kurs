#ifndef NRF24_H
#define NRF24_H

#include <RF24.h>
#include "globals.h"

// Настройки глушилки
struct JamConfig {
    uint8_t paLevel   = 3;   // 0=MIN, 1=LOW, 2=HIGH, 3=MAX
    uint8_t dataRate  = 1;   // 0=1Mbps, 1=2Mbps, 2=250kbps
    uint8_t strategy  = 1;   // 0=CW (непрерывная волна), 1=Flood (пакетный флуд)
    bool    randomHop = false;
};

// Пакет для отправки команд
struct CmdPacket {
    uint8_t id;
    uint8_t cmd;
};

extern JamConfig jamConfig;

bool nrf24_begin();
void nrf_end();
void nrf24_menu();

void nrf_jammer();                // WiFi / BLE / Full
void nrf_channel_jammer();        // один канал
void nrf_smart_jammer();          // умная (сканирует и глушит)
void nrf_spectrum();              // анализатор спектра
void nrf_info();
void nrf_settings();
void nrf_send_command(uint8_t cmd);

#endif