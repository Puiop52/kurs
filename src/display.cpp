#include "display.h"
#include "mykeyboard.h"
#include "settings.h"
#include <WiFi.h> // WiFi.RSSI() for the status-row signal bars

// ---------------------------------------------------------------------------
// Icon type enum (required by drawMainMenu)
// ---------------------------------------------------------------------------
enum class IconType { WiFi, BLE, Game, Other, Config, NRF, System };

// ---------------------------------------------------------------------------
// Layout constants
// ---------------------------------------------------------------------------
namespace {
    constexpr int   kIconSize        = 80;
    constexpr int   kIconOriginX     = 24;
    constexpr int   kIconOriginY     = 30;

    constexpr int   kMenuRectXRatio  = 15;
    constexpr int   kMenuRectWRatio  = 70;
    constexpr int   kMenuRowPadding  = 4;
    constexpr int   kMenuRowHeightMul= 8;

    constexpr int   kDimTextOffset   = 0x2000;

    constexpr int   kSubmenuTruncLong  = 20;
    // Fits WIDTH=128px at the focused item's actual draw size (tft.setTextSize(FG),
    // FG=2 -> LW*FG=12px/char): 18 was sized for a size-1 font and overflowed the
    // screen by ~90px for anything longer than ~10 characters.
    constexpr int   kSubmenuTruncFocus = 10;

    constexpr int   kBatteryBoxW     = 34;
    constexpr int   kBatteryBoxH     = 17;
    constexpr int   kBatteryFillW    = 30;
    constexpr int   kBatteryFillH    = 13;

    constexpr int   kBootBarHeight   = 10;
    constexpr int   kBootBarStep     = 2;
    constexpr int   kBootBarDelayMs  = 15;

    constexpr float kBatteryAdcCorrection = 1.15f;
    // Battery wired directly to BATTERY_PIN, no voltage divider on this board.
    constexpr float kBatteryDividerRatio  = 1.0f;
    constexpr float kBatteryMinVoltage    = 3.3f;
    constexpr float kBatteryMaxVoltage    = 4.2f;
    constexpr int   kBatteryAdcSamples    = 20;
    constexpr int   kBatteryAdcMax        = 4095;
    constexpr float kBatteryAdcRefVoltage = 3.3f;

    constexpr float kHourHandRatio   = 0.45f;
    constexpr float kMinuteHandRatio = 0.65f;
    constexpr int   kSecondHandInset = 12;
    constexpr int   kHandEraseInset  = 9;
    constexpr int   kClockTickMs     = 200;

    // ---- Combo progress bar (UP+DOWN hold-to-exit) ----
    // Внешний контур (рамка), внутренний "трек" (пустая полоса) и заливка прогресса
    // рисуются как три отдельных вложенных слоя, каждый в своих неперекрывающихся
    // границах — это устраняет мерцание/огрызки старой заливки по краям, которые были
    // в прежней версии из-за того, что фон и рамка перерисовывались одним и тем же
    // прямоугольником поверх уже частично залитой полосы.
    constexpr int   kComboBarWidthMargin = 48; // отступ от краёв экрана
    constexpr int   kComboBarHeight      = 10; // высота видимого трека
    constexpr int   kComboBarRadius      = 5;
    constexpr int   kComboBarBorderGap   = 3;  // зазор между рамкой и треком
    constexpr int   kComboLabelGap       = 14; // зазор между рамкой и подписью сверху
    constexpr float kComboLabelShowAt    = 0.05f;
}

// ---------------------------------------------------------------------------
// Basic error / init screens
// ---------------------------------------------------------------------------

void displayError(String txt) {
    displayRedStripe(txt, TFT_WHITE, TFT_RED);
}

// ---------------------------------------------------------------------------
// Cinematic boot screen
// ---------------------------------------------------------------------------
// Flicker-free, off-screen composited animation (128x128, ~2.3s timeline):
//   1) Radar scan  - expanding pulse rings + a sweeping beam that lights up
//                    "targets" as it passes over them.
//   2) Logo reveal - "KURS" materializes out of the radar with a soft glow
//                    and a gentle shimmer once settled.
//   3) Progress    - a glossy, theme-colored bar fills with a running specular
//                    highlight; version + tagline fade in beneath it.
//   4) Fade out    - backlight dips to black over the last ~150ms instead of
//                    a hard cut straight to the empty screen.
// Everything is drawn into a full-screen sprite each frame and pushed in one
// go, so there is zero tearing/flicker regardless of per-frame draw cost. The
// timeline is driven by millis() (not a fixed step count), so the pacing stays
// identical whether frames render fast or slow. Falls back to a simple direct
// draw if the sprite buffer can't be allocated.
// ---------------------------------------------------------------------------

