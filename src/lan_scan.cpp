#include "lan_scan.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"
#include <WiFi.h>
#include <vector>

// ---------------------------------------------------------------------------
// LAN Scanner - a real implementation of what used to be a "Scan Hosts"
// placeholder stub. No ICMP ping is available without an extra library, so
// this is honestly a TCP scan: a host counts as "found" if it answers a
// connect attempt on port 80, and per-host port checks are plain TCP connect
// attempts too. That means quiet/firewalled hosts with nothing on :80 won't
// show up in the discovery pass - a real limitation, not hidden here.
// ---------------------------------------------------------------------------
namespace {
    constexpr int32_t DISCOVERY_TIMEOUT_MS = 100;
    constexpr int32_t PORT_SCAN_TIMEOUT_MS = 150;
    constexpr uint16_t kCommonPorts[] = {21, 22, 23, 80, 443, 8080};
    constexpr int kCommonPortsCount = sizeof(kCommonPorts) / sizeof(kCommonPorts[0]);
}

static void portScanHost(IPAddress ip) {
    drawMainBorder();
    tft.setTextSize(FP);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.setCursor(6, 30);
    tft.print(ip.toString());
    tft.setCursor(6, 42);
    tft.print("Scanning ports...");

    feedActivity();

    for (int i = 0; i < kCommonPortsCount; i++) {
        checkScreenTimeout();

        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            return;
        }
        if (checkPrevPress() && !consumeWakePress()) return;

        WiFiClient client;
        bool open = client.connect(ip, kCommonPorts[i], PORT_SCAN_TIMEOUT_MS);
        if (open) client.stop();

        tft.fillRect(6, 56 + i * 12, WIDTH - 12, 11, BGCOLOR);
        tft.setTextColor(open ? TFT_GREEN : blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
        tft.setCursor(6, 56 + i * 12);
        tft.printf("Port %-5d %s", kCommonPorts[i], open ? "OPEN" : "closed");

        drawComboProgressBar();
    }

    tft.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
    tft.drawCentreString("Press any key", WIDTH / 2, HEIGHT - 10, SMOOTH_FONT);

    feedActivity();
    while (true) {
        checkScreenTimeout();
        if (checkEscPress() || checkPrevPress() || checkNextPress() || checkSelPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }
        drawComboProgressBar();
        delay(30);
    }
}

void lanScanMenu() {
    if (WiFi.status() != WL_CONNECTED) {
        displayError("WiFi not connected");
        delay(1200);
        return;
    }

    IPAddress localIP = WiFi.localIP();
    IPAddress base = localIP;
    base[3] = 0;

    drawMainBorder();
    tft.setTextSize(FP);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.setCursor(6, 30);
    tft.print("Scanning LAN (TCP:80)");

    std::vector<IPAddress> found;
    feedActivity();
    bool cancelled = false;

    for (int i = 1; i <= 254; i++) {
        checkScreenTimeout();

        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            cancelled = true;
            break;
        }
        if (checkPrevPress() && !consumeWakePress()) {
            cancelled = true;
            break;
        }

        IPAddress target = base;
        target[3] = i;
        if (target == localIP) continue;

        WiFiClient client;
        if (client.connect(target, 80, DISCOVERY_TIMEOUT_MS)) {
            found.push_back(target);
            client.stop();
        }

        tft.fillRect(6, 46, WIDTH - 12, 14, BGCOLOR);
        tft.setCursor(6, 48);
        tft.printf("%d/254   found: %d", i, (int)found.size());
        drawComboProgressBar();
    }

    if (cancelled) return;

    if (found.empty()) {
        displayError("No hosts answered on :80");
        delay(1800);
        return;
    }

    options.clear();
    for (auto &ip : found) {
        IPAddress ipCopy = ip;
        options.push_back({ ip.toString().c_str(), [=]() { portScanHost(ipCopy); } });
    }
    options.push_back({"Main Menu", [=]() { backToMenu(); }});
    delay(200);
    loopOptions(options, false, true, "LAN Hosts");
}
