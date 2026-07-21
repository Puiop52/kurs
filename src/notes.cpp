#include "notes.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"
#include <EEPROM.h>

namespace {
    constexpr int NOTE_COUNT = 3;
    const int kNoteAddr[NOTE_COUNT] = {EEPROM_NOTE0_ADDR, EEPROM_NOTE1_ADDR, EEPROM_NOTE2_ADDR};
}

static String loadNote(int idx) {
    EEPROM.begin(EEPROMSIZE);
    String s = EEPROM.readString(kNoteAddr[idx]);
    EEPROM.end();
    return s;
}

static void saveNote(int idx, const String &text) {
    EEPROM.begin(EEPROMSIZE);
    EEPROM.writeString(kNoteAddr[idx], text);
    EEPROM.commit();
    EEPROM.end();
}

static void editNote(int idx) {
    String cur = loadNote(idx);
    String edited = keyboard(cur, EEPROM_NOTE_MAXLEN, "Note " + String(idx + 1) + ":");
    saveNote(idx, edited);
    backToMenu();
}

void notesMenu() {
    options.clear();
    for (int i = 0; i < NOTE_COUNT; i++) {
        String preview = loadNote(i);
        String label = "Note " + String(i + 1) + ": " + (preview.length() ? preview : String("(empty)"));
        options.push_back({ label.c_str(), [=]() { editNote(i); } });
    }
    options.push_back({"Main Menu", [=]() { backToMenu(); }});
    delay(200);
    loopOptions(options, false, true, "Notes");
}
