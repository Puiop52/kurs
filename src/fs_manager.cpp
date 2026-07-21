#include "fs_manager.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"
#include "globals.h"
#include <LittleFS.h>
#include <vector>

// ---------------------------------------------------------------------------
// Flash-backed file manager. No SD card on this board, so this reads/writes
// the "spiffs"-labeled partition that's already reserved in the default
// esp32dev partition table (LittleFS driver, not the SPIFFS one - wear
// leveling and it doesn't need a pre-built image, LittleFS.begin(true)
// formats it in place the first time it's mounted).
// ---------------------------------------------------------------------------

namespace {
    constexpr int kMaxNameLen    = 24;
    constexpr int kMaxContentLen = 400;
    constexpr int kViewVisibleLines = 7;
    constexpr int kViewLineChars    = 20;
    bool fsReady = false;

    // ---- List layout (inside the 128x(128-26) content sprite) ----
    constexpr int kRowH        = 18;
    constexpr int kRowsVisible = 4;
    constexpr int kListTop     = 20;
}

void initFS() {
    fsReady = LittleFS.begin(true);
}

static String formatSize(size_t bytes) {
    if (bytes < 1024) return String((unsigned)bytes) + "B";
    char buf[16];
    snprintf(buf, sizeof(buf), "%.1fKB", bytes / 1024.0f);
    return String(buf);
}

// ---------------------------------------------------------------------------
// Row icons - small enough (12px) to sit inline in a list row, using the same
// "cutout" trick (BGCOLOR shapes punched into a filled color) as the BLE
// spam OS icons elsewhere in this codebase, so the app has one consistent
// icon language instead of every screen inventing its own style.
// ---------------------------------------------------------------------------
static void drawFileIcon(TFT_eSPI &gfx, int cx, int cy, uint16_t color) {
    gfx.fillRoundRect(cx - 5, cy - 7, 10, 14, 1, color);
    gfx.fillTriangle(cx + 1, cy - 7, cx + 5, cy - 7, cx + 5, cy - 3, BGCOLOR); // folded corner
    gfx.drawLine(cx + 1, cy - 7, cx + 5, cy - 3, blend565(color, BGCOLOR, 120));
    gfx.drawFastHLine(cx - 2, cy - 1, 6, BGCOLOR); // two faint "text" lines
    gfx.drawFastHLine(cx - 2, cy + 2, 6, BGCOLOR);
}

static void drawNewFileIcon(TFT_eSPI &gfx, int cx, int cy, uint16_t color) {
    gfx.fillCircle(cx, cy, 9, color);
    gfx.fillRect(cx - 1, cy - 5, 2, 10, BGCOLOR);
    gfx.fillRect(cx - 5, cy - 1, 10, 2, BGCOLOR);
}

// Splits on existing newlines, then hard-wraps anything longer than the
// screen's character width so long lines don't run off-screen.
static std::vector<String> wrapContent(const String &content) {
    std::vector<String> lines;
    int start = 0;
    for (int i = 0; i <= (int)content.length(); i++) {
        if (i == (int)content.length() || content[i] == '\n') {
            String raw = content.substring(start, i);
            if (raw.length() == 0) {
                lines.push_back("");
            } else {
                for (int p = 0; p < (int)raw.length(); p += kViewLineChars) {
                    lines.push_back(raw.substring(p, min((int)raw.length(), p + kViewLineChars)));
                }
            }
            start = i + 1;
        }
    }
    return lines;
}

static void viewFile(const String &path) {
    fs::File f = LittleFS.open(path, "r");
    if (!f) {
        displayRedStripe("Open failed", TFT_WHITE, TFT_RED);
        delay(1000);
        return;
    }
    String content = f.readString();
    f.close();

    std::vector<String> lines = wrapContent(content);
    int scroll = 0;
    bool redraw = true;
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
        if ((prev || next) && consumeWakePress()) continue;

        if (prev && scroll > 0) { scroll--; redraw = true; }
        if (next && scroll + kViewVisibleLines < (int)lines.size()) { scroll++; redraw = true; }

        if (redraw) {
            drawMainBorder();
            tft.fillRoundRect(6, 26, WIDTH - 12, HEIGHT - 32, 4, BGCOLOR);

            tft.setTextSize(FP);
            tft.setTextColor(FGCOLOR, BGCOLOR);
            tft.setCursor(8, 29);
            String base = path;
            int slash = base.lastIndexOf('/');
            if (slash >= 0) base = base.substring(slash + 1);
            tft.print(truncateText(base, 18));
            tft.drawFastHLine(8, 39, WIDTH - 16, blend565(BGCOLOR, FGCOLOR, 60));

            tft.setTextColor(blend565(BGCOLOR, FGCOLOR, 200), BGCOLOR);
            for (int i = 0; i < kViewVisibleLines && scroll + i < (int)lines.size(); i++) {
                tft.setCursor(8, 43 + i * 11);
                tft.print(lines[scroll + i]);
            }
            if (lines.empty()) {
                tft.setCursor(8, 43);
                tft.print("(empty file)");
            }
            redraw = false;
        }

        drawComboProgressBar();
        delay(20);
    }
}