// Linear blend between two RGB565 colors. a = 0 -> c1, a = 255 -> c2.
// Declared in display.h so other screens (e.g. the DHT gauges) can reuse it
// instead of re-implementing 16-bit color interpolation.
uint16_t blend565(uint16_t c1, uint16_t c2, uint8_t a) {
    int r1 = (c1 >> 11) & 0x1F, g1 = (c1 >> 5) & 0x3F, b1 = c1 & 0x1F;
    int r2 = (c2 >> 11) & 0x1F, g2 = (c2 >> 5) & 0x3F, b2 = c2 & 0x1F;
    int r = r1 + ((r2 - r1) * a) / 255;
    int g = g1 + ((g2 - g1) * a) / 255;
    int b = b1 + ((b2 - b1) * a) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

// 0 before `a`, 1 after `b`, linear in between.
static float bootRamp(uint32_t e, uint32_t a, uint32_t b) {
    if (e <= a) return 0.0f;
    if (e >= b) return 1.0f;
    return (float)(e - a) / (float)(b - a);
}

// Ease-out cubic: fast start, smooth deceleration into the stop. Used by
// slideMainMenu()/slideSubmenu() below - moving those at a constant speed
// with only a handful of frames read as a strobe/flicker rather than a
// slide, since each frame jumped a large, unchanging distance right up to an
// abrupt full-speed halt. More frames at a shrinking per-frame distance
// fixes both problems at once.
static float easeOutCubic(float t) {
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

// Simple fallback used only if a full-screen sprite can't be allocated.
static void drawBootFallback() {
    const int cx = WIDTH / 2, cy = HEIGHT / 2;
    tft.fillScreen(BGCOLOR);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.setTextSize(3);
    tft.drawCentreString("KURS", cx, cy - 24, 1);

    const int barW = WIDTH - 50, barX = (WIDTH - barW) / 2, barY = cy + 18, barH = 8;
    tft.drawRoundRect(barX, barY, barW, barH, 4, FGCOLOR);
    for (int i = 0; i <= barW - 4; i += 3) {
        tft.fillRect(barX + 2, barY + 2, i, barH - 4, FGCOLOR);
        delay(6);
    }
    delay(200);
    tft.fillScreen(BGCOLOR);
}

static void drawKursBootScreen() {
    TFT_eSprite spr = TFT_eSprite(&tft);
    spr.setColorDepth(16);
    if (spr.createSprite(WIDTH, HEIGHT) == nullptr) {
        drawBootFallback();
        return;
    }

    const int   cx      = WIDTH / 2;
    const int   radarCy = 52;              // radar / logo optical center
    const float DEG      = PI / 180.0f;
    const uint16_t WHITE = TFT_WHITE;

    // Timeline waypoints (ms)
    const uint32_t TITLE_IN   = 550,  TITLE_SET = 950;
    const uint32_t RADAR_FADE = 900,  RADAR_OUT = 1350;
    const uint32_t BAR_START  = 1050, BAR_END   = 2000;
    const uint32_t TOTAL      = 2350;

    // Fixed radar "targets" that light up as the beam sweeps over them.
    struct Blip { float ang; int rad; };
    static const Blip blips[] = {
        { 35, 30 }, { 120, 44 }, { 200, 26 }, { 285, 40 }, { 330, 18 }
    };

    String tagline = String("v") + KURS_VERSION + "  MULTI-TOOL";

    uint32_t start = millis();
    while (true) {
        uint32_t e = millis() - start;
        spr.fillSprite(BGCOLOR);

        // ---- Ambient glow: a few large, very dim rings breathing slowly
        // behind everything else - pure atmosphere/depth, not part of the
        // radar sweep's own animation below.
        {
            float breathe = 0.5f + 0.5f * sinf(e / 900.0f);
            for (int g = 3; g >= 1; g--) {
                int gr = 30 + g * 16;
                uint8_t ga = (uint8_t)((10 + g * 6) * breathe);
                spr.drawCircle(cx, radarCy, gr, blend565(BGCOLOR, FGCOLOR, ga));
            }
        }

        // ---- One-off shooting-star flourish early on: a quick diagonal
        // streak with a fading trail, purely decorative. ----
        {
            const uint32_t STAR_AT = 300, STAR_DUR = 260;
            if (e >= STAR_AT && e < STAR_AT + STAR_DUR) {
                float sp = (float)(e - STAR_AT) / STAR_DUR;
                int sx = (int)(10 + sp * (WIDTH - 20));
                int sy = (int)(14 + sp * 30);
                uint8_t sa = (uint8_t)(255 * (1.0f - sp));
                spr.drawLine(sx, sy, sx - 10, sy - 6, blend565(BGCOLOR, WHITE, sa));
                spr.fillCircle(sx, sy, 1, blend565(BGCOLOR, WHITE, sa));
            }
        }

        // ---- Ambient dust: drifting motes behind everything else, running
        // the whole timeline independent of the radar/logo/bar phases, so
        // the screen never sits still during the pauses between them. Each
        // mote's x position comes from a cheap sine hash of its index (so it
        // stays put frame to frame with no stored state), while y drifts
        // upward and wraps.
        for (int p = 0; p < 7; p++) {
            float hash = sinf(p * 12.9898f) * 43758.5453f;
            float px = hash - floorf(hash);
            float speed = 14.0f + (p % 3) * 6.0f;
            float py = fmodf((e / 1000.0f) * speed + p * 17.0f, (float)(HEIGHT + 10));
            int dx = (int)(px * WIDTH);
            int dy = HEIGHT - (int)py;
            uint8_t tw = (uint8_t)(70 + 55 * sinf(e / 260.0f + p));
            spr.drawPixel(dx, dy, blend565(BGCOLOR, FGCOLOR, tw));
        }

        // ---- Phase 1: radar (rings + sweeping beam + target blips) ----
        uint8_t radarA = 255;
        if (e > RADAR_FADE) {
            radarA = (e >= RADAR_OUT) ? 0
                     : (uint8_t)(255 * (RADAR_OUT - e) / (RADAR_OUT - RADAR_FADE));
        }

        if (radarA > 0) {
            // Expanding concentric pulse rings.
            for (int k = 0; k < 3; k++) {
                float p  = fmodf(e / 780.0f + k / 3.0f, 1.0f);
                int   rr = (int)(p * 58);
                uint8_t a = (uint8_t)(190 * (1.0f - p));
                spr.drawCircle(cx, radarCy, rr,
                               blend565(BGCOLOR, FGCOLOR, (uint8_t)(a * radarA / 255)));
            }
            spr.drawCircle(cx, radarCy, 3, blend565(BGCOLOR, FGCOLOR, radarA));

            // Sweeping beam with a fading angular trail.
            float sweep = fmodf(e * 0.42f, 360.0f);
            for (int t = 0; t < 10; t++) {
                float a  = (sweep - t * 6) * DEG;
                int   br = 200 - t * 20;
                if (br <= 0) break;
                uint16_t col = blend565(BGCOLOR, FGCOLOR, (uint8_t)(br * radarA / 255));
                spr.drawLine(cx, radarCy, cx + (int)(sinf(a) * 56),
                             radarCy - (int)(cosf(a) * 56), col);
            }
            // Bright leading tip of the beam.
            float ta = sweep * DEG;
            spr.drawLine(cx, radarCy, cx + (int)(sinf(ta) * 56),
                         radarCy - (int)(cosf(ta) * 56),
                         blend565(FGCOLOR, WHITE, (uint8_t)(160 * radarA / 255)));

            // Target blips glow when the beam is near their angle.
            for (auto& bl : blips) {
                float d = fabsf(sweep - bl.ang);
                if (d > 180) d = 360 - d;
                int bx = cx + (int)(sinf(bl.ang * DEG) * bl.rad);
                int by = radarCy - (int)(cosf(bl.ang * DEG) * bl.rad);
                spr.fillCircle(bx, by, 1, blend565(BGCOLOR, FGCOLOR, (uint8_t)(70 * radarA / 255)));
                if (d < 55) {
                    uint8_t g = (uint8_t)(255 * (1.0f - d / 55.0f)) * radarA / 255;
                    spr.fillCircle(bx, by, 2, blend565(FGCOLOR, WHITE, g));
                }
            }
        }

        // ---- Phase 2: KURS logo reveal (glow + settle + shimmer) ----
        float tin = bootRamp(e, TITLE_IN, TITLE_SET);
        if (tin > 0) {
            uint8_t tA = (uint8_t)(255 * tin);
            int titleY = 30 + (int)(10 * (1.0f - tin));   // slides up as it fades in
            spr.setTextSize(3);
            spr.setTextDatum(TC_DATUM);

            // Soft glow halo.
            uint16_t glow = blend565(BGCOLOR, FGCOLOR, (uint8_t)(130 * tA / 255));
            spr.setTextColor(glow);
            for (int dx = -1; dx <= 1; dx++)
                for (int dy = -1; dy <= 1; dy++)
                    if (dx || dy) spr.drawString("KURS", cx + dx, titleY + dy, 1);

            // Crisp core with a gentle brightness shimmer once settled.
            uint8_t shimmer = (tin >= 1.0f) ? (uint8_t)(50 * (0.5f + 0.5f * sinf(e / 190.0f))) : 0;
            spr.setTextColor(blend565(blend565(BGCOLOR, FGCOLOR, tA), WHITE, shimmer));
            spr.drawString("KURS", cx, titleY, 1);

            // Bright "impact" ring right as the logo locks into place - a
            // quick pop instead of just quietly finishing the fade-in.
            if (e >= TITLE_SET && e < TITLE_SET + 220) {
                float fp2 = (float)(e - TITLE_SET) / 220.0f;
                int ringR = 6 + (int)(fp2 * 34);
                uint8_t ringA = (uint8_t)(200 * (1.0f - fp2));
                spr.drawCircle(cx, 30, ringR, blend565(BGCOLOR, WHITE, ringA));
            }
        }

        // ---- Phase 3: glossy progress bar + tagline ----
        if (e >= BAR_START) {
            float fp = bootRamp(e, BAR_START, BAR_END);
            const int barW = 92, barX = (WIDTH - barW) / 2, barY = 82, barH = 9, rad = 4;

            spr.fillRoundRect(barX, barY, barW, barH, rad, blend565(BGCOLOR, FGCOLOR, 40));

            int fw = (int)(barW * fp);
            if (fw > 0) {
                spr.fillRoundRect(barX, barY, fw, barH, rad, FGCOLOR);
                spr.drawFastHLine(barX + 2, barY + 1, fw > 4 ? fw - 4 : 0,
                                  blend565(FGCOLOR, WHITE, 90));           // glossy top edge
                int shx = barX + (int)(fmodf(e / 430.0f, 1.0f) * barW);    // running specular
                if (shx > barX && shx < barX + fw)
                    spr.fillRect(shx - 1, barY + 1, 3, barH - 2, blend565(FGCOLOR, WHITE, 190));
            }
            spr.drawRoundRect(barX, barY, barW, barH, rad, FGCOLOR);

            // Live percentage above the bar's right edge - turns "a bar is
            // filling" into "here's how long is actually left."
            char pctBuf[6];
            snprintf(pctBuf, sizeof(pctBuf), "%d%%", (int)(fp * 100));
            spr.setTextDatum(TR_DATUM);
            spr.setTextSize(1);
            spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 200));
            spr.drawString(pctBuf, barX + barW, barY - 10, 1);

            uint8_t subA = (uint8_t)(255 * bootRamp(e, BAR_START + 120, BAR_START + 520));
            spr.setTextSize(1);
            spr.setTextDatum(TC_DATUM);
            spr.setTextColor(blend565(BGCOLOR, FGCOLOR, subA));
            spr.drawString(tagline, cx, barY + 20, 1);
        }

        // ---- Phase 4: app chrome border materializes ----
        // Echoes drawMainBorder()'s rounded rect late in the sequence, so the
        // frame is already "in place" by the time this cuts to the real UI
        // instead of popping in abruptly on the very first main-menu draw.
        uint8_t borderA = (uint8_t)(255 * bootRamp(e, BAR_START + 200, TOTAL));
        if (borderA > 0) {
            spr.drawRoundRect(5, 5, WIDTH - 10, HEIGHT - 10, 5, blend565(BGCOLOR, FGCOLOR, borderA));
        }

        spr.pushSprite(0, 0);
        // Any button skips straight to the end - raw digitalRead, not the
        // edge-triggered checkXPress() helpers, so a press is caught the
        // instant it happens instead of waiting for a release+debounce cycle.
        if (e >= TOTAL || digitalRead(UP_BTN) == LOW || digitalRead(DW_BTN) == LOW || digitalRead(SEL_BTN) == LOW) break;
        delay(6);
    }

    spr.deleteSprite();
    // Backlight dip to black instead of a hard cut straight to the empty
    // screen - runs before getBrightness() has loaded the saved level for
    // the day, so this is a plain raw-PWM ramp rather than reusing the
    // curve-aware fade in settings.cpp; whatever level boots up next
    // overrides it immediately after, so the exact curve doesn't matter here.
    const int fadeSteps = 12;
    for (int i = fadeSteps; i >= 0; i--) {
        analogWrite(BACKLIGHT_PIN, 255 * i / fadeSteps);
        delay(10);
    }
    tft.fillScreen(BGCOLOR);
}

