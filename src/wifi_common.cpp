#include "wifi_common.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"
#include <EEPROM.h>

String ssid = "";
String pwd = "";

bool wifiConnect(String ssidName, int encryptation) {
  bool isOpen = (encryptation == WIFI_AUTH_OPEN);

  if (isOpen) {
    // Open network: never reuse a password saved for some other network -
    // WiFi.begin() with a non-empty password against an open AP fails to
    // associate (it tries to negotiate WPA/WPA2 the AP never offers).
    pwd = "";
  } else {
    EEPROM.begin(EEPROMSIZE);
    pwd = EEPROM.readString(EEPROM_WIFI_PWD_ADDR);
    EEPROM.end();

    pwd = keyboard(pwd, 63, "Password for " + ssidName + ":", true);

    EEPROM.begin(EEPROMSIZE);
    if (pwd != EEPROM.readString(EEPROM_WIFI_PWD_ADDR)) {
      EEPROM.writeString(EEPROM_WIFI_PWD_ADDR, pwd);
      EEPROM.commit();
    }
    EEPROM.end();
  }

  drawMainBorder();
  tft.setTextSize(FP);
  tft.setTextColor(FGCOLOR, BGCOLOR);
  tft.setCursor(7, 30);
  tft.print(truncateText("Connecting: " + ssidName, (WIDTH - 14) / (LW * FP)));

  WiFi.begin(ssidName.c_str(), pwd.c_str());

  // Bounded progress bar instead of an unbounded run of "." characters, which
  // used to wrap off the right edge of the 128px display and could scroll
  // into the border/battery chrome above. Prev cancels instead of forcing a
  // full ~15s wait on a network you didn't mean to pick.
  const int barX = 14, barY = 44, barW = WIDTH - 28, barH = 8;
  tft.drawRoundRect(barX, barY, barW, barH, 3, FGCOLOR);

  const int maxTries = 30; // ~15s at 500ms/step
  int i = 0;
  bool cancelled = false;
  feedActivity();

  while (WiFi.status() != WL_CONNECTED && i < maxTries) {
    checkScreenTimeout();
    if (checkPrevPress()) {
      if (consumeWakePress()) { delay(10); continue; }
      cancelled = true;
      break;
    }

    int fillW = (barW - 4) * (i + 1) / maxTries;
    if (fillW > 0) tft.fillRoundRect(barX + 2, barY + 2, fillW, barH - 4, 2, FGCOLOR);
    i++;
    delay(500);
  }

  if (cancelled) {
    wifiDisconnect();
    return false;
  }
  if (WiFi.status() == WL_CONNECTED) {
    wifiConnected = true;
    displayRedStripe("Connected!", TFT_WHITE, TFT_GREEN);
    delay(1000);
    return true;
  }
  displayRedStripe("Wifi Offline", TFT_WHITE, TFT_RED);
  wifiDisconnect();
  delay(1500);
  return false;
}

void wifiDisconnect() {
  WiFi.disconnect(true, true);
  WiFi.mode(WIFI_OFF);
  wifiConnected = false;
  displayRedStripe("WiFi Disconnected", TFT_WHITE, TFT_RED);
  delay(1000);
}

bool wifiConnectMenu() {
  if (WiFi.status() != WL_CONNECTED) {
    WiFi.mode(WIFI_MODE_STA);
    displayRedStripe("Scanning..", TFT_WHITE, FGCOLOR);
    int nets = WiFi.scanNetworks();
    options.clear();
    for (int i = 0; i < nets; i++) {
      String netSsid = WiFi.SSID(i);
      int enc = WiFi.encryptionType(i);
      // "*" marks secured networks so you can tell locked vs. open at a
      // glance in the list, without needing to open each one to find out.
      String label = netSsid + (enc == WIFI_AUTH_OPEN ? "" : " *");
      options.push_back({ label.c_str(), [=]() { wifiConnect(netSsid, enc); } });
    }
    options.push_back({"Main Menu", [=]() { backToMenu(); }});
    delay(200);
    loopOptions(options);
  } else {
    displayRedStripe("Already connected", TFT_WHITE, TFT_GREEN);
    delay(1000);
  }
  return wifiConnected;
}

