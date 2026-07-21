#include "dht_sensor.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"

DHT dht(DHTPIN, DHT22);

// ---------------------------------------------------------------------------
// Layout / timing constants
// ---------------------------------------------------------------------------
namespace {
    constexpr uint32_t READ_INTERVAL_MS = 2200;   // DHT22 needs >= 2s between reads
    constexpr int      SMOOTH_SAMPLES   = 4;      // ring-buffer average of raw reads
    constexpr int      MAX_FAIL_STREAK  = 3;      // consecutive misses tolerated before
                                                   // showing the error screen (DHT22
                                                   // glitches occasionally; don't flash
                                                   // an error over a single bad read)
    constexpr float    EASE_FACTOR      = 0.12f;  // per-tick approach toward target value
    constexpr uint32_t FRAME_MS         = 20;     // ~50fps easing/animation tick

    constexpr int SPRITE_Y = 26;                  // just below drawMainBorder()'s divider
    constexpr int SPRITE_H = 128 - SPRITE_Y;

    constexpr int GAUGE_CY      = 40;             // sprite-local
    constexpr int GAUGE_R_OUT   = 23;
    constexpr int GAUGE_R_IN    = 17;
    constexpr int GAUGE_CX_L    = 32;
    constexpr int GAUGE_CX_R    = 96;
    constexpr int GAUGE_LABEL_Y = GAUGE_CY + GAUGE_R_OUT + 5;

    constexpr int PILL_Y = 78;
    constexpr int PILL_W = 74;
    constexpr int PILL_H = 14;

    constexpr int STATS_Y = 96;

    // TFT_eSPI arc angle convention (matches drawWifi/drawRf elsewhere in this
    // file): 0 deg = 6 o'clock, increasing clockwise. A 40..320 sweep leaves an
    // 80 deg gap at the bottom, giving the classic speedometer look.
    constexpr int GAUGE_START_ANGLE = 40;
    constexpr int GAUGE_END_ANGLE   = 320;
}

enum ComfortLevel { COMFORT_GOOD, COMFORT_OK, COMFORT_POOR, COMFORT_UNKNOWN };

struct Reading {
    float temp = NAN;
    float hum  = NAN;
    float heatIndex = NAN;
    float dewPoint = NAN;
    bool valid = false;
};

void initDHT() {
    dht.begin();
}

static float computeDewPoint(float temp, float hum) {
    const float a = 17.27f;
    const float b = 237.7f;
    float alpha = ((a * temp) / (b + temp)) + log(hum / 100.0f);
    return (b * alpha) / (a - alpha);
}

static ComfortLevel getComfortLevel(float temp, float hum) {
    if (temp >= 20 && temp <= 26 && hum >= 30 && hum <= 60) return COMFORT_GOOD;
    if (temp >= 15 && temp <= 30 && hum >= 20 && hum <= 70) return COMFORT_OK;
    return COMFORT_POOR;
}

static uint16_t comfortColor(ComfortLevel level) {
    switch (level) {
        case COMFORT_GOOD: return TFT_GREEN;
        case COMFORT_OK:   return TFT_YELLOW;
        case COMFORT_POOR: return TFT_RED;
        default:           return TFT_DARKGREY;
    }
}

static const char* comfortLabel(ComfortLevel level) {
    switch (level) {
        case COMFORT_GOOD: return "GOOD";
        case COMFORT_OK:   return "OK";
        case COMFORT_POOR: return "POOR";
        default:           return "--";
    }
}

// Fixed physical-meaning gradients (cold->comfortable->hot, dry->comfortable->
// humid) - intentionally NOT theme-colored, since these encode the data itself
// rather than UI chrome.
static uint16_t tempColor(float t) {
    constexpr float COLD = 10, MID = 23, HOT = 35;
    if (t <= COLD) return TFT_CYAN;
    if (t >= HOT)  return TFT_RED;
    if (t <= MID) return blend565(TFT_CYAN, TFT_GREEN, (uint8_t)(255 * (t - COLD) / (MID - COLD)));
    return blend565(TFT_GREEN, TFT_RED, (uint8_t)(255 * (t - MID) / (HOT - MID)));
}