// Animations-off equivalent of drawKursBootScreen(): same information (logo
// + version), no radar sweep/reveal/progress-bar motion, just a brief static
// frame so the screen isn't a hard jump-cut from off to the main menu.
static void drawBootStatic() {
    tft.fillScreen(BGCOLOR);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.setTextSize(3);
    tft.drawCentreString("KURS", WIDTH / 2, HEIGHT / 2 - 24, 1);
    tft.setTextSize(1);
    tft.drawCentreString(String("v") + KURS_VERSION, WIDTH / 2, HEIGHT / 2 + 14, 1);
    delay(350);
    tft.fillScreen(BGCOLOR);
}

void initDisplay() {
    drawKursBootScreen();
}

void bootAnimation() {
    if (!animationsEnabled) { drawBootStatic(); return; }
    drawKursBootScreen();
}

// ---------------------------------------------------------------------------
// Low level text/screen helpers
// ---------------------------------------------------------------------------

void resetTftDisplay(int x, int y, uint16_t fc, int size, uint16_t bg, uint16_t screen) {
    tft.fillScreen(screen);
    tft.setCursor(x, y);
    tft.setTextSize(size);
    tft.setTextColor(fc, bg);
}

void setTftDisplay(int x, int y, uint16_t fc, int size, uint16_t bg) {
    tft.setCursor(x, y);
    tft.setTextSize(size);
    tft.setTextColor(fc, bg);
}

void displayRedStripe(String text, uint16_t fgcolor, uint16_t bgcolor) {
    int size = (text.length() * LW * FM < (tft.width() - 2 * FM * LW)) ? FM : FP;

    tft.fillSmoothRoundRect(10, HEIGHT / 2 - 13, WIDTH - 20, 26, 7, bgcolor);
    tft.setTextColor(fgcolor, bgcolor);
    tft.setTextSize(size);
    tft.setCursor(WIDTH / 2 - size * 3 * text.length(), HEIGHT / 2 - 8);
    tft.println(text);
}

String truncateText(const String& text, int maxLen) {
    if (maxLen <= 3 || text.length() <= (unsigned int)maxLen) return text;
    return String(text.substring(0, maxLen - 3) + "...");
}

// ---------------------------------------------------------------------------
// Shared RSSI presentation (WiFi Net Info + BLE scanner detail screens)
// ---------------------------------------------------------------------------

int signalBarsLit(int rssi) {
    if (rssi >= -50) return 4;
    if (rssi >= -65) return 3;
    if (rssi >= -80) return 2;
    return 1;
}

const char* signalQualityLabel(int rssi) {
    switch (signalBarsLit(rssi)) {
        case 4:  return "Excellent";
        case 3:  return "Good";
        case 2:  return "Fair";
        default: return "Weak";
    }
}