// ---------------------------------------------------------------------------
// Net Info: scan, pick a network, show everything it broadcasts about itself.
// All facts below come straight from WiFi.scanNetworks() / the 802.11 channel
// plan - nothing here is guessed (e.g. no attempt to guess the AP vendor from
// its BSSID, which would need a verified OUI table this codebase doesn't have).
// ---------------------------------------------------------------------------

// Short enough to fit the security pill below at font size 1 on a 128px screen.
static const char* authModeShortName(int enc) {
    switch (enc) {
        case WIFI_AUTH_OPEN:            return "Open";
        case WIFI_AUTH_WEP:             return "WEP";
        case WIFI_AUTH_WPA_PSK:         return "WPA-PSK";
        case WIFI_AUTH_WPA2_PSK:        return "WPA2-PSK";
        case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/WPA2";
        case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-Ent";
        case WIFI_AUTH_WPA3_PSK:        return "WPA3-PSK";
        case WIFI_AUTH_WPA2_WPA3_PSK:   return "WPA2/WPA3";
        case WIFI_AUTH_WAPI_PSK:        return "WAPI-PSK";
        default:                        return "Unknown";
    }
}

// Standard 2.4GHz channel -> center frequency formula; channel 14 (Japan-only)
// is the one exception to the regular 5MHz spacing.
static int channelToFreqMHz(int channel) {
    return (channel == 14) ? 2484 : 2407 + 5 * channel;
}