static uint16_t humColor(float h) {
    constexpr float DRY = 30, MID = 45, WET = 70;
    if (h <= DRY) return TFT_ORANGE;
    if (h >= WET) return TFT_BLUE;
    if (h <= MID) return blend565(TFT_ORANGE, TFT_GREEN, (uint8_t)(255 * (h - DRY) / (MID - DRY)));
    return blend565(TFT_GREEN, TFT_BLUE, (uint8_t)(255 * (h - MID) / (WET - MID)));
}

// Averages the last SMOOTH_SAMPLES raw reads to cut sensor jitter. On failure,
// tolerates a short streak of misses (DHT22 occasionally drops a read) before
// telling the caller the reading is truly gone - avoids flashing the error
// screen over a single glitch.
static bool readSmoothed(Reading &out) {
    static float tempBuf[SMOOTH_SAMPLES] = {0};
    static float humBuf[SMOOTH_SAMPLES]  = {0};
    static int idx = 0, filled = 0;
    static int failStreak = 0;

    float t = dht.readTemperature();
    float h = dht.readHumidity();

    if (isnan(t) || isnan(h)) {
        failStreak++;
        return failStreak < MAX_FAIL_STREAK && out.valid; // keep showing last good reading
    }
    failStreak = 0;

    tempBuf[idx] = t;
    humBuf[idx]  = h;
    idx = (idx + 1) % SMOOTH_SAMPLES;
    if (filled < SMOOTH_SAMPLES) filled++;

    float tSum = 0, hSum = 0;
    for (int i = 0; i < filled; i++) { tSum += tempBuf[i]; hSum += humBuf[i]; }

    out.temp = tSum / filled;
    out.hum  = hSum / filled;
    out.heatIndex = dht.computeHeatIndex(out.temp, out.hum, false);
    out.dewPoint  = computeDewPoint(out.temp, out.hum);
    out.valid = true;
    return true;
}

// ---------------------------------------------------------------------------
// Drawing (all into an off-screen sprite - see drawKursBootScreen() in
// display.cpp for why: continuous per-frame redraws straight to the panel
// would visibly flicker, a full-frame sprite pushed once per tick doesn't).
// ---------------------------------------------------------------------------

static void drawGauge(TFT_eSprite &spr, int cx, int cy, float dispValue, float minV, float maxV,
                      uint16_t valueColor, const String &centerText, const String &label) {
    uint16_t trackColor = blend565(BGCOLOR, FGCOLOR, 45);
    spr.drawArc(cx, cy, GAUGE_R_OUT, GAUGE_R_IN, GAUGE_START_ANGLE, GAUGE_END_ANGLE, trackColor, BGCOLOR, true);

    float pct = constrain((dispValue - minV) / (maxV - minV), 0.0f, 1.0f);
    int valAngle = GAUGE_START_ANGLE + (int)((GAUGE_END_ANGLE - GAUGE_START_ANGLE) * pct);
    if (valAngle > GAUGE_START_ANGLE) {
        spr.drawArc(cx, cy, GAUGE_R_OUT, GAUGE_R_IN, GAUGE_START_ANGLE, valAngle, valueColor, BGCOLOR, true);
    }

    // Fixed-size clear box behind the center readout so a shrinking string
    // (e.g. "18.3C" -> "9.5C") never leaves stray digits from the wider one.
    spr.fillRect(cx - 20, cy - 9, 40, 18, BGCOLOR);
    spr.setTextSize(FP);
    spr.setTextColor(FGCOLOR, BGCOLOR);
    spr.drawCentreString(centerText, cx, cy - 4, 1);

    spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
    spr.drawCentreString(label, cx, GAUGE_LABEL_Y, 1);
}

static void drawComfortPill(TFT_eSprite &spr, int cx, int y, ComfortLevel level) {
    uint16_t col = comfortColor(level);
    spr.fillRoundRect(cx - PILL_W / 2, y, PILL_W, PILL_H, PILL_H / 2, col);
    spr.setTextColor(BGCOLOR, col);
    spr.drawCentreString(comfortLabel(level), cx, y + PILL_H / 2 - 4, 1);
}