void drawSignalBars(TFT_eSPI &gfx, int x, int y, int rssi, uint16_t color) {
    int lit = signalBarsLit(rssi);
    uint16_t dim = blend565(BGCOLOR, FGCOLOR, 45);
    for (int i = 0; i < 4; i++) {
        int barH = 4 + i * 4; // 4,8,12,16
        int barX = x + i * 6;
        int barY = y + (16 - barH);
        gfx.fillRect(barX, barY, 4, barH, (i < lit) ? color : dim);
    }
}

// ---------------------------------------------------------------------------
// Progress bar for the UP+DOWN hold-to-exit combo (centered, theme-colored)
// ---------------------------------------------------------------------------
//
// Переписано для визуальной согласованности с остальным интерфейсом
// (drawOptions/drawSubmenu используют ту же пару "заливка скруглённого
// прямоугольника + отдельная рамка поверх"), и чтобы устранить артефакты
// прежней версии:
//   - раньше фон под рамкой и сама рамка рисовались одним прямоугольником
//     (barX-1/barY-1 .. barW+2/barH+2), из-за чего на каждый кадр поверх уже
//     частично залитого трека рисовался fillRoundRect фоном, затем сразу
//     рамка — при быстром чередовании кадров это давало заметное мерцание
//     на дисплеях с медленным откликом;
//   - рамка и заливка прогресса были на одной и той же геометрии, поэтому
//     полоса прогресса могла закрашивать саму рамку по углам.
// Теперь три чётких слоя без наложения:
//   1) внешняя рамка (drawRoundRect, только контур)
//   2) внутренний "трек" — фон под прогресс, чуть меньше рамки
//   3) сама заливка прогресса, ограниченная треком, а не рамкой
void drawComboProgressBar() {
    if (!isComboHeld()) return;

    float progress = getComboProgress();
    uint32_t now = millis();
    bool armed = progress > 0.95f; // about to fire

    const int barW = WIDTH - kComboBarWidthMargin;
    const int barH = kComboBarHeight;
    const int barX = (WIDTH - barW) / 2;
    const int barY = HEIGHT / 2 - barH / 2;

    // Urgency color: theme color -> red as it nears completion, with a
    // fast white flicker layered on top right at the very end so the moment
    // it actually fires feels distinct rather than just "the bar filled up".
    uint16_t urgent = blend565(FGCOLOR, TFT_RED, (uint8_t)constrain(progress * 255.0f, 0.0f, 255.0f));
    uint16_t frameColor = armed
        ? blend565(urgent, TFT_WHITE, (uint8_t)(255 * (0.5 + 0.5 * sin(now / 35.0))))
        : urgent;

    // 1) Внешняя рамка — только контур, ничего не закрашивает под собой.
    tft.drawRoundRect(barX, barY, barW, barH, kComboBarRadius, frameColor);

    // 2) Внутренний трек — сбрасывает предыдущую заливку до текущего кадра,
    //    не трогая саму рамку (отступ на kComboBarBorderGap с каждой стороны).
    const int trackX = barX + kComboBarBorderGap;
    const int trackY = barY + kComboBarBorderGap;
    const int trackW = barW - kComboBarBorderGap * 2;
    const int trackH = barH - kComboBarBorderGap * 2;
    const int trackRadius = (kComboBarRadius > kComboBarBorderGap)
                                 ? kComboBarRadius - kComboBarBorderGap
                                 : 0;

    if (trackW > 0 && trackH > 0) {
        tft.fillRoundRect(trackX, trackY, trackW, trackH, trackRadius, BGCOLOR);

        // 3) Заливка прогресса — строго внутри трека.
        int fillW = (int)(trackW * progress);
        if (fillW > 0) {
            tft.fillRoundRect(trackX, trackY, fillW, trackH, trackRadius, urgent);

            // Glossy highlight sweeping across the filled portion, same
            // traveling-shine technique as the boot screen's progress bar.
            const int shineW = 6;
            int shineX = trackX + (int)(fmodf((float)now / 8.0f, (float)(trackW + shineW))) - shineW;
            int visX = (shineX > trackX) ? shineX : trackX;
            int visEnd = (shineX + shineW < trackX + fillW) ? (shineX + shineW) : (trackX + fillW);
            if (visEnd > visX) {
                tft.fillRect(visX, trackY, visEnd - visX, trackH, blend565(urgent, TFT_WHITE, 140));
            }
        }
    }

    // Подпись над полосой. Text changes ("Hold..." -> "Release...!") once
    // armed, and the two strings differ in width - a fixed-width clear box
    // (sized for the longer string) avoids leaving old-text remnants at the
    // edges when it switches to the shorter one.
    if (progress > kComboLabelShowAt) {
        const int labelBoxW = 22 * LW * FP;
        tft.fillRect(WIDTH / 2 - labelBoxW / 2, barY - kComboLabelGap - 6, labelBoxW, LH * FP + 2, BGCOLOR);
        tft.setTextSize(FP);
        tft.setTextColor(frameColor, BGCOLOR);
        tft.drawCentreString(armed ? "Release to exit!" : "Hold UP+DOWN to exit",
                             WIDTH / 2, barY - kComboLabelGap, SMOOTH_FONT);
    }
}

// ---------------------------------------------------------------------------
// Menu loop / rendering
// ---------------------------------------------------------------------------

static void slideSubmenu(int fromIndex, int toIndex,
                         const std::vector<std::pair<std::string, std::function<void()>>>& options,
                         const String &system);

void loopOptions(const std::vector<std::pair<std::string, std::function<void()>>>& options,
                 bool bright, bool submenu, String subText) {
    if (options.empty()) return;

    bool redraw = true;
    int index = 0;
    feedActivity();

    while (1) {
        if (redraw) {
            if (submenu) drawSubmenu(index, options, subText);
            else drawOptions(index, options, FGCOLOR, BGCOLOR, subText);
            redraw = false;
        }

        checkScreenTimeout();
        drawComboProgressBar();

        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        if (checkPrevPress()) {
            if (consumeWakePress()) continue;
            int oldIndex = index;
            index = (index == 0) ? (int)options.size() - 1 : index - 1;
            if (submenu) { slideSubmenu(oldIndex, index, options, subText); redraw = false; }
            else redraw = true;
        }
        if (checkNextPress()) {
            if (consumeWakePress()) continue;
            int oldIndex = index;
            index++;
            if (index >= (int)options.size()) index = 0;
            if (submenu) { slideSubmenu(oldIndex, index, options, subText); redraw = false; }
            else redraw = true;
        }
        if (checkSelPress()) {
            if (consumeWakePress()) continue;
            options[index].second();
            break;
        }
        delay(10);
    }
}

