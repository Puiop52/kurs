#ifndef WIFI_COMMON_H
#define WIFI_COMMON_H

#include <WiFi.h>

extern bool wifiConnected;
extern String ssid;
extern String pwd;

bool wifiConnect(String ssid, int encryptation);
void wifiDisconnect();
bool wifiConnectMenu();
void wifiNetInfoMenu();
void wifiFoxHuntMenu();

#endif