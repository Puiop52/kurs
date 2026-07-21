#include "mykeyboard.h"
#include "display.h"      // для tft, цветов, drawComboProgressBar
#include "settings.h"     // для noteActivity() (сброс таймера гашения экрана)

// ---------------------------------------------------------------------------
// Инициализация пинов с подтяжкой
// ---------------------------------------------------------------------------
void initButtons() {
    pinMode(UP_BTN, INPUT_PULLUP);
    pinMode(DW_BTN, INPUT_PULLUP);
    pinMode(SEL_BTN, INPUT_PULLUP);
}

// ---------------------------------------------------------------------------
// Внутренние константы и состояние
// ---------------------------------------------------------------------------
namespace {

constexpr unsigned long DEBOUNCE_MS     = 50;    // подавление дребезга
constexpr unsigned long MIN_PRESS_MS    = 15;    // мин. удержание для одиночного нажатия
constexpr unsigned long COMBO_HOLD_MS   = 1000;  // 1 секунда для выхода

struct ButtonState {
    uint8_t pin;
    unsigned long lastChangeTime;
    bool lastLevel;
    bool handled;
    unsigned long pressStart;
    bool stable;
};

ButtonState btn[3] = {
    {UP_BTN,  0, HIGH, false, 0, false},
    {DW_BTN,  0, HIGH, false, 0, false},
    {SEL_BTN, 0, HIGH, false, 0, false}
};

// Двойное чтение с фильтрацией выбросов
bool readStable(uint8_t pin) {
    bool first = digitalRead(pin);
    delayMicroseconds(100);
    bool second = digitalRead(pin);
    return (first == second) ? first : HIGH;
}

// Debounce для одиночной кнопки.
//
// ВАЖНО (исправление бага): раньше долгое удержание одной кнопки (>= COMBO_HOLD_MS)
// молча выставляло b.handled = true ещё во время удержания (cur == LOW), из-за чего
// после отпускания кнопки короткое-нажатие-ветка (cur == HIGH) уже не срабатывала —
// нажатие полностью "проглатывалось" и не долетало до вызывающего кода.
// Теперь handled на LOW-стороне не выставляется: решение о том, что считать нажатием,
// принимается только один раз, в момент отпускания кнопки (cur == HIGH).
bool debounce(ButtonState &b) {
    bool cur = readStable(b.pin);

    if (cur != b.lastLevel) {
        b.lastChangeTime = millis();
        b.lastLevel = cur;
        b.stable = false;
        if (cur == LOW) {
            b.pressStart = millis();
            b.handled = false;
        }
    }

    if (!b.stable && (millis() - b.lastChangeTime >= DEBOUNCE_MS)) {
        b.stable = true;
    }

    // Кнопка отпущена и стабильна — это единственное место, где принимается решение.
    if (b.stable && cur == HIGH && !b.handled && b.pressStart != 0) {
        unsigned long hold = millis() - b.pressStart;
        b.handled = true; // помечаем обработанным независимо от исхода, чтобы не сработать повторно

        // Короткое удержание (не часть комбо, не случайный дребезг) — валидное нажатие.
        // Длинные удержания (>= COMBO_HOLD_MS) не порождают отдельное действие: они уже
        // могли быть использованы как комбо-выход (см. checkEscPress) или как простое
        // "передержал кнопку" — сознательно не триггерим одиночное нажатие в этом случае,
        // но теперь это явное, документированное поведение, а не побочный эффект бага.
        if (hold >= MIN_PRESS_MS && hold < COMBO_HOLD_MS) {
            noteActivity();
            return true;
        }
    }

    return false;
}

// Комбинация UP+DOWN
unsigned long comboTimer = 0;
bool comboActive  = false;
bool comboFired   = false;

} // namespace

// ---------------------- Публичные функции ----------------------
bool checkPrevPress() { return debounce(btn[0]); }
bool checkNextPress() { return debounce(btn[1]); }
bool checkSelPress()  { return debounce(btn[2]); }

bool isPrevHeld() { return readStable(UP_BTN) == LOW; }
bool isNextHeld() { return readStable(DW_BTN) == LOW; }

namespace {
    constexpr unsigned long SEL_HOLD_MS = 700;
    unsigned long selHoldTimer = 0;
    bool selHoldActive = false;
    bool selHoldFired  = false;
}

// Single-button long-hold (Sel only), mirroring checkEscPress()'s combo
// pattern: fires once when the hold threshold is crossed, and marks the
// button "handled" so the eventual release doesn't ALSO fire a normal
// checkSelPress() short-press action for the same physical press.
bool checkSelHold() {
    bool down = (readStable(SEL_BTN) == LOW);

    if (down && !selHoldActive) {
        selHoldTimer = millis();
        selHoldActive = true;
        selHoldFired = false;
        return false;
    }
    if (!down && selHoldActive) {
        selHoldActive = false;
        selHoldFired = false;
        return false;
    }
    if (selHoldActive && !selHoldFired && millis() - selHoldTimer >= SEL_HOLD_MS) {
        selHoldFired = true;
        btn[2].handled = true;
        noteActivity();
        return true;
    }
    return false;
}