void drawOptions(int index, const std::vector<std::pair<std::string, std::function<void()>>>& options,
                 uint16_t fgcolor, uint16_t bgcolor, const String& title) {
    if (options.empty()) return;

    int menuSize = options.size();
    if (menuSize > MAX_MENU_SIZE) menuSize = MAX_MENU_SIZE;

    int rectX = WIDTH * kMenuRectXRatio / 100;
    int rectW = WIDTH * kMenuRectWRatio / 100;
    int titleH = (title.length() > 0) ? 16 : 0;
    int rowHeight = FM * kMenuRowHeightMul + kMenuRowPadding;
    int startY = HEIGHT / 2 - (menuSize * rowHeight + titleH) / 2;

    tft.fillRoundRect(rectX, startY - 5, rectW, menuSize * rowHeight + titleH + 10, 5, bgcolor);

    if (title.length() > 0) {
        tft.setTextSize(FP);
        tft.setTextColor(fgcolor, bgcolor);
        tft.setCursor(rectX + (rectW - tft.textWidth(title)) / 2, startY + 2);
        tft.print(title);
    }

    tft.setTextSize(FM);
    int maxTextWidth = rectW - 15;
    int maxChars = (LW * FM > 0) ? maxTextWidth / (LW * FM) : maxTextWidth;

    for (int i = 0; i < menuSize; i++) {
        int y = startY + i * rowHeight;
        tft.setCursor(rectX + 5, y);
        tft.setTextColor(fgcolor, bgcolor);
        tft.print(i == index ? "> " : "  ");
        String item = String(options[i].first.c_str());
        tft.print(truncateText(item, maxChars));
    }

    tft.drawRoundRect(rectX, startY - 5 - titleH, rectW, menuSize * rowHeight + titleH + 10, 5, fgcolor);
}

static void drawSubmenuNeighbor(TFT_eSPI &gfx, int neighborIndex, int wrapIndex,
                                const std::vector<std::pair<std::string, std::function<void()>>>& options,
                                int y) {
    int menuSize = options.size();
    int idx = (neighborIndex >= 0 && neighborIndex < menuSize) ? neighborIndex : wrapIndex;

    gfx.setTextSize(FM);
    gfx.setTextColor(FGCOLOR - kDimTextOffset);
    gfx.drawCentreString(truncateText(String(options[idx].first.c_str()), kSubmenuTruncLong),
                         gfx.width() / 2, y, SMOOTH_FONT);
}

// The prev/focus/next carousel band only (no title, no border) - factored out
// so slideSubmenu() below can render two index states into sprites and slide
// between them, same technique as drawMenuContent()/slideMainMenu() use for
// the top-level menu. `yOffset` shifts the absolute y-coordinates used for
// the real screen (0) down to sprite-local ones (kSubmenuBandTop) when
// targeting an offscreen sprite that only covers the band below the title.
static void drawSubmenuCarousel(TFT_eSPI &gfx, int index,
                                const std::vector<std::pair<std::string, std::function<void()>>>& options,
                                int yOffset) {
    int menuSize = options.size();
    if (menuSize == 0) return;
    if (index < 0) index = 0;
    if (index >= menuSize) index = menuSize - 1;

    drawSubmenuNeighbor(gfx, index - 1, menuSize - 1, options, 42 - yOffset);

    gfx.setTextSize(FG);
    gfx.setTextColor(FGCOLOR);
    String focusedText = truncateText(String(options[index].first.c_str()), kSubmenuTruncFocus);
    int cx = gfx.width() / 2;
    gfx.drawCentreString(focusedText, cx, 67 - yOffset, SMOOTH_FONT);

    drawSubmenuNeighbor(gfx, index + 1, 0, options, 102 - yOffset);

    // Underline sized from the actually-displayed (truncated) text, not the
    // raw option string - using the untruncated length here could draw a line
    // far wider than the screen for any long label.
    gfx.drawFastHLine(cx - focusedText.length() * FG * LW / 2,
                      67 - yOffset + FG * LH, focusedText.length() * FG * LW, FGCOLOR);
}

namespace {
    constexpr int kSubmenuBandTop = 46; // just below the title strip
}

void drawSubmenu(int index, const std::vector<std::pair<std::string, std::function<void()>>>& options,
                 String system) {
    if (options.empty()) return;

    int menuSize = options.size();

    // Защита от выхода за границы вектора: раньше index использовался напрямую в
    // options[index] без проверки, и если бы сюда пришёл индекс >= menuSize или
    // отрицательный (например, из-за рассинхронизации состояния на стороне вызова),
    // это было бы неопределённым поведением/крашем. Теперь index всегда прижимается
    // к валидному диапазону перед использованием.
    if (index < 0) index = 0;
    if (index >= menuSize) index = menuSize - 1;

    drawMainBorder();
    tft.fillRect(6, 26, WIDTH - 12, 20, BGCOLOR);
    tft.fillRoundRect(6, 26, WIDTH - 12, HEIGHT - 32, 5, BGCOLOR);
    tft.setTextSize(FP);
    tft.setCursor(12, 30);
    tft.setTextColor(FGCOLOR);
    tft.println(system);

    drawSubmenuCarousel(tft, index, options, 0);

    if (menuSize > 0) {
        tft.fillRect(WIDTH - 5, index * HEIGHT / menuSize, 5, HEIGHT / menuSize, FGCOLOR);
    }
}

