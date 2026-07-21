#ifndef BLE_SCAN_H
#define BLE_SCAN_H

void bleScannerRun();
void bleHunterRun();   // continuous background scan: live packet/unique-device/RSSI stats
void findDeviceMenu(); // continuous scan + live signal-bars list; pick a device to home in on it

#endif
