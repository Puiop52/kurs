#include "ibeacon.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"
#include <NimBLEDevice.h>
#include <NimBLEBeacon.h>

// ---------------------------------------------------------------------------
// Custom iBeacon broadcaster - a legitimate BLE beacon (not spam): useful for
// testing your own iBeacon-based apps/automations, or just as a proximity
// marker. Fixed proximity UUID (the same placeholder Apple's own sample code
// uses), adjustable major/minor via Prev/Next before starting.
// ---------------------------------------------------------------------------
namespace {
    constexpr const char* kProximityUUID = "8ec76ea3-6668-48da-9866-75be8bc86f4d";
}

void ibeaconMenu() {
    static uint16_t major = 1;
    uint16_t minor = 1;
    bool running = false;
    bool redraw = true;

    NimBLEAdvertising* pAdvertising = nullptr;

    drawMainBorder();
    TFT_eSprite spr = TFT_eSprite(&tft);
    spr.setColorDepth(16);
    bool hasSprite = spr.createSprite(WIDTH, 128 - 26) != nullptr;

    feedActivity();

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

        if (!running) {
            if (prev) { major = (major == 0) ? 65535 : major - 1; redraw = true; }
            if (next) { major++; redraw = true; }
            if (sel) {
                running = true;
                NimBLEDevice::init("");
                pAdvertising = NimBLEDevice::getAdvertising();

                NimBLEBeacon beacon;
                beacon.setManufacturerId(0x4C00);
                beacon.setProximityUUID(NimBLEUUID(kProximityUUID));
                beacon.setMajor(major);
                beacon.setMinor(minor);
                beacon.setSignalPower((int8_t)0xC5);

                NimBLEAdvertisementData advData;
                advData.setFlags(0x1A);
                advData.setManufacturerData(beacon.getData());
                pAdvertising->setAdvertisementData(advData);
                pAdvertising->start();
                redraw = true;
            }
        } else if (sel) {
            pAdvertising->stop();
            NimBLEDevice::deinit(true);
            pAdvertising = nullptr;
            running = false;
            redraw = true;
        }

        if (redraw && hasSprite) {
            redraw = false;
            spr.fillSprite(BGCOLOR);
            spr.setTextSize(FP);
            spr.setTextColor(FGCOLOR, BGCOLOR);
            spr.drawCentreString("Custom iBeacon", WIDTH / 2, 4, SMOOTH_FONT);
            spr.drawCentreString("Major: " + String(major), WIDTH / 2, 30, SMOOTH_FONT);
            spr.drawCentreString("Minor: " + String(minor), WIDTH / 2, 44, SMOOTH_FONT);

            if (running) {
                spr.setTextColor(TFT_GREEN, BGCOLOR);
                spr.drawCentreString("Broadcasting...", WIDTH / 2, 64, SMOOTH_FONT);
                spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
                spr.drawCentreString("Sel: stop", WIDTH / 2, 90, SMOOTH_FONT);
            } else {
                spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
                spr.drawCentreString("Prev/Next: major", WIDTH / 2, 64, SMOOTH_FONT);
                spr.drawCentreString("Sel: start", WIDTH / 2, 90, SMOOTH_FONT);
            }
            spr.pushSprite(0, 26);
        }

        drawComboProgressBar();
        delay(20);
    }

    if (running) {
        pAdvertising->stop();
        NimBLEDevice::deinit(true);
    }
    if (hasSprite) spr.deleteSprite();
}