static void showNetworkInfo(String ssidName, String bssid, int rssi, int channel, int enc, bool duplicateSsid) {
    drawMainBorder();

    bool hidden = ssidName.length() == 0;
    tft.setTextSize(FP);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.drawCentreString(hidden ? "(hidden network)" : truncateText(ssidName, 20), WIDTH / 2, 30, SMOOTH_FONT);

    uint16_t sigColor = blend565(TFT_RED, TFT_GREEN, (uint8_t)constrain((rssi + 90) * 255 / 60, 0, 255));
    drawSignalBars(tft, 14, 48, rssi, sigColor);
    tft.setTextColor(sigColor, BGCOLOR);
    tft.setCursor(46, 52);
    tft.printf("%d dBm", rssi);
    tft.setCursor(46, 64);
    tft.print(signalQualityLabel(rssi));

    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.setCursor(6, 80);
    tft.printf("CH %d  -  %d MHz", channel, channelToFreqMHz(channel));

    bool open = (enc == WIFI_AUTH_OPEN);
    uint16_t pillColor = open ? TFT_RED : TFT_GREEN;
    tft.fillRoundRect(6, 92, WIDTH - 12, 14, 7, pillColor);
    tft.setTextColor(BGCOLOR, pillColor);
    tft.drawCentreString(authModeShortName(enc), WIDTH / 2, 95, SMOOTH_FONT);

    tft.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
    tft.setCursor(6, 112);
    tft.print(bssid);

    // Evil-twin hint: another scan result broadcasts the same SSID from a
    // different BSSID. A real thing worth flagging, but not proof by itself -
    // mesh/enterprise multi-AP setups do this legitimately too.
    if (duplicateSsid) {
        tft.setTextColor(TFT_YELLOW, BGCOLOR);
        tft.drawCentreString("Possible evil twin!", WIDTH / 2, 118, SMOOTH_FONT);
    }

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

void wifiNetInfoMenu() {
    WiFi.mode(WIFI_MODE_STA);
    displayRedStripe("Scanning..", TFT_WHITE, FGCOLOR);
    int nets = WiFi.scanNetworks();

    options.clear();
    for (int i = 0; i < nets; i++) {
        String netSsid = WiFi.SSID(i);
        String bssid   = WiFi.BSSIDstr(i);
        int rssi       = WiFi.RSSI(i);
        int channel    = WiFi.channel(i);
        int enc        = WiFi.encryptionType(i);

        // Evil-twin hint: the same non-empty SSID showing up under more than
        // one BSSID in this same scan.
        bool duplicateSsid = false;
        if (netSsid.length() > 0) {
            for (int j = 0; j < nets && !duplicateSsid; j++) {
                if (j != i && WiFi.SSID(j) == netSsid) duplicateSsid = true;
            }
        }

        String label = (netSsid.length() ? netSsid : String("(hidden)")) +
                       (enc == WIFI_AUTH_OPEN ? "" : " *") +
                       (duplicateSsid ? " !" : "");
        options.push_back({ label.c_str(), [=]() {
            showNetworkInfo(netSsid, bssid, rssi, channel, enc, duplicateSsid);
        }});
    }
    options.push_back({"Main Menu", [=]() { backToMenu(); }});

    delay(200);
    loopOptions(options, false, true, "Net Info");
}

// ---------------------------------------------------------------------------
// Fox Hunt: pick a nearby AP, then get a live RSSI proximity gauge for it -
// the same arc-gauge language as the BLE trackDevice() screen (ble_scan.cpp),
// so finding a physical AP feels the same as finding a physical BLE device.
// Re-scans repeatedly restricted to just that AP's own channel and SSID
// (~120ms/pass) instead of a full 1-13 channel sweep, so it's responsive
// enough to actually walk around with.
// ---------------------------------------------------------------------------
static void wifiTrackAp(const String &ssidName, int channel, int initialRssi) {
    drawMainBorder();

    TFT_eSprite spr = TFT_eSprite(&tft);
    spr.setColorDepth(16);
    bool hasSprite = spr.createSprite(WIDTH, 128 - 26) != nullptr;

    float smoothed = initialRssi;
    float prevSmoothed = initialRssi;
    uint32_t lastSeenMs = millis();

    feedActivity();

    while (true) {
        if (checkEscPress() || checkPrevPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        int nets = WiFi.scanNetworks(false, false, false, 120, channel, ssidName.c_str());
        if (nets > 0) {
            prevSmoothed = smoothed;
            smoothed = smoothed * 0.7f + WiFi.RSSI(0) * 0.3f;
            lastSeenMs = millis();
        }
        WiFi.scanDelete();

        if (hasSprite) {
            spr.fillSprite(BGCOLOR);
            spr.setTextSize(FP);
            spr.setTextColor(FGCOLOR, BGCOLOR);
            spr.drawCentreString(truncateText(ssidName, 20), WIDTH / 2, 2, SMOOTH_FONT);
            spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
            spr.drawCentreString("CH " + String(channel), WIDTH / 2, 14, SMOOTH_FONT);

            int rssiInt = (int)smoothed;
            uint16_t sigColor = blend565(TFT_RED, TFT_GREEN, (uint8_t)constrain((rssiInt + 90) * 255 / 60, 0, 255));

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

            bool stale = (millis() - lastSeenMs > 3000);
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
    }

    if (hasSprite) spr.deleteSprite();
    WiFi.scanDelete();
}

void wifiFoxHuntMenu() {
    WiFi.mode(WIFI_MODE_STA);
    displayRedStripe("Scanning..", TFT_WHITE, FGCOLOR);
    int nets = WiFi.scanNetworks();

    options.clear();
    for (int i = 0; i < nets; i++) {
        String netSsid = WiFi.SSID(i);
        if (netSsid.length() == 0) continue; // can't re-target a hidden SSID by name
        int rssi    = WiFi.RSSI(i);
        int channel = WiFi.channel(i);
        String label = netSsid + " (" + String(rssi) + "dBm)";
        options.push_back({ label.c_str(), [=]() { wifiTrackAp(netSsid, channel, rssi); }});
    }
    options.push_back({"Main Menu", [=]() { backToMenu(); }});

    delay(200);
    loopOptions(options, false, true, "Fox Hunt");
}