static void deleteFileMenu(const String &path) {
    options.clear();
    options.push_back({"Yes, delete", [=]() {
        LittleFS.remove(path);
        displayRedStripe("Deleted", TFT_WHITE, TFT_RED);
        delay(500);
        backToMenu();
    }});
    options.push_back({"Cancel", [=]() { backToMenu(); }});
    delay(150);
    loopOptions(options, false, true, "Delete file?");
}

static void fileActionsMenu(const String &path, const String &label) {
    options.clear();
    options.push_back({"View",   [=]() { viewFile(path); }});
    options.push_back({"Delete", [=]() { deleteFileMenu(path); }});
    options.push_back({"Cancel", [=]() { backToMenu(); }});
    delay(150);
    loopOptions(options, false, true, truncateText(label, 16));
}

static void createFileFlow() {
    String name = keyboard("", kMaxNameLen, "File name:");
    name.trim();
    if (name.length() == 0) return;
    if (name[0] != '/') name = "/" + name;

    String content = keyboard("", kMaxContentLen, "Content:");

    fs::File f = LittleFS.open(name, "w");
    if (!f) {
        displayRedStripe("Write failed", TFT_WHITE, TFT_RED);
        delay(1000);
        return;
    }
    f.print(content);
    f.close();
    displayRedStripe("Saved", TFT_WHITE, TFT_GREEN);
    delay(500);
}

// Row 0 is always the "+ New File" action; rows 1..N are real files.
static void drawFileRow(TFT_eSprite &spr, int rowY, bool selected, bool isNewRow,
                         const String &name, const String &size) {
    uint16_t accent = FGCOLOR;
    if (selected) {
        spr.fillRoundRect(6, rowY, WIDTH - 12, kRowH - 2, 5, blend565(BGCOLOR, accent, 55));
        spr.drawRoundRect(6, rowY, WIDTH - 12, kRowH - 2, 5, accent);
    }
    uint16_t fg = selected ? FGCOLOR : blend565(BGCOLOR, FGCOLOR, 190);
    int iconCx = 17, iconCy = rowY + kRowH / 2 - 1;

    if (isNewRow) drawNewFileIcon(spr, iconCx, iconCy, accent);
    else          drawFileIcon(spr, iconCx, iconCy, fg);

    spr.setTextSize(FP);
    spr.setTextColor(fg, selected ? blend565(BGCOLOR, accent, 55) : BGCOLOR);
    spr.setCursor(28, rowY + 5);
    spr.print(truncateText(name, isNewRow ? 16 : 11));

    if (size.length()) {
        spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 140), selected ? blend565(BGCOLOR, accent, 55) : BGCOLOR);
        int sw = size.length() * LW;
        spr.setCursor(WIDTH - 12 - sw, rowY + 5);
        spr.print(size);
    }
}