// Vertical swipe between two indices of the same drawSubmenu() carousel -
// Next slides content up (the previewed "next" item's slot rises into focus),
// Prev slides it down, matching the direction the static prev/next neighbor
// preview already implies. Title/border are drawn once up front and never
// touched again since the animated sprites are confined to the band below
// the title strip. Falls back to an instant redraw if sprite alloc fails.
static void slideSubmenu(int fromIndex, int toIndex,
                         const std::vector<std::pair<std::string, std::function<void()>>>& options,
                         const String &system) {
    int menuSize = options.size();
    if (menuSize == 0 || fromIndex == toIndex || !animationsEnabled) {
        drawSubmenu(toIndex, options, system);
        return;
    }

    drawMainBorder();
    tft.fillRect(6, 26, WIDTH - 12, 20, BGCOLOR);
    tft.setTextSize(FP);
    tft.setCursor(12, 30);
    tft.setTextColor(FGCOLOR);
    tft.println(system);

    int bandH = HEIGHT - 6 - kSubmenuBandTop; // down to the panel's bottom edge
    // Inset to the same x=6..WIDTH-6 margin drawSubmenu()'s own background
    // panel uses, and never full-width: a full-width sprite would blank the
    // border's left/right vertical edges as it's pushed each frame (they run
    // straight through this y-range), making the border itself appear to
    // flicker/move even though only text should be sliding.
    int bandX = 6, bandW = WIDTH - 12;

    TFT_eSprite oldSpr(&tft), newSpr(&tft);
    oldSpr.setColorDepth(16);
    newSpr.setColorDepth(16);
    bool ok = oldSpr.createSprite(bandW, bandH) != nullptr &&
             newSpr.createSprite(bandW, bandH) != nullptr;
    if (!ok) {
        oldSpr.deleteSprite();
        newSpr.deleteSprite();
        drawSubmenu(toIndex, options, system);
        return;
    }

    oldSpr.fillSprite(BGCOLOR);
    drawSubmenuCarousel(oldSpr, fromIndex, options, kSubmenuBandTop);
    newSpr.fillSprite(BGCOLOR);
    drawSubmenuCarousel(newSpr, toIndex, options, kSubmenuBandTop);

    int fwdDist = (toIndex - fromIndex + menuSize) % menuSize;
    int dir = (fwdDist <= menuSize / 2) ? 1 : -1; // +1 = Next (slides up), -1 = Prev (slides down)

    // Position indicator (right-edge strip, drawn by drawSubmenu() outside
    // the sliding band) used to stay frozen at the old index for the entire
    // slide and only snap to the real position in the final crisp redraw
    // after the animation finished - a visible mismatch against content that
    // was clearly already moving toward the new item. Jumping it to the
    // destination up front keeps it in sync with what's actually sliding.
    tft.fillRect(WIDTH - 5, 0, 5, HEIGHT, BGCOLOR);
    tft.fillRect(WIDTH - 5, toIndex * HEIGHT / menuSize, 5, HEIGHT / menuSize, FGCOLOR);

    static uint32_t lastSlideMs = 0;
    uint32_t now = millis();
    bool rapid = (now - lastSlideMs) < 350;
    lastSlideMs = now;
    // Roughly the same total duration as before, but nearly double the frame
    // count with an ease-out curve - the old 5/10-step linear version moved
    // in a few large, equal jumps that read as strobing rather than sliding.
    int steps = rapid ? 9 : 18;
    int stepDelayMs = rapid ? 4 : 7;

    // Clip all pushSprite() writes to the band itself so the sliding content
    // is cropped at the title strip instead of painting over it - cheaper and
    // flicker-free compared to redrawing the border/title on top every frame.
    tft.setViewport(bandX, kSubmenuBandTop, bandW, bandH);
    for (int s = 1; s <= steps; s++) {
        int off = (int)(bandH * easeOutCubic((float)s / steps));
        oldSpr.pushSprite(0, -dir * off);
        newSpr.pushSprite(0, dir * (bandH - off));
        delay(stepDelayMs);
    }
    tft.resetViewport();

    oldSpr.deleteSprite();
    newSpr.deleteSprite();
    drawSubmenu(toIndex, options, system); // crisp final frame, also redraws the scroll indicator
}

// ---------------------------------------------------------------------------
// Chrome: borders, status icons, battery
// ---------------------------------------------------------------------------

// Status-row WiFi indicator: 4 ascending bars, same visual language as
// drawSignalBars() (WiFi Net Info / BLE detail screens) instead of the round
// "dot + arcs" glyph used for the WiFi menu icon - shows actual signal
// strength instead of a fixed blob. All 4 bars sit at the same dim/unlit
// shade while disconnected (no signal to show), so "off" reads as genuinely
// off rather than the whole icon fading toward the background like a
// half-rendered transparency.
static void drawWifiStatusIcon(int x, int y) {
    int lit = wifiConnected ? signalBarsLit(WiFi.RSSI()) : 0;
    uint16_t dim = blend565(BGCOLOR, FGCOLOR, 45);
    for (int i = 0; i < 4; i++) {
        int barH = 4 + i * 4; // 4,8,12,16
        int barX = x + i * 6;
        int barY = y + (16 - barH);
        tft.fillRect(barX, barY, 4, barH, (i < lit) ? FGCOLOR : dim);
    }
}

void drawMainBorder() {
    tft.fillScreen(BGCOLOR);
    // Status row is just the WiFi signal bars and battery now - no clock/
    // brand text taking up the top-left corner.
    drawWifiStatusIcon(WIDTH - 66, 8);
    drawBatteryStatus();
    tft.drawRoundRect(5, 5, WIDTH - 10, HEIGHT - 10, 5, FGCOLOR);
    tft.drawLine(5, 25, WIDTH - 6, 25, FGCOLOR);
}

void drawWifi(int x, int y) { drawWifi(tft, x, y); }
void drawWifi(TFT_eSPI &gfx, int x, int y) {
    gfx.fillCircle(40 + x, 60 + y, 6, FGCOLOR);
    gfx.drawArc(40 + x, 60 + y, 26, 20, 130, 230, FGCOLOR, BGCOLOR);
    gfx.drawArc(40 + x, 60 + y, 46, 40, 130, 230, FGCOLOR, BGCOLOR);
}

void drawWifiSmall(int x, int y) { drawWifiSmall(tft, x, y, FGCOLOR); }
void drawWifiSmall(TFT_eSPI &gfx, int x, int y) { drawWifiSmall(gfx, x, y, FGCOLOR); }
void drawWifiSmall(TFT_eSPI &gfx, int x, int y, uint16_t color) {
    gfx.fillCircle(x + 8, y + 12, 2, color);
    gfx.drawSmoothArc(x + 8, y + 12, 5, 7, 130, 230, color, BGCOLOR, true);
    gfx.drawSmoothArc(x + 8, y + 12, 11, 13, 130, 230, color, BGCOLOR, true);
}

void drawBLE(int x, int y) { drawBLE(tft, x, y); }
void drawBLE(TFT_eSPI &gfx, int x, int y) {
    gfx.drawWideLine(40 + x, 53 + y, 2 + x, 26 + y, 3, FGCOLOR, BGCOLOR);
    gfx.drawWideLine(40 + x, 26 + y, 2 + x, 53 + y, 3, FGCOLOR, BGCOLOR);
    gfx.fillTriangle(40 + x, 26 + y, 20 + x, 40 + y, 20 + x, 12 + y, FGCOLOR);
    gfx.fillTriangle(40 + x, 53 + y, 20 + x, 40 + y, 20 + x, 68 + y, FGCOLOR);
}

void drawGame(int x, int y) { drawGame(tft, x, y); }
void drawGame(TFT_eSPI &gfx, int x, int y) {
    gfx.fillRect(x, y, kIconSize, kIconSize, BGCOLOR);
    int bodyW = 70, bodyH = 34;
    int bodyX = x + 5, bodyY = y + 30;
    gfx.fillRoundRect(bodyX, bodyY, bodyW, bodyH, 14, BGCOLOR);
    gfx.drawRoundRect(bodyX, bodyY, bodyW, bodyH, 14, FGCOLOR);
    // D-pad (left side, plus-shape)
    int dpx = bodyX + 16, dpy = bodyY + 17;
    gfx.fillRect(dpx - 2, dpy - 8, 4, 16, FGCOLOR);
    gfx.fillRect(dpx - 8, dpy - 2, 16, 4, FGCOLOR);
    // Action buttons (right side)
    gfx.fillCircle(bodyX + 48, bodyY + 11, 4, FGCOLOR);
    gfx.fillCircle(bodyX + 58, bodyY + 20, 4, FGCOLOR);
}