// Breathing "sensor alive" dot next to the title - subtle continuous pulse,
// independent of read cadence, so the screen never looks frozen.
static void drawLiveDot(TFT_eSprite &spr, int x, int y, uint32_t nowMs) {
    uint8_t breathe = (uint8_t)(255 * (0.5 + 0.5 * sin(nowMs / 500.0)));
    spr.fillCircle(x, y, 3, blend565(BGCOLOR, FGCOLOR, 60 + breathe / 2));
}

static void drawErrorScreen(TFT_eSprite &spr) {
    int cx = spr.width() / 2;

    // Simple warning triangle, drawn instead of just text.
    int ty = 20, th = 26;
    spr.drawTriangle(cx, ty, cx - th, ty + th, cx + th, ty + th, TFT_RED);
    spr.drawTriangle(cx, ty + 1, cx - th + 1, ty + th, cx + th - 1, ty + th, TFT_RED);
    spr.setTextColor(TFT_RED, BGCOLOR);
    spr.setTextSize(FG);
    spr.drawCentreString("!", cx, ty + 8, 1);

    spr.setTextSize(FP);
    spr.setTextColor(FGCOLOR, BGCOLOR);
    spr.drawCentreString("No sensor data", cx, ty + th + 8, 1);

    spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
    spr.drawCentreString("VCC  -> 3.3V", cx, ty + th + 26, 1);
    spr.drawCentreString("DATA -> GPIO25", cx, ty + th + 38, 1);
    spr.drawCentreString("GND  -> GND", cx, ty + th + 50, 1);
}

void showDHT() {
    drawMainBorder();
    tft.setTextSize(FP);
    tft.setTextColor(FGCOLOR);
    tft.setCursor(12, 12 + 2);

    TFT_eSprite spr = TFT_eSprite(&tft);
    spr.setColorDepth(16);
    bool hasSprite = spr.createSprite(WIDTH, SPRITE_H) != nullptr;

    Reading current;
    float dispTemp = 20, dispHum = 50, dispHeat = 20, dispDew = 10;
    bool eased = false;
    uint32_t lastRead = 0;

    feedActivity();
    readSmoothed(current);
    lastRead = millis();

    while (true) {
        checkScreenTimeout();

        uint32_t now = millis();
        if (now - lastRead >= READ_INTERVAL_MS) {
            readSmoothed(current);
            lastRead = now;
        }

        if (current.valid) {
            if (!eased) {
                // Snap to the first good reading instead of animating in from
                // an arbitrary default.
                dispTemp = current.temp; dispHum = current.hum;
                dispHeat = current.heatIndex; dispDew = current.dewPoint;
                eased = true;
            } else {
                dispTemp += (current.temp - dispTemp) * EASE_FACTOR;
                dispHum  += (current.hum  - dispHum)  * EASE_FACTOR;
                dispHeat += (current.heatIndex - dispHeat) * EASE_FACTOR;
                dispDew  += (current.dewPoint  - dispDew)  * EASE_FACTOR;
            }
        } else {
            eased = false;
        }

        if (hasSprite) {
            spr.fillSprite(BGCOLOR);

            if (!current.valid) {
                drawErrorScreen(spr);
            } else {
                ComfortLevel level = getComfortLevel(dispTemp, dispHum);

                drawGauge(spr, GAUGE_CX_L, GAUGE_CY, dispTemp, 0, 40,
                         tempColor(dispTemp), String(dispTemp, 1) + "C", "TEMP");
                drawGauge(spr, GAUGE_CX_R, GAUGE_CY, dispHum, 0, 100,
                         humColor(dispHum), String(dispHum, 1) + "%", "HUMID");

                drawComfortPill(spr, WIDTH / 2, PILL_Y, level);

                spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
                spr.setTextSize(FP);
                String stats = "Feels " + String(dispHeat, 1) + "C  Dew " + String(dispDew, 1) + "C";
                spr.drawCentreString(stats, WIDTH / 2, STATS_Y, 1);
            }

            drawLiveDot(spr, WIDTH - 14, 7, now);
            spr.pushSprite(0, SPRITE_Y);
        }

        drawComboProgressBar();

        if (checkEscPress() || checkPrevPress() || checkNextPress() || checkSelPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        delay(FRAME_MS);
    }

    if (hasSprite) spr.deleteSprite();
}
