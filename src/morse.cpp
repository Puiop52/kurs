#include "morse.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"
#include "globals.h"

// ---------------------------------------------------------------------------
// Types a message, then blinks it out on the backlight in real International
// Morse Code timing - dot = 1 unit, dash = 3 units, gap between symbols in a
// letter = 1 unit, gap between letters = 3 units, gap between words = 7 units.
// Drives the backlight pin directly with analogWrite(0)/analogWrite(255)
// instead of setBrightness() - setBrightness() enforces a MINBRIGHT floor
// (screen never goes fully black for normal use), which would make the "off"
// half of each blink too dim to read as off. Restores the saved brightness
// with getBrightness() when done, same as flashlightMode().
// ---------------------------------------------------------------------------

namespace {
    constexpr int kUnitMs      = 160;
    constexpr int kMaxMsgLen   = 40;

    const char* morseFor(char c) {
        switch (toupper(c)) {
            case 'A': return ".-";     case 'B': return "-...";
            case 'C': return "-.-.";   case 'D': return "-..";
            case 'E': return ".";      case 'F': return "..-.";
            case 'G': return "--.";    case 'H': return "....";
            case 'I': return "..";     case 'J': return ".---";
            case 'K': return "-.-";    case 'L': return ".-..";
            case 'M': return "--";     case 'N': return "-.";
            case 'O': return "---";    case 'P': return ".--.";
            case 'Q': return "--.-";   case 'R': return ".-.";
            case 'S': return "...";    case 'T': return "-";
            case 'U': return "..-";    case 'V': return "...-";
            case 'W': return ".--";    case 'X': return "-..-";
            case 'Y': return "-.--";   case 'Z': return "--..";
            case '0': return "-----";  case '1': return ".----";
            case '2': return "..---";  case '3': return "...--";
            case '4': return "....-";  case '5': return ".....";
            case '6': return "-....";  case '7': return "--...";
            case '8': return "---..";  case '9': return "----.";
            default:  return nullptr; // unsupported char: skipped, not buzzed
        }
    }
}

// Polls for an abort (Esc/Prev) during a wait instead of a blind delay(), so
// a long message can always be cut short. Returns true if the user aborted.
static bool waitOrAbort(uint32_t ms) {
    uint32_t start = millis();
    while (millis() - start < ms) {
        checkScreenTimeout();
        if (checkEscPress() || checkPrevPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            return true;
        }
        delay(8);
    }
    return false;
}

static void drawMorseState(const String &msg, int charIdx, const char *code, int symIdx, bool on) {
    drawMainBorder();
    tft.setTextSize(FP);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.drawCentreString(truncateText(msg, 20), WIDTH / 2, 30, SMOOTH_FONT);

    // Current letter, big, with the symbol currently lit underlined.
    if (charIdx >= 0 && charIdx < (int)msg.length()) {
        tft.setTextSize(FG);
        char big[2] = { (char)toupper(msg[charIdx]), 0 };
        tft.drawCentreString(big, WIDTH / 2, 46, SMOOTH_FONT);

        if (code) {
            tft.setTextSize(FP);
            int len = strlen(code);
            int cw = LW;
            int x0 = WIDTH / 2 - len * cw / 2;
            for (int i = 0; i < len; i++) {
                uint16_t c = (i == symIdx) ? FGCOLOR : blend565(BGCOLOR, FGCOLOR, 120);
                tft.setTextColor(c, BGCOLOR);
                tft.setCursor(x0 + i * cw, 70);
                tft.print(code[i]);
            }
        }
    }

    // Big on/off indicator - watchable even with the room lights up, where
    // the actual backlight dip is harder to notice.
    tft.fillCircle(WIDTH / 2, 100, 16, on ? FGCOLOR : blend565(BGCOLOR, FGCOLOR, 35));
}

static void playMorse(const String &msg) {
    feedActivity();
    analogWrite(BACKLIGHT_PIN, 255);

    for (int i = 0; i < (int)msg.length(); i++) {
        char c = msg[i];
        if (c == ' ') {
            drawMorseState(msg, i, nullptr, -1, false);
            if (waitOrAbort(kUnitMs * 7)) goto done;
            continue;
        }
        const char* code = morseFor(c);
        if (!code) continue;

        for (int s = 0; code[s]; s++) {
            drawMorseState(msg, i, code, s, true);
            analogWrite(BACKLIGHT_PIN, 255);
            if (waitOrAbort(code[s] == '.' ? kUnitMs : kUnitMs * 3)) goto done;

            drawMorseState(msg, i, code, s, false);
            analogWrite(BACKLIGHT_PIN, 0);
            if (waitOrAbort(kUnitMs)) goto done;
        }
        if (waitOrAbort(kUnitMs * 2)) goto done; // top up the trailing 1-unit gap to 3
    }

done:
    getBrightness(); // restore the user's saved level, same as flashlightMode()
}

void morseFlasherMenu() {
    String msg = keyboard("SOS", kMaxMsgLen, "Message:");
    msg.trim();
    if (msg.length() == 0) return;

    bool again = true;
    while (again) {
        playMorse(msg);

        options.clear();
        options.push_back({"Replay", [&]() { again = true; }});
        options.push_back({"Main Menu", [&]() { again = false; backToMenu(); }});
        again = false; // loopOptions' callback flips it back to true for Replay
        delay(150);
        loopOptions(options, false, true, "Morse done");
    }
}
