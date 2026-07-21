#include "ble_scan.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"
#include <NimBLEDevice.h>
#include <vector>

namespace {
    constexpr uint32_t SCAN_MS = 4000;
}

// Detail screen for one scanned device - everything shown here comes straight
// off the device's own advertisement (name, address, RSSI, TX power, and
// service/manufacturer-data counts), never guessed.
static void showBleDeviceInfo(String name, String addr, int rssi, int svcCount,
                              int mfgCount, bool haveTx, int8_t txPower) {
    drawMainBorder();

    tft.setTextSize(FP);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.drawCentreString(truncateText(name, 20), WIDTH / 2, 30, SMOOTH_FONT);

    uint16_t sigColor = blend565(TFT_RED, TFT_GREEN, (uint8_t)constrain((rssi + 90) * 255 / 60, 0, 255));
    drawSignalBars(tft, 14, 46, rssi, sigColor);
    tft.setTextColor(sigColor, BGCOLOR);
    tft.setCursor(46, 50);
    tft.printf("%d dBm", rssi);
    tft.setCursor(46, 62);
    tft.print(signalQualityLabel(rssi));

    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.setCursor(6, 78);
    tft.print(addr);

    tft.setCursor(6, 92);
    tft.printf("Services: %d   Mfg data: %d", svcCount, mfgCount);

    tft.setCursor(6, 104);
    if (haveTx) tft.printf("TX power: %d dBm", txPower);
    else        tft.print("TX power: n/a");

    tft.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
    tft.drawCentreString("Press any key", WIDTH / 2, 118, SMOOTH_FONT);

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

void bleScannerRun() {
    drawMainBorder();
    displayRedStripe("Scanning BLE...", TFT_WHITE, FGCOLOR);

    if (!NimBLEDevice::isInitialized()) NimBLEDevice::init("");
    NimBLEScan* pScan = NimBLEDevice::getScan();
    pScan->setActiveScan(true);
    NimBLEScanResults results = pScan->getResults(SCAN_MS, false);

    options.clear();
    int count = results.getCount();
    for (int i = 0; i < count; i++) {
        const NimBLEAdvertisedDevice* dev = results.getDevice(i);
        if (!dev) continue;

        String name    = dev->haveName() ? String(dev->getName().c_str()) : String("(unnamed)");
        String addr    = String(dev->getAddress().toString().c_str());
        int rssi       = dev->getRSSI();
        int svcCount   = dev->getServiceUUIDCount();
        int mfgCount   = dev->getManufacturerDataCount();
        bool haveTx    = dev->haveTXPower();
        int8_t txPower = haveTx ? dev->getTXPower() : 0;

        String label = name + " " + String(rssi) + "dBm";
        options.push_back({ label.c_str(), [=]() {
            showBleDeviceInfo(name, addr, rssi, svcCount, mfgCount, haveTx, txPower);
        }});
    }
    pScan->clearResults();

    if (count == 0) {
        NimBLEDevice::deinit(true);
        displayError("No devices found");
        delay(1500);
        return;
    }

    options.push_back({"Main Menu", [=]() { backToMenu(); }});
    delay(200);
    loopOptions(options, false, true, "BLE Scanner");
    // Self-contained like bleHunterRun()/findDeviceMenu() below - don't leave
    // the BT radio initialized once this screen is done with it. Missing
    // here before, unlike those two, for no reason tied to what this screen
    // actually needs.
    NimBLEDevice::deinit(true);
}

// ---------------------------------------------------------------------------
// BLE Hunter - continuous background scan tracking live traffic stats
// (packets seen / unique devices / average RSSI), ported from the
// user-provided ble_hunter.h concept to this project's NimBLE-Arduino 2.5.0
// callback API: the source used the older by-value BLEAdvertisedDeviceCallbacks
// (onResult(BLEAdvertisedDevice)); NimBLE's equivalent is NimBLEScanCallbacks
// with a pointer-based onResult(const NimBLEAdvertisedDevice*), registered via
// NimBLEScan::setScanCallbacks(). Same style as the NRF24 "Deauth Hunter"
// screen already in this codebase.
// ---------------------------------------------------------------------------
namespace {
    constexpr int MAX_TRACKED_DEVICES = 50; // bounded, like the source's MAX_BLE_DEVICES

    struct HunterStats {
        uint32_t total     = 0;
        uint32_t unique    = 0;
        int64_t  rssiSum   = 0;
        uint32_t rssiCount = 0;
    };

    HunterStats        hunterStats;
    std::vector<String> hunterSeenAddrs;
    bool                hunterActive = false;

    class HunterCallbacks : public NimBLEScanCallbacks {
    public:
        void onResult(const NimBLEAdvertisedDevice* dev) override {
            if (!hunterActive || !dev) return;
            hunterStats.total++;
            hunterStats.rssiSum += dev->getRSSI();
            hunterStats.rssiCount++;

            String addr = String(dev->getAddress().toString().c_str());
            for (auto &seen : hunterSeenAddrs) {
                if (seen == addr) return; // already counted
            }
            hunterStats.unique++;
            if ((int)hunterSeenAddrs.size() < MAX_TRACKED_DEVICES) hunterSeenAddrs.push_back(addr);
        }
    };

    HunterCallbacks hunterCallbacks;
}

void bleHunterRun() {
    drawMainBorder();
    tft.setTextSize(FP);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.setCursor(6, 30);
    tft.print("BLE Hunter");

    hunterStats = HunterStats();
    hunterSeenAddrs.clear();
    hunterActive = true;

    if (!NimBLEDevice::isInitialized()) NimBLEDevice::init("");
    NimBLEScan* pScan = NimBLEDevice::getScan();
    pScan->setActiveScan(true);
    pScan->setScanCallbacks(&hunterCallbacks, true); // wantDuplicates: count every advertisement, not just first-seen
    pScan->start(0, false); // 0 = scan indefinitely until stop()

    feedActivity();
    uint32_t lastDraw = 0;
    while (true) {
        checkScreenTimeout();
        if (checkEscPress() || checkPrevPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        uint32_t now = millis();
        if (now - lastDraw >= 500) {
            lastDraw = now;
            int avgRssi = hunterStats.rssiCount ? (int)(hunterStats.rssiSum / hunterStats.rssiCount) : 0;

            tft.fillRect(6, 44, WIDTH - 12, 44, BGCOLOR);
            tft.setCursor(6, 46);
            tft.printf("Packets: %lu", (unsigned long)hunterStats.total);
            tft.setCursor(6, 60);
            tft.printf("Unique devices: %lu", (unsigned long)hunterStats.unique);
            tft.setCursor(6, 74);
            tft.printf("Avg RSSI: %d dBm", avgRssi);
        }

        drawComboProgressBar();
        delay(30);
    }

    hunterActive = false;
    pScan->stop();
    pScan->clearResults();
    NimBLEDevice::deinit(true);
}

// ---------------------------------------------------------------------------
// Find Device - continuous scan feeding a live, flicker-free list (each row
// shows a signal-bars indicator on the right, matching the WiFi Net Info /
// BLE Scanner detail screens' shared drawSignalBars() helper). Picking a
// device opens a "hot/cold" tracking screen: the same background scan keeps
// running, so its RSSI keeps updating live while you walk around with it.
// ---------------------------------------------------------------------------
namespace {
    constexpr int MAX_FOUND_DEVICES  = 30;
    constexpr int FINDER_VISIBLE_ROWS = 4;

    struct FoundDevice {
        String   address;
        String   name;
        int      rssi;
        uint32_t lastSeenMs;
    };

    std::vector<FoundDevice> foundDevices;
    bool                      finderActive = false;

    class FinderCallbacks : public NimBLEScanCallbacks {
    public:
        void onResult(const NimBLEAdvertisedDevice* dev) override {
            if (!finderActive || !dev) return;
            String addr = String(dev->getAddress().toString().c_str());
            int rssi = dev->getRSSI();
            uint32_t now = millis();

            for (auto &d : foundDevices) {
                if (d.address == addr) {
                    d.rssi = rssi;
                    d.lastSeenMs = now;
                    if (dev->haveName()) d.name = String(dev->getName().c_str());
                    return;
                }
            }
            if ((int)foundDevices.size() < MAX_FOUND_DEVICES) {
                String name = dev->haveName() ? String(dev->getName().c_str()) : String("(unnamed)");
                foundDevices.push_back({addr, name, rssi, now});
            }
        }
    };

    FinderCallbacks finderCallbacks;
}

// Live proximity gauge for one device, driven by the RSSI the still-running
// background scan keeps feeding into foundDevices - this function just reads
// the latest value for `address` each frame and smooths it, so it stays
// correct even as you physically move around with the device.
static void trackDevice(const String &address, String name, int initialRssi) {
    drawMainBorder();

    TFT_eSprite spr = TFT_eSprite(&tft);
    spr.setColorDepth(16);
    bool hasSprite = spr.createSprite(WIDTH, 128 - 26) != nullptr;

    float smoothed = initialRssi;
    float prevSmoothed = initialRssi;
    uint32_t lastSeenMs = millis();

    feedActivity();
    uint32_t lastDraw = 0;

    while (true) {
        checkScreenTimeout();
        if (checkEscPress() || checkPrevPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        for (auto &d : foundDevices) {
            if (d.address == address) {
                prevSmoothed = smoothed;
                smoothed = smoothed * 0.7f + d.rssi * 0.3f;
                lastSeenMs = d.lastSeenMs;
                break;
            }
        }

        uint32_t now = millis();
        if (hasSprite && now - lastDraw >= 200) {
            lastDraw = now;
            spr.fillSprite(BGCOLOR);

            spr.setTextSize(FP);
            spr.setTextColor(FGCOLOR, BGCOLOR);
            spr.drawCentreString(truncateText(name, 20), WIDTH / 2, 2, SMOOTH_FONT);
            spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
            spr.drawCentreString(address, WIDTH / 2, 14, SMOOTH_FONT);

            int rssiInt = (int)smoothed;
            uint16_t sigColor = blend565(TFT_RED, TFT_GREEN, (uint8_t)constrain((rssiInt + 90) * 255 / 60, 0, 255));

            // Big proximity ring: fills further round as the signal gets stronger.
            int cx = WIDTH / 2, cy = 58, rOut = 32, rIn = 23;
            float pct = constrain((rssiInt + 100) / 60.0f, 0.0f, 1.0f); // -100..-40 dBm -> 0..1
            spr.drawArc(cx, cy, rOut, rIn, 40, 320, blend565(BGCOLOR, FGCOLOR, 45), BGCOLOR, true);
            int valAngle = 40 + (int)(280 * pct);
            if (valAngle > 40) spr.drawArc(cx, cy, rOut, rIn, 40, valAngle, sigColor, BGCOLOR, true);

            spr.setTextSize(FG);
            spr.setTextColor(sigColor, BGCOLOR);
            spr.drawCentreString(String(rssiInt), cx, cy - 10, SMOOTH_FONT);
            spr.setTextSize(FP);
            spr.drawCentreString("dBm", cx, cy + 12, SMOOTH_FONT);

            bool stale = (now - lastSeenMs > 5000);
            float trend = smoothed - prevSmoothed;
            const char* trendLabel;
            uint16_t trendColor;
            if (stale)                  { trendLabel = "Lost signal";       trendColor = TFT_RED; }
            else if (trend > 0.4f)      { trendLabel = "Getting warmer!";   trendColor = TFT_GREEN; }
            else if (trend < -0.4f)     { trendLabel = "Getting colder...";  trendColor = TFT_YELLOW; }
            else                        { trendLabel = "Steady";           trendColor = blend565(BGCOLOR, FGCOLOR, 170); }

            spr.setTextColor(trendColor, BGCOLOR);
            spr.drawCentreString(trendLabel, cx, cy + rOut + 12, SMOOTH_FONT);

            spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
            spr.drawCentreString("Prev: back", WIDTH / 2, 128 - 26 - 10, SMOOTH_FONT);

            spr.pushSprite(0, 26);
        }

        drawComboProgressBar();
        delay(20);
    }

    if (hasSprite) spr.deleteSprite();
}

void findDeviceMenu() {
    drawMainBorder();

    foundDevices.clear();
    finderActive = true;

    if (!NimBLEDevice::isInitialized()) NimBLEDevice::init("");
    NimBLEScan* pScan = NimBLEDevice::getScan();
    pScan->setActiveScan(true);
    pScan->setScanCallbacks(&finderCallbacks, true);
    pScan->start(0, false);

    TFT_eSprite spr = TFT_eSprite(&tft);
    spr.setColorDepth(16);
    bool hasSprite = spr.createSprite(WIDTH, 128 - 26) != nullptr;

    int selected = 0;
    feedActivity();
    uint32_t lastDraw = 0;

    while (true) {
        checkScreenTimeout();

        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        bool prev = checkPrevPress();
        bool next = checkNextPress();
        bool sel  = checkSelPress();
        if ((prev || next || sel) && consumeWakePress()) continue;

        int totalRows = (int)foundDevices.size() + 1; // +1 for the trailing "Back" row
        if (prev) selected = (selected == 0) ? totalRows - 1 : selected - 1;
        if (next) selected = (selected + 1) % totalRows;

        if (sel) {
            if (selected == totalRows - 1) break; // "Back"
            FoundDevice chosen = foundDevices[selected]; // copy: safe even if the
                                                          // vector grows while tracking
            trackDevice(chosen.address, chosen.name, chosen.rssi);
            drawMainBorder(); // tracking screen used the same chrome row; redraw it
        }

        uint32_t now = millis();
        if (hasSprite && now - lastDraw >= 300) {
            lastDraw = now;
            totalRows = (int)foundDevices.size() + 1;
            if (selected >= totalRows) selected = totalRows - 1;

            spr.fillSprite(BGCOLOR);
            spr.setTextSize(FP);
            spr.setTextColor(FGCOLOR, BGCOLOR);
            spr.setCursor(4, 2);
            spr.printf("Find Device (%d found)", (int)foundDevices.size());

            const int rowH = 18;
            const int startY = 16;
            int firstVisible = 0;
            if (selected >= FINDER_VISIBLE_ROWS) firstVisible = selected - FINDER_VISIBLE_ROWS + 1;

            for (int row = 0; row < FINDER_VISIBLE_ROWS; row++) {
                int idx = firstVisible + row;
                if (idx >= totalRows) break;
                int y = startY + row * rowH;
                bool isSelected = (idx == selected);
                uint16_t rowBg = isSelected ? blend565(BGCOLOR, FGCOLOR, 45) : BGCOLOR;

                if (isSelected) spr.fillRect(0, y - 2, WIDTH, rowH - 2, rowBg);
                spr.setTextColor(FGCOLOR, rowBg);

                if (idx == totalRows - 1) {
                    spr.setCursor(6, y + 3);
                    spr.print("Back");
                } else {
                    const FoundDevice &d = foundDevices[idx];
                    spr.setCursor(6, y + 3);
                    spr.print(truncateText(d.name, 14));

                    uint16_t sigColor = blend565(TFT_RED, TFT_GREEN, (uint8_t)constrain((d.rssi + 90) * 255 / 60, 0, 255));
                    drawSignalBars(spr, WIDTH - 30, y, d.rssi, sigColor);
                }
            }

            spr.pushSprite(0, 26);
        }

        drawComboProgressBar();
        delay(20);
    }

    finderActive = false;
    pScan->stop();
    pScan->clearResults();
    NimBLEDevice::deinit(true);
    if (hasSprite) spr.deleteSprite();
}