void drawOther(int x, int y) { drawOther(tft, x, y); }
void drawOther(TFT_eSPI &gfx, int x, int y) {
    gfx.fillCircle(40 + x, 40 + y, 7, FGCOLOR);
    gfx.drawArc(40 + x, 40 + y, 18, 15, 0, 340, FGCOLOR, BGCOLOR);
    gfx.drawArc(40 + x, 40 + y, 25, 22, 20, 360, FGCOLOR, BGCOLOR);
}

void drawCfg(int x, int y) { drawCfg(tft, x, y); }
void drawCfg(TFT_eSPI &gfx, int x, int y) {
    for (int i = 0; i < 6; i++) {
        gfx.drawArc(40 + x, 40 + y, 30, 20, 15 + 60 * i, 45 + 60 * i, FGCOLOR, BGCOLOR);
    }
    gfx.drawArc(40 + x, 40 + y, 22, 8, 0, 360, FGCOLOR, BGCOLOR);
}

void drawNrf(int x, int y) { drawNrf(tft, x, y); }
void drawNrf(TFT_eSPI &gfx, int x, int y) {
    gfx.fillRect(x, y, kIconSize, kIconSize, BGCOLOR);
    int caseW = 50, caseH = 40;
    int caseX = x + 15, caseY = y + 30;
    gfx.drawRect(caseX, caseY, caseW, caseH, FGCOLOR);
    gfx.drawRect(caseX + 2, caseY + 2, caseW - 4, caseH - 4, FGCOLOR);
    gfx.fillRect(caseX + caseW, caseY + caseH / 2 - 3, 8, 6, FGCOLOR);
    gfx.fillRoundRect(caseX + caseW + 8, caseY + 5, 6, caseH - 10, 3, FGCOLOR);
    for (int row = 1; row <= 4; row++) {
        int cy = caseY + row * caseH / 5;
        gfx.fillCircle(caseX + caseW / 6, cy, 2, FGCOLOR);
        gfx.fillCircle(caseX + caseW / 3, cy, 2, FGCOLOR);
    }
    gfx.fillRect(caseX + caseW - 14, caseY + caseH / 2 - 3, 6, 6, FGCOLOR);
}

void drawSys(int x, int y) { drawSys(tft, x, y); }
void drawSys(TFT_eSPI &gfx, int x, int y) {
    gfx.fillRect(x + 24, y + 20, 52, 52, BGCOLOR);
    gfx.drawCircle(40 + x, 40 + y, 20, FGCOLOR);
    gfx.setTextSize(FG);
    gfx.setTextColor(FGCOLOR);
    gfx.setCursor(40 + x - 5, 40 + y - 8);
    gfx.print("i");
}

static void drawIconByType(TFT_eSPI &gfx, IconType type, int x, int y) {
    switch (type) {
        case IconType::WiFi:   drawWifi(gfx, x, y);   break;
        case IconType::BLE:    drawBLE(gfx, x, y);    break;
        case IconType::Game:   drawGame(gfx, x, y);   break;
        case IconType::Other:  drawOther(gfx, x, y);  break;
        case IconType::Config: drawCfg(gfx, x, y);    break;
        case IconType::NRF:    drawNrf(gfx, x, y);    break;
        case IconType::System: drawSys(gfx, x, y);    break;
    }
}

namespace {
    const char* kMenuTexts[] = { "WiFi", "BLE", "Game", "Others", "Config", "NRF", "System" };
    const IconType kMenuIcons[] = {
        IconType::WiFi, IconType::BLE, IconType::Game,
        IconType::Other, IconType::Config, IconType::NRF, IconType::System
    };
    constexpr int kMenuCount = sizeof(kMenuIcons) / sizeof(kMenuIcons[0]);
}

// Draws icon + label + nav arrows for one main-menu tab onto `gfx` (either the
// real tft or an offscreen content sprite used by slideMainMenu() below).
// `yOffset` is 0 for the real screen (absolute coordinates) or the content
// band's top (26) when targeting a sprite that only covers y>=26, so the same
// layout math produces correct sprite-local coordinates either way.
static void drawMenuContent(TFT_eSPI &gfx, int index, int yOffset) {
    if (index < 0 || index >= kMenuCount) return;

    gfx.setTextSize(FG);
    drawIconByType(gfx, kMenuIcons[index], kIconOriginX, kIconOriginY - yOffset);

    gfx.setTextSize(FM);
    gfx.drawCentreString(kMenuTexts[index], WIDTH / 2, HEIGHT - (LH * FM + 10) - yOffset, SMOOTH_FONT);
    gfx.setTextSize(FG);
    gfx.drawChar('<', 10, HEIGHT / 2 + 10 - yOffset);
    gfx.drawChar('>', WIDTH - (LW * FG + 10), HEIGHT / 2 + 10 - yOffset);
}

void drawMainMenu(int index) {
    if (index < 0 || index >= kMenuCount) return;
    drawMainBorder();
    drawMenuContent(tft, index, 0);
}

// Horizontal swipe between two main-menu tabs: renders both tabs' content
// into offscreen sprites and slides them across the content band (below the
// static border/clock/battery chrome, which drawMainBorder() draws once up
// front and never gets touched again since both sprites are pushed at y=26,
// same as every other content-sprite screen in this app). Falls back to an
// instant redraw if either sprite allocation fails.
void slideMainMenu(int fromIndex, int toIndex) {
    if (fromIndex < 0 || fromIndex >= kMenuCount || toIndex < 0 || toIndex >= kMenuCount ||
        fromIndex == toIndex || !animationsEnabled) {
        drawMainMenu(toIndex);
        return;
    }

    drawMainBorder();

    int h = HEIGHT - 26;
    TFT_eSprite oldSpr(&tft), newSpr(&tft);
    oldSpr.setColorDepth(16);
    newSpr.setColorDepth(16);
    bool ok = oldSpr.createSprite(WIDTH, h) != nullptr && newSpr.createSprite(WIDTH, h) != nullptr;
    if (!ok) {
        oldSpr.deleteSprite();
        newSpr.deleteSprite();
        drawMainMenu(toIndex);
        return;
    }

    oldSpr.fillSprite(BGCOLOR);
    drawMenuContent(oldSpr, fromIndex, 26);
    newSpr.fillSprite(BGCOLOR);
    drawMenuContent(newSpr, toIndex, 26);

    // Shortest-path direction: also correctly matches Prev/Next intent across
    // the wraparound (e.g. Prev from tab 0 to the last tab is a "backward"
    // motion even though the raw index delta looks like a big forward jump).
    int fwdDist = (toIndex - fromIndex + kMenuCount) % kMenuCount;
    int dir = (fwdDist <= kMenuCount / 2) ? 1 : -1;

    // Mashing Prev/Next back-to-back plays each subsequent slide faster,
    // instead of forcing the same ~150ms animation on every single step when
    // the user is clearly flicking through several tabs in a row.
    static uint32_t lastSlideMs = 0;
    uint32_t now = millis();
    bool rapid = (now - lastSlideMs) < 350;
    lastSlideMs = now;
    // Roughly the same total duration as before, but nearly double the frame
    // count - the old 5/10-step linear version moved in a few large, equal
    // jumps that read as strobing rather than motion.
    int steps = rapid ? 9 : 18;
    int stepDelayMs = rapid ? 4 : 7;

    // The border rect drawMainBorder() drew spans the *whole* screen (y=5 to
    // ~123), not just the header row - its left/right sides and bottom edge
    // run straight through the y=26..128 band the content sprites blank and
    // repaint every frame, which erased/redrew those edges as the sprites
    // slid past them ("the frame moves"). Redrawing the border on top after
    // every frame keeps it pinned regardless of where the sprites currently
    // sit.
    for (int s = 1; s <= steps; s++) {
        int off = (int)(WIDTH * easeOutCubic((float)s / steps));
        oldSpr.pushSprite(-dir * off, 26);
        newSpr.pushSprite(dir * (WIDTH - off), 26);
        tft.drawRoundRect(5, 5, WIDTH - 10, HEIGHT - 10, 5, FGCOLOR);
        delay(stepDelayMs);
    }

    oldSpr.deleteSprite();
    newSpr.deleteSprite();
    drawMainMenu(toIndex); // crisp final frame, also refreshes clock/battery
}