// ---------------------------------------------------------------------------
// Top-level browser: a persistent carousel (like bleSpamMenu's OS picker)
// rather than the one-shot loopOptions() pattern most other menus use, since
// browsing should survive individual view/delete actions instead of kicking
// back out to the main app menu after each one. Rendered as a proper
// scrollable icon list (custom sprite) instead of the generic drawSubmenu()
// single-item carousel every other small menu in this app reuses - a file
// browser reads much more like a file browser with several rows on screen
// at once, icons per entry, and a real scrollbar.
// ---------------------------------------------------------------------------
void fileManagerMenu() {
    if (!fsReady) {
        displayRedStripe("Flash FS unavailable", TFT_WHITE, TFT_RED);
        delay(1200);
        return;
    }

    TFT_eSprite spr = TFT_eSprite(&tft);
    spr.setColorDepth(16);
    int h = 128 - 26;
    bool hasSprite = spr.createSprite(WIDTH, h) != nullptr;

    int index = 0, scroll = 0;
    bool redraw = true;
    feedActivity();

    // Listing only gets rebuilt on entry and right after an action that can
    // actually change it (create/delete via the nested menus below) - it used
    // to re-open the root directory and rebuild these vectors from scratch on
    // *every* pass of this loop (50+ times/sec, even while just sitting on
    // the list doing nothing), which meant constant flash directory reads
    // plus heap churn from reallocating every String/vector that often. That
    // kind of continuous fragmentation pressure is exactly the sort of thing
    // that can make an unrelated later allocation (e.g. the keyboard's
    // full-screen sprite) fail in a way that isn't cleanly recoverable.
    std::vector<String> paths, names, sizes;
    bool needsRescan = true;

    while (true) {
        checkScreenTimeout();

        if (needsRescan) {
            needsRescan = false;
            paths.clear();
            names.clear();
            sizes.clear();
            fs::File root = LittleFS.open("/");
            if (root) {
                fs::File f = root.openNextFile();
                while (f) {
                    if (!f.isDirectory()) {
                        paths.push_back(String(f.path()));
                        names.push_back(String(f.name()));
                        sizes.push_back(formatSize(f.size()));
                    }
                    f = root.openNextFile();
                }
            }
            redraw = true;
        }

        int entryCount = 1 + (int)paths.size(); // slot 0 = "+ New File"
        if (index >= entryCount) index = entryCount - 1;
        if (index < 0) index = 0;
        if (index < scroll) scroll = index;
        if (index >= scroll + kRowsVisible) scroll = index - kRowsVisible + 1;
        if (scroll > entryCount - kRowsVisible) scroll = entryCount - kRowsVisible;
        if (scroll < 0) scroll = 0;

        if (redraw && hasSprite) {
            redraw = false;
            spr.fillSprite(BGCOLOR);
            spr.drawRoundRect(4, 2, WIDTH - 8, h - 6, 8, blend565(BGCOLOR, FGCOLOR, 60));

            spr.setTextSize(FP);
            spr.setTextColor(FGCOLOR, BGCOLOR);
            spr.setCursor(8, 6);
            spr.print("Files");
            String freeStr = formatSize(LittleFS.totalBytes() - LittleFS.usedBytes()) + " free";
            spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 150), BGCOLOR);
            spr.setCursor(WIDTH - 8 - (int)freeStr.length() * LW, 6);
            spr.print(freeStr);
            spr.drawFastHLine(8, 16, WIDTH - 16, blend565(BGCOLOR, FGCOLOR, 60));

            for (int row = 0; row < kRowsVisible; row++) {
                int i = scroll + row;
                if (i >= entryCount) break;
                int rowY = kListTop + row * kRowH;
                if (i == 0) {
                    drawFileRow(spr, rowY, index == 0, true, "New File", "");
                } else {
                    int fi = i - 1;
                    drawFileRow(spr, rowY, index == i, false, names[fi], sizes[fi]);
                }
            }

            if (paths.empty()) {
                spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 150), BGCOLOR);
                spr.drawCentreString("(flash is empty)", WIDTH / 2, kListTop + kRowH + 6, SMOOTH_FONT);
            }

            // Slim scrollbar - only drawn when the list overflows the
            // visible rows, so an empty/short list stays clean.
            if (entryCount > kRowsVisible) {
                int trackY0 = kListTop, trackY1 = kListTop + kRowsVisible * kRowH - 4;
                int trackH  = trackY1 - trackY0;
                spr.drawFastVLine(WIDTH - 6, trackY0, trackH, blend565(BGCOLOR, FGCOLOR, 45));
                int thumbH = max(6, trackH * kRowsVisible / entryCount);
                int thumbY = trackY0 + (trackH - thumbH) * scroll / max(1, entryCount - kRowsVisible);
                spr.drawFastVLine(WIDTH - 6, thumbY, thumbH, FGCOLOR);
                spr.drawFastVLine(WIDTH - 7, thumbY, thumbH, FGCOLOR);
            }

            spr.pushSprite(0, 26);
        }

        drawComboProgressBar();

        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }

        bool prev = checkPrevPress();
        bool next = checkNextPress();
        bool sel  = checkSelPress();
        if ((prev || next || sel) && consumeWakePress()) continue;

        if (prev) { index = (index == 0) ? entryCount - 1 : index - 1; redraw = true; }
        if (next) { index = (index + 1) % entryCount; redraw = true; }

        if (sel) {
            if (index == 0) {
                createFileFlow();
                needsRescan = true; // may have added a file
            } else if (!paths.empty()) {
                int fi = index - 1;
                fileActionsMenu(paths[fi], names[fi]);
                needsRescan = true; // may have deleted the file
            }
            redraw = true;
        }

        delay(15);
    }

    if (hasSprite) spr.deleteSprite();
}