bool checkEscPress() {
    bool up   = (readStable(UP_BTN) == LOW);
    bool down = (readStable(DW_BTN) == LOW);
    bool both = up && down;

    if (both && !comboActive) {
        comboTimer = millis();
        comboActive = true;
        comboFired = false;
        return false;
    }

    if (!both && comboActive) {
        comboActive = false;
        comboFired = false;
        btn[0].handled = true;
        btn[1].handled = true;
        return false;
    }

    if (comboActive && !comboFired && millis() - comboTimer >= COMBO_HOLD_MS) {
        comboFired = true;
        comboActive = false;
        btn[0].handled = true;
        btn[1].handled = true;
        noteActivity();
        return true;
    }
    return false;
}

bool isComboHeld() {
    return comboActive;
}

float getComboProgress() {
    if (!comboActive) return 0.0f;
    unsigned long elapsed = millis() - comboTimer;
    if (elapsed >= COMBO_HOLD_MS) return 1.0f;
    return (float)elapsed / COMBO_HOLD_MS;
}

void resetComboState() {
    comboActive = false;
    comboFired  = false;
}

// ---------------------------------------------------------------------------
// On-screen keyboard - a real QWERTY-style grid (every key visible at once,
// current key highlighted) instead of cycling one giant character at a time
// through a flat alphabetical list. Hold Prev/Next to fast-scroll across the
// grid instead of tapping one step at a time. Optional password masking with
// a brief last-character reveal, like a phone keyboard. Rendered into a
// full-screen sprite every tick for flicker-free redraw (needed for the
// blinking cursor and the timed mask reveal to look smooth).
// ---------------------------------------------------------------------------
namespace {

constexpr const char* kRows[] = {
    "qwertyuiop",
    "asdfghjkl",
    "zxcvbnm",
    "0123456789",
    " .,-_@:/",
};
constexpr int kRowCount = sizeof(kRows) / sizeof(kRows[0]);

int rowLen(int r) { return (int)strlen(kRows[r]); }

int computeCharsetLen() {
    int n = 0;
    for (int r = 0; r < kRowCount; r++) n += rowLen(r);
    return n;
}

const int kCharsetLen   = computeCharsetLen();
const int kBackspaceKey = kCharsetLen;
const int kDoneKey      = kCharsetLen + 1;
const int kKeyCount     = kCharsetLen + 2;

char charAt(int flatIndex) {
    for (int r = 0; r < kRowCount; r++) {
        int len = rowLen(r);
        if (flatIndex < len) return kRows[r][flatIndex];
        flatIndex -= len;
    }
    return '?'; // unreachable for a valid flatIndex < kCharsetLen
}

// Maps a flat key index to its (row, col) for rendering. The virtual "action
// row" (DEL/OK) is row kRowCount: DEL at col 0, OK at col 1.
void keyRowCol(int flatIndex, int &rowOut, int &colOut) {
    if (flatIndex >= kCharsetLen) {
        rowOut = kRowCount;
        colOut = (flatIndex == kBackspaceKey) ? 0 : 1;
        return;
    }
    for (int r = 0; r < kRowCount; r++) {
        int len = rowLen(r);
        if (flatIndex < len) { rowOut = r; colOut = flatIndex; return; }
        flatIndex -= len;
    }
}

String limitDisplayLength(const String& text, int maxChars) {
    if ((int)text.length() <= maxChars) return text;
    if (maxChars <= 3) return text.substring(0, maxChars);
    return text.substring(0, maxChars - 3) + "...";
}

// Password masking: asterisks, with the just-typed character revealed
// briefly (500ms) before it's masked too - same convention phone keyboards
// use so you can catch typos without fully exposing the password.
String buildDisplayInput(const String &input, bool maskInput, uint32_t lastCharTypedAt) {
    if (!maskInput) return input;
    bool revealLast = input.length() > 0 && millis() - lastCharTypedAt < 500;
    String masked;
    for (int i = 0; i < (int)input.length(); i++) {
        masked += (revealLast && i == (int)input.length() - 1) ? input[i] : '*';
    }
    return masked;
}

// Hold-to-fast-scroll: fires once on initial press, then (after a short
// delay) repeatedly while held, speeding up the longer it's held - lets you
// reach any key quickly instead of tapping one step at a time.
struct RepeatState {
    bool wasHeld = false;
    uint32_t heldSince = 0;
    uint32_t lastRepeat = 0;
};

bool pollRepeat(bool held, RepeatState &st) {
    uint32_t now = millis();
    if (held && !st.wasHeld) {
        st.wasHeld = true;
        st.heldSince = now;
        st.lastRepeat = now;
        return true;
    }
    if (!held) { st.wasHeld = false; return false; }

    uint32_t heldFor = now - st.heldSince;
    uint32_t interval = (heldFor > 1500) ? 40 : (heldFor > 600 ? 80 : 160);
    if (heldFor > 250 && now - st.lastRepeat >= interval) {
        st.lastRepeat = now;
        return true;
    }
    return false;
}

void drawKeyboardScreen(TFT_eSprite &spr, const String &msg, const String &displayInput, int keyIndex) {
    spr.fillSprite(BGCOLOR);
    spr.setTextSize(FP);
    spr.setTextColor(FGCOLOR, BGCOLOR);

    spr.setCursor(4, 2);
    spr.print(limitDisplayLength(msg, (WIDTH - 8) / (LW * FP)));

    String shownInput = limitDisplayLength(displayInput, (WIDTH - 20) / (LW * FP));
    spr.setCursor(4, 14);
    spr.print("> ");
    spr.print(shownInput);
    if ((millis() / 500) % 2 == 0) { // blinking caret
        int cx = 4 + (2 + (int)shownInput.length()) * LW * FP;
        spr.fillRect(cx, 14, 2, 8, FGCOLOR);
    }

    constexpr int cellW = 12, cellH = 14, gridTop = 26;
    int rowSel, colSel;
    keyRowCol(keyIndex, rowSel, colSel);
    uint16_t dim = blend565(BGCOLOR, FGCOLOR, 45);

    for (int r = 0; r < kRowCount; r++) {
        int len = rowLen(r);
        int rowX = (WIDTH - len * cellW) / 2;
        int y = gridTop + r * cellH;

        for (int c = 0; c < len; c++) {
            bool sel = (r == rowSel && c == colSel);
            int x = rowX + c * cellW;
            if (sel) spr.fillRoundRect(x + 1, y, cellW - 2, cellH - 2, 3, FGCOLOR);
            spr.setTextColor(sel ? BGCOLOR : FGCOLOR, sel ? FGCOLOR : BGCOLOR);
            char ch = kRows[r][c];
            spr.drawCentreString(ch == ' ' ? String("_") : String(ch), x + cellW / 2, y + 3, SMOOTH_FONT);
        }
    }

    // Action row: DEL / OK, styled as distinct pill buttons.
    int actionY = gridTop + kRowCount * cellH + 2;
    bool delSel = (rowSel == kRowCount && colSel == 0);
    bool okSel  = (rowSel == kRowCount && colSel == 1);
    constexpr int btnW = 50, btnH = 14, gap = 8;
    int startX = (WIDTH - (btnW * 2 + gap)) / 2;

    spr.fillRoundRect(startX, actionY, btnW, btnH, 4, delSel ? TFT_RED : dim);
    spr.setTextColor(delSel ? TFT_WHITE : FGCOLOR, delSel ? TFT_RED : dim);
    spr.drawCentreString("DEL", startX + btnW / 2, actionY + 3, SMOOTH_FONT);

    int okX = startX + btnW + gap;
    spr.fillRoundRect(okX, actionY, btnW, btnH, 4, okSel ? TFT_GREEN : dim);
    spr.setTextColor(okSel ? BGCOLOR : FGCOLOR, okSel ? TFT_GREEN : dim);
    spr.drawCentreString("OK", okX + btnW / 2, actionY + 3, SMOOTH_FONT);

    spr.setTextColor(dim, BGCOLOR);
    spr.drawCentreString("Hold: fast scroll", WIDTH / 2, HEIGHT - 10, SMOOTH_FONT);
}

} // namespace

