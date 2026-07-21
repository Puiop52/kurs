#include "screensaver.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"

// ---------------------------------------------------------------------------
// Matrix digital rain - a green cascading-character screensaver, because a
// hacking multi-tool without one felt like a missed opportunity. Green is
// hardcoded rather than theme-tied (like Snake's food or the boot screen's
// GO! text) - the whole point is the iconic Matrix look, which a pink or
// orange theme would undercut.
// ---------------------------------------------------------------------------
namespace {
    constexpr int MATRIX_CELL  = 8;
    constexpr int MATRIX_COLS  = 128 / MATRIX_CELL;
    constexpr int MATRIX_TRAIL = 12;

    constexpr char kCharset[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
}

static char randomMatrixChar() {
    return kCharset[random(sizeof(kCharset) - 1)];
}

void matrixRainScreensaver() {
    TFT_eSprite spr = TFT_eSprite(&tft);
    spr.setColorDepth(16);
    if (spr.createSprite(WIDTH, HEIGHT) == nullptr) return;

    float headY[MATRIX_COLS];
    float speed[MATRIX_COLS];
    char trail[MATRIX_COLS][MATRIX_TRAIL];

    randomSeed(micros());
    for (int c = 0; c < MATRIX_COLS; c++) {
        headY[c] = (float)(-random(0, HEIGHT));
        speed[c] = 0.6f + random(0, 100) / 100.0f * 1.4f;
        for (int t = 0; t < MATRIX_TRAIL; t++) trail[c][t] = randomMatrixChar();
    }

    feedActivity();
    uint32_t lastCharRefresh = 0;

    while (true) {
        checkScreenTimeout();
        if (checkEscPress() || checkPrevPress() || checkNextPress() || checkSelPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        spr.fillSprite(TFT_BLACK);
        spr.setTextSize(1);

        for (int c = 0; c < MATRIX_COLS; c++) {
            headY[c] += speed[c];
            if (headY[c] - MATRIX_TRAIL * MATRIX_CELL > HEIGHT) {
                headY[c] = (float)(-random(0, 60));
                speed[c] = 0.6f + random(0, 100) / 100.0f * 1.4f;
            }

            int x = c * MATRIX_CELL;
            for (int t = 0; t < MATRIX_TRAIL; t++) {
                int y = (int)headY[c] - t * MATRIX_CELL;
                if (y < 0 || y >= HEIGHT) continue;

                uint16_t col = (t == 0) ? TFT_WHITE
                                        : blend565(TFT_BLACK, TFT_GREEN, (uint8_t)(220 - t * (220 / MATRIX_TRAIL)));
                spr.setTextColor(col, TFT_BLACK);
                spr.drawChar(trail[c][t], x, y);
            }
        }

        uint32_t now = millis();
        if (now - lastCharRefresh > 150) {
            lastCharRefresh = now;
            for (int c = 0; c < MATRIX_COLS; c++) trail[c][random(MATRIX_TRAIL)] = randomMatrixChar();
        }

        spr.pushSprite(0, 0);
        delay(40);
    }

    spr.deleteSprite();
}
