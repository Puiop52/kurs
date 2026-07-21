#ifndef LAN_SCAN_H
#define LAN_SCAN_H

// Requires an active WiFi connection. TCP-connect based (no ICMP ping
// available without an extra library) - finds hosts that answer on port 80,
// then lets you check a handful of common ports on any host found.
void lanScanMenu();

#endif