int getBattery() {
#ifdef BATTERY_PIN
    long raw = 0;
    for (int i = 0; i < kBatteryAdcSamples; i++) {
        raw += analogRead(BATTERY_PIN);
        delayMicroseconds(100);
    }
    raw /= kBatteryAdcSamples;

    float voltage = (raw / (float)kBatteryAdcMax) * kBatteryAdcRefVoltage * kBatteryAdcCorrection;
    voltage *= kBatteryDividerRatio;

    int percent = (int)((voltage - kBatteryMinVoltage) * 100 / (kBatteryMaxVoltage - kBatteryMinVoltage));
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    return percent;
#else
    return 100;
#endif
}

void drawBatteryStatus() {
    int bat = getBattery();
    // Theme color at normal levels; only flips to red as a genuine low-charge
    // warning (same <15% threshold as the periodic "Low battery" toast in
    // main.cpp) - not decoration, so it stays outside the "always follow the
    // theme" rule the rest of the chrome follows.
    uint16_t col = (bat < 15) ? TFT_RED : FGCOLOR;

    tft.drawRoundRect(WIDTH - 42, 7, kBatteryBoxW, kBatteryBoxH, 2, col);
    tft.setTextSize(FP);
    tft.setTextColor(col, BGCOLOR);
    tft.drawRightString(String(bat) + "%", WIDTH - 45, 12, 1);
    tft.fillRoundRect(WIDTH - 40, 9, kBatteryFillW * bat / 100, kBatteryFillH, 2, col);
    tft.drawLine(WIDTH - 30, 9, WIDTH - 30, 9 + kBatteryFillH, BGCOLOR);
    tft.drawLine(WIDTH - 20, 9, WIDTH - 20, 9 + kBatteryFillH, BGCOLOR);
}

// ---------------------------------------------------------------------------
// Clock screen
// ---------------------------------------------------------------------------

static void drawClockHand(int cx, int cy, float angleDeg, float length, uint16_t color) {
    float rad = angleDeg * PI / 180.0f;
    int x = cx + (int)(sin(rad) * length);
    int y = cy - (int)(cos(rad) * length);
    tft.drawLine(cx, cy, x, y, color);
}

void drawClock() {
    tft.fillScreen(BGCOLOR);
    drawMainBorder();

    int centerX = WIDTH / 2;
    int centerY = HEIGHT / 2 + 10;
    int radius = 45;

    tft.drawCircle(centerX, centerY, radius, FGCOLOR);
    for (int i = 0; i < 12; i++) {
        float angle = i * 30 * PI / 180;
        int x1 = centerX + sin(angle) * (radius - 8);
        int y1 = centerY - cos(angle) * (radius - 8);
        int x2 = centerX + sin(angle) * radius;
        int y2 = centerY - cos(angle) * radius;
        tft.drawLine(x1, y1, x2, y2, FGCOLOR);
    }

    feedActivity();
    int prevH = -1, prevM = -1, prevS = -1;

    while (true) {
        runClockLoop();

        int h, m, s;
        getClockTime(h, m, s);

        if (h != prevH || m != prevM || s != prevS) {
            tft.fillCircle(centerX, centerY, radius - kHandEraseInset, BGCOLOR);

            drawClockHand(centerX, centerY, (h % 12) * 30 + m * 0.5f, radius * kHourHandRatio, FGCOLOR);
            drawClockHand(centerX, centerY, m * 6, radius * kMinuteHandRatio, FGCOLOR);
            drawClockHand(centerX, centerY, s * 6, (float)(radius - kSecondHandInset), TFT_RED);
            tft.fillCircle(centerX, centerY, 3, FGCOLOR);

            tft.setTextColor(FGCOLOR, BGCOLOR);
            if (clock_set) {
                char buf[9];
                snprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, m, s);
                tft.setTextSize(FG);
                tft.drawCentreString(buf, centerX, centerY + radius + 10, SMOOTH_FONT);
            } else {
                tft.setTextSize(FP);
                tft.drawCentreString("Time not set", centerX, centerY + radius + 10, SMOOTH_FONT);
            }

            prevH = h;
            prevM = m;
            prevS = s;
        }

        drawComboProgressBar();

        if (checkEscPress() || checkPrevPress() || checkNextPress() || checkSelPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        delay(kClockTickMs);
    }
}

void drawSetTime(int hour, int minute, int field) {
    drawMainBorder();
    tft.fillRect(6, 26, WIDTH - 12, 20, BGCOLOR);
    tft.fillRoundRect(6, 26, WIDTH - 12, HEIGHT - 32, 5, BGCOLOR);
    tft.setTextSize(FP);
    tft.setCursor(12, 30);
    tft.setTextColor(FGCOLOR);
    tft.println("Set Time");

    char hbuf[3], mbuf[3];
    snprintf(hbuf, sizeof(hbuf), "%02d", hour);
    snprintf(mbuf, sizeof(mbuf), "%02d", minute);

    int totalW = 5 * FG * LW;
    int x = WIDTH / 2 - totalW / 2;
    int y = HEIGHT / 2 - (FG * LH) / 2;

    tft.setTextSize(FG);

    tft.setTextColor(field == 0 ? BGCOLOR : FGCOLOR, field == 0 ? FGCOLOR : BGCOLOR);
    tft.setCursor(x, y);
    tft.print(hbuf);

    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.print(":");

    tft.setTextColor(field == 1 ? BGCOLOR : FGCOLOR, field == 1 ? FGCOLOR : BGCOLOR);
    tft.print(mbuf);

    tft.setTextSize(FP);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.drawCentreString("Prev/Next: adjust  Sel: confirm", WIDTH / 2, HEIGHT - 22, SMOOTH_FONT);
}