String keyboard(String mytext, int maxSize, String msg, bool maskInput) {
    String input = mytext;
    int keyIndex = 0;
    uint32_t lastCharTypedAt = 0;
    RepeatState prevRepeat, nextRepeat;

    TFT_eSprite spr = TFT_eSprite(&tft);
    spr.setColorDepth(16);
    bool hasSprite = spr.createSprite(WIDTH, HEIGHT) != nullptr;

    feedActivity();

    while (true) {
        checkScreenTimeout();

        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            if (hasSprite) spr.deleteSprite();
            return mytext;
        }

        bool prevHeld = isPrevHeld();
        bool nextHeld = isNextHeld();
        if (!(prevHeld && nextHeld)) { // both held at once = combo-exit in progress, don't also scroll
            bool prevFire = pollRepeat(prevHeld, prevRepeat);
            bool nextFire = pollRepeat(nextHeld, nextRepeat);
            if ((prevFire || nextFire) && !consumeWakePress()) {
                if (prevFire) keyIndex = (keyIndex - 1 + kKeyCount) % kKeyCount;
                if (nextFire) keyIndex = (keyIndex + 1) % kKeyCount;
            }
        }

        if (checkSelPress() && !consumeWakePress()) {
            if (keyIndex == kDoneKey) {
                break;
            } else if (keyIndex == kBackspaceKey) {
                if (input.length() > 0) input.remove(input.length() - 1);
            } else if ((int)input.length() < maxSize) {
                input += charAt(keyIndex);
                lastCharTypedAt = millis();
            }
        }

        if (hasSprite) {
            drawKeyboardScreen(spr, msg, buildDisplayInput(input, maskInput, lastCharTypedAt), keyIndex);
            spr.pushSprite(0, 0);
        }

        drawComboProgressBar();
        delay(20);
    }

    if (hasSprite) spr.deleteSprite();
    return input;
}