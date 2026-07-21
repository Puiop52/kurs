#include "game.h"
#include "display.h"
#include "mykeyboard.h"
#include "settings.h"
#include <EEPROM.h>

// ---------------------------------------------------------------------------
// Snake - only 3 buttons are wired (UP/DOWN/SEL), so movement is *relative*
// turning rather than absolute directions: UP = turn left, DOWN = turn right,
// SEL = pause. Rendered into an off-screen sprite each tick (same flicker-free
// technique as the boot screen / DHT gauges), with a persisted high score.
// ---------------------------------------------------------------------------
namespace {
    constexpr int CELL = 6;
    constexpr int COLS = 20;
    constexpr int ROWS = 14;
    constexpr int FIELD_W = COLS * CELL; // 120
    constexpr int FIELD_H = ROWS * CELL; // 84
    constexpr int FIELD_X = (128 - FIELD_W) / 2; // 4
    constexpr int FIELD_Y = 39;

    constexpr uint32_t TICK_START_MS = 160;
    constexpr uint32_t TICK_MIN_MS   = 70;
    constexpr uint32_t TICK_STEP_MS  = 4; // speedup per food eaten

    enum Dir { DIR_UP = 0, DIR_RIGHT = 1, DIR_DOWN = 2, DIR_LEFT = 3 };
    constexpr int8_t DX[4] = {0, 1, 0, -1};
    constexpr int8_t DY[4] = {-1, 0, 1, 0};

    struct Pt { int8_t x, y; };
}

// Generic 2-byte (big-endian) EEPROM high-score load/save, reused by every
// game in this file - each just passes its own reserved address.
static uint16_t loadHighScore(int addr) {
    EEPROM.begin(EEPROMSIZE);
    uint16_t hi = EEPROM.read(addr);
    uint16_t lo = EEPROM.read(addr + 1);
    EEPROM.end();
    uint16_t val = (uint16_t)((hi << 8) | lo);
    return (val == 0xFFFF) ? 0 : val; // never-configured EEPROM reads as 0xFF bytes
}

static void saveHighScore(int addr, uint16_t score) {
    EEPROM.begin(EEPROMSIZE);
    EEPROM.write(addr, score >> 8);
    EEPROM.write(addr + 1, score & 0xFF);
    EEPROM.commit();
    EEPROM.end();
}

// Random free cell for the next food. Bounded random attempts first (fast,
// almost always succeeds), then a full linear scan fallback so a nearly-full
// board can never hang this in an infinite loop. Returns false only if the
// snake has filled every single cell.
static bool spawnFood(const Pt* body, int len, Pt &food) {
    for (int attempt = 0; attempt < 60; attempt++) {
        Pt c = { (int8_t)random(COLS), (int8_t)random(ROWS) };
        bool onSnake = false;
        for (int i = 0; i < len; i++) {
            if (body[i].x == c.x && body[i].y == c.y) { onSnake = true; break; }
        }
        if (!onSnake) { food = c; return true; }
    }
    for (int y = 0; y < ROWS; y++) {
        for (int x = 0; x < COLS; x++) {
            bool onSnake = false;
            for (int i = 0; i < len; i++) {
                if (body[i].x == x && body[i].y == y) { onSnake = true; break; }
            }
            if (!onSnake) { food = {(int8_t)x, (int8_t)y}; return true; }
        }
    }
    return false; // board completely full
}

static void drawCountdown() {
    int cx = FIELD_X + FIELD_W / 2, cy = FIELD_Y + FIELD_H / 2 - 8;
    for (int n = 3; n >= 1; n--) {
        tft.fillRect(FIELD_X, FIELD_Y, FIELD_W, FIELD_H, BGCOLOR);
        tft.setTextSize(FG);
        tft.setTextColor(FGCOLOR, BGCOLOR);
        tft.drawCentreString(String(n), cx, cy, SMOOTH_FONT);
        delay(500);
    }
    tft.fillRect(FIELD_X, FIELD_Y, FIELD_W, FIELD_H, BGCOLOR);
    tft.setTextColor(TFT_GREEN, BGCOLOR);
    tft.drawCentreString("GO!", cx, cy, SMOOTH_FONT);
    delay(300);
}

// Sel: retry, Prev (or the usual UP+DOWN hold): back to the Game menu.
static bool showGameOver(uint16_t score, uint16_t best, bool newRecord, bool won) {
    drawMainBorder();
    tft.setTextSize(FG);
    tft.setTextColor(won ? TFT_GREEN : TFT_RED, BGCOLOR);
    tft.drawCentreString(won ? "YOU WIN!" : "GAME OVER", WIDTH / 2, 40, SMOOTH_FONT);

    tft.setTextSize(FP);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.drawCentreString("Score: " + String(score), WIDTH / 2, 64, SMOOTH_FONT);
    tft.drawCentreString("Best: " + String(best), WIDTH / 2, 78, SMOOTH_FONT);

    if (newRecord) {
        tft.setTextColor(TFT_YELLOW, BGCOLOR);
        tft.drawCentreString("NEW HIGH SCORE!", WIDTH / 2, 94, SMOOTH_FONT);
    }

    tft.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
    tft.drawCentreString("Sel: retry   Prev: exit", WIDTH / 2, 112, SMOOTH_FONT);

    feedActivity();
    bool retry = false;
    while (true) {
        checkScreenTimeout();
        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }
        bool prev = checkPrevPress();
        bool sel  = checkSelPress();
        if ((prev || sel) && consumeWakePress()) continue;
        if (prev) break;
        if (sel) { retry = true; break; }
        drawComboProgressBar();
        delay(30);
    }
    return retry;
}

static void snakeGame() {
    while (true) { // retry loop
        static Pt body[COLS * ROWS];
        int len = 3;
        int dir = DIR_RIGHT;
        int startX = COLS / 2, startY = ROWS / 2;
        body[0] = {(int8_t)startX,     (int8_t)startY};
        body[1] = {(int8_t)(startX-1), (int8_t)startY};
        body[2] = {(int8_t)(startX-2), (int8_t)startY};

        randomSeed(micros());
        Pt food;
        spawnFood(body, len, food);

        uint16_t score = 0;
        uint16_t best  = loadHighScore(EEPROM_SNAKE_HIGHSCORE_ADDR);
        uint32_t tickMs = TICK_START_MS;

        TFT_eSprite spr = TFT_eSprite(&tft);
        spr.setColorDepth(16);
        bool hasSprite = spr.createSprite(FIELD_W, FIELD_H) != nullptr;

        drawMainBorder();
        tft.drawRect(FIELD_X - 1, FIELD_Y - 1, FIELD_W + 2, FIELD_H + 2, FGCOLOR);
        drawCountdown();

        bool paused = false, exitRequested = false, won = false;
        int lastDrawnScore = -1;
        uint32_t lastTick = millis();
        feedActivity();

        while (true) {
            checkScreenTimeout();

            if (checkEscPress()) {
                if (consumeWakePress()) continue;
                resetComboState();
                exitRequested = true;
                break;
            }

            bool prev = checkPrevPress();
            bool next = checkNextPress();
            bool sel  = checkSelPress();
            if ((prev || next || sel) && consumeWakePress()) continue;

            if (prev) dir = (dir + 3) % 4; // turn left
            if (next) dir = (dir + 1) % 4; // turn right
            if (sel) {
                paused = !paused;
                if (!paused) lastTick = millis(); // avoid an instant catch-up burst
            }

            if (score != lastDrawnScore) {
                tft.fillRect(0, 26, WIDTH, 12, BGCOLOR);
                tft.setTextSize(FP);
                tft.setTextColor(FGCOLOR, BGCOLOR);
                tft.setCursor(6, 27);
                tft.printf("Score %d   Best %d", score, best);
                lastDrawnScore = score;
            }

            uint32_t now = millis();
            if (!paused && now - lastTick >= tickMs) {
                lastTick = now;

                Pt newHead = body[0];
                newHead.x += DX[dir];
                newHead.y += DY[dir];

                bool ate     = (newHead.x == food.x && newHead.y == food.y);
                bool hitWall = newHead.x < 0 || newHead.x >= COLS || newHead.y < 0 || newHead.y >= ROWS;

                // If not growing this tick, the tail cell vacates as we move,
                // so stepping onto it is legal (classic Snake rule).
                int checkLen = ate ? len : len - 1;
                bool hitSelf = false;
                for (int i = 0; i < checkLen; i++) {
                    if (body[i].x == newHead.x && body[i].y == newHead.y) { hitSelf = true; break; }
                }

                if (hitWall || hitSelf) break; // game over

                int growTo = ate ? len + 1 : len;
                for (int i = growTo - 1; i > 0; i--) body[i] = body[i - 1];
                body[0] = newHead;
                len = growTo;

                if (ate) {
                    score++;
                    if (tickMs > TICK_MIN_MS) tickMs -= TICK_STEP_MS;
                    if (!spawnFood(body, len, food)) { won = true; break; }
                }
            }

            if (hasSprite) {
                spr.fillSprite(BGCOLOR);
                uint8_t foodGlow = (uint8_t)(127 + 127 * sin(millis() / 150.0)); // gentle pulse
                spr.fillRect(food.x * CELL, food.y * CELL, CELL - 1, CELL - 1,
                            blend565(TFT_YELLOW, TFT_WHITE, foodGlow / 2));
                for (int i = 1; i < len; i++) {
                    spr.fillRect(body[i].x * CELL, body[i].y * CELL, CELL - 1, CELL - 1, FGCOLOR);
                }
                spr.fillRect(body[0].x * CELL, body[0].y * CELL, CELL - 1, CELL - 1,
                            blend565(FGCOLOR, TFT_WHITE, 140));

                if (paused) {
                    int py = FIELD_H / 2 - 10;
                    spr.fillRect(0, py, FIELD_W, 20, BGCOLOR);
                    spr.drawRect(0, py, FIELD_W, 20, FGCOLOR);
                    spr.setTextSize(FG);
                    spr.setTextColor(FGCOLOR, BGCOLOR);
                    spr.drawCentreString("PAUSED", FIELD_W / 2, py + 5, SMOOTH_FONT);
                }
                spr.pushSprite(FIELD_X, FIELD_Y);
            }

            delay(16);
        }

        if (hasSprite) spr.deleteSprite();
        if (exitRequested) return;

        bool newRecord = score > best;
        if (newRecord) { best = score; saveHighScore(EEPROM_SNAKE_HIGHSCORE_ADDR, best); }

        if (!showGameOver(score, best, newRecord, won)) return;
    }
}

// ---------------------------------------------------------------------------
// Pong - single player vs. a beatable AI paddle. UP/DOWN are read as raw held
// state (isPrevHeld/isNextHeld) instead of the edge-triggered checkPrevPress/
// checkNextPress, since a paddle needs continuous motion while held, not one
// discrete step per press-release cycle. SEL serves; first to PONG_WIN_SCORE
// wins the match.
// ---------------------------------------------------------------------------
namespace {
    constexpr int   PONG_FIELD_Y   = 38;
    constexpr int   PONG_FIELD_H   = 128 - PONG_FIELD_Y; // 90
    constexpr int   PONG_FIELD_W   = 128;
    constexpr int   PADDLE_W       = 4;
    constexpr int   PADDLE_H       = 22;
    constexpr int   PLAYER_X       = 4;
    constexpr int   AI_X           = PONG_FIELD_W - 4 - PADDLE_W;
    constexpr int   BALL_SIZE      = 4;
    constexpr float PADDLE_SPEED   = 2.4f;
    constexpr float AI_SPEED       = 1.7f; // slower than the player paddle -> beatable
    constexpr float BALL_SPEED_X0  = 1.6f;
    constexpr float BALL_SPEED_Y_MAX = 2.4f;
    constexpr float BALL_SPEED_UP  = 1.06f; // per paddle hit, capped below
    constexpr float BALL_SPEED_X_MAX = 3.2f;
    constexpr int   PONG_WIN_SCORE = 5;
}

// serveTowardPlayer: true = ball starts moving left (toward the player, who
// just missed and needs an immediate chance to react).
static void pongResetBall(float &bx, float &by, float &vx, float &vy, bool serveTowardPlayer) {
    bx = PONG_FIELD_W / 2.0f - BALL_SIZE / 2.0f;
    by = PONG_FIELD_H / 2.0f - BALL_SIZE / 2.0f;
    vx = (serveTowardPlayer ? -1.0f : 1.0f) * BALL_SPEED_X0;
    vy = (random(0, 2) ? 1.0f : -1.0f) * (BALL_SPEED_Y_MAX * 0.5f);
}

static bool showPongResult(int playerScore, int aiScore) {
    bool won = playerScore > aiScore;
    drawMainBorder();
    tft.setTextSize(FG);
    tft.setTextColor(won ? TFT_GREEN : TFT_RED, BGCOLOR);
    tft.drawCentreString(won ? "YOU WIN!" : "YOU LOSE", WIDTH / 2, 44, SMOOTH_FONT);

    tft.setTextSize(FP);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.drawCentreString(String(playerScore) + " - " + String(aiScore), WIDTH / 2, 70, SMOOTH_FONT);

    tft.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
    tft.drawCentreString("Sel: retry   Prev: exit", WIDTH / 2, 100, SMOOTH_FONT);

    feedActivity();
    bool retry = false;
    while (true) {
        checkScreenTimeout();
        if (checkEscPress()) {
            if (consumeWakePress()) continue;
            resetComboState();
            break;
        }
        bool prev = checkPrevPress();
        bool sel  = checkSelPress();
        if ((prev || sel) && consumeWakePress()) continue;
        if (prev) break;
        if (sel) { retry = true; break; }
        drawComboProgressBar();
        delay(30);
    }
    return retry;
}

static void pongGame() {
    while (true) { // retry loop
        float playerY = PONG_FIELD_H / 2.0f - PADDLE_H / 2.0f;
        float aiY      = playerY;
        float ballX, ballY, ballVX, ballVY;
        int playerScore = 0, aiScore = 0;
        bool serving = true;

        randomSeed(micros());
        pongResetBall(ballX, ballY, ballVX, ballVY, true);

        TFT_eSprite spr = TFT_eSprite(&tft);
        spr.setColorDepth(16);
        bool hasSprite = spr.createSprite(PONG_FIELD_W, PONG_FIELD_H) != nullptr;

        drawMainBorder();
        drawCountdown();

        bool exitRequested = false;
        int lastPlayerScore = -1, lastAiScore = -1;
        feedActivity();

        while (true) {
            checkScreenTimeout();

            if (checkEscPress()) {
                if (consumeWakePress()) continue;
                resetComboState();
                exitRequested = true;
                break;
            }

            if (isPrevHeld()) playerY -= PADDLE_SPEED;
            if (isNextHeld())  playerY += PADDLE_SPEED;
            playerY = constrain(playerY, 0.0f, (float)(PONG_FIELD_H - PADDLE_H));

            bool sel = checkSelPress();
            if (sel) {
                if (consumeWakePress()) continue;
                if (serving) serving = false;
            }

            if (playerScore != lastPlayerScore || aiScore != lastAiScore) {
                tft.fillRect(0, 26, WIDTH, 12, BGCOLOR);
                tft.setTextSize(FP);
                tft.setTextColor(FGCOLOR, BGCOLOR);
                tft.setCursor(6, 27);
                tft.printf("You %d - %d CPU", playerScore, aiScore);
                lastPlayerScore = playerScore;
                lastAiScore = aiScore;
            }

            if (!serving) {
                ballX += ballVX;
                ballY += ballVY;

                if (ballY <= 0) { ballY = 0; ballVY = -ballVY; }
                if (ballY + BALL_SIZE >= PONG_FIELD_H) { ballY = PONG_FIELD_H - BALL_SIZE; ballVY = -ballVY; }

                // Player paddle (left)
                if (ballVX < 0 && ballX <= PLAYER_X + PADDLE_W && ballX + BALL_SIZE >= PLAYER_X &&
                    ballY + BALL_SIZE >= playerY && ballY <= playerY + PADDLE_H) {
                    ballX = PLAYER_X + PADDLE_W;
                    float rel = ((ballY + BALL_SIZE / 2.0f) - (playerY + PADDLE_H / 2.0f)) / (PADDLE_H / 2.0f);
                    ballVX = fminf(fabsf(ballVX) * BALL_SPEED_UP, BALL_SPEED_X_MAX);
                    ballVY = constrain(rel * BALL_SPEED_Y_MAX, -BALL_SPEED_Y_MAX, BALL_SPEED_Y_MAX);
                }
                // AI paddle (right)
                if (ballVX > 0 && ballX + BALL_SIZE >= AI_X && ballX <= AI_X + PADDLE_W &&
                    ballY + BALL_SIZE >= aiY && ballY <= aiY + PADDLE_H) {
                    ballX = AI_X - BALL_SIZE;
                    float rel = ((ballY + BALL_SIZE / 2.0f) - (aiY + PADDLE_H / 2.0f)) / (PADDLE_H / 2.0f);
                    ballVX = -fminf(fabsf(ballVX) * BALL_SPEED_UP, BALL_SPEED_X_MAX);
                    ballVY = constrain(rel * BALL_SPEED_Y_MAX, -BALL_SPEED_Y_MAX, BALL_SPEED_Y_MAX);
                }

                // AI follows the ball with a capped speed and a small dead
                // zone (so it doesn't jitter when already lined up) - this is
                // what makes it beatable rather than a perfect wall.
                float aiCenter = aiY + PADDLE_H / 2.0f;
                float diff = (ballY + BALL_SIZE / 2.0f) - aiCenter;
                if (fabsf(diff) > 2.0f) aiY += constrain(diff, -AI_SPEED, AI_SPEED);
                aiY = constrain(aiY, 0.0f, (float)(PONG_FIELD_H - PADDLE_H));

                if (ballX < 0) {                       // player missed
                    aiScore++;
                    serving = true;
                    pongResetBall(ballX, ballY, ballVX, ballVY, true);
                } else if (ballX + BALL_SIZE > PONG_FIELD_W) { // AI missed
                    playerScore++;
                    serving = true;
                    pongResetBall(ballX, ballY, ballVX, ballVY, false);
                }

                if (playerScore >= PONG_WIN_SCORE || aiScore >= PONG_WIN_SCORE) break;
            }

            if (hasSprite) {
                spr.fillSprite(BGCOLOR);
                spr.drawFastVLine(PONG_FIELD_W / 2, 0, PONG_FIELD_H, blend565(BGCOLOR, FGCOLOR, 60));
                spr.fillRect(PLAYER_X, (int)playerY, PADDLE_W, PADDLE_H, FGCOLOR);
                spr.fillRect(AI_X, (int)aiY, PADDLE_W, PADDLE_H, FGCOLOR);
                spr.fillRect((int)ballX, (int)ballY, BALL_SIZE, BALL_SIZE, TFT_YELLOW);
                if (serving) {
                    spr.setTextSize(FP);
                    spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
                    spr.drawCentreString("Sel: serve", PONG_FIELD_W / 2, PONG_FIELD_H / 2 + 16, SMOOTH_FONT);
                }
                spr.pushSprite(0, PONG_FIELD_Y);
            }

            delay(16);
        }

        if (hasSprite) spr.deleteSprite();
        if (exitRequested) return;

        if (playerScore > aiScore) {
            uint16_t wins = loadHighScore(EEPROM_PONG_WINS_ADDR);
            saveHighScore(EEPROM_PONG_WINS_ADDR, wins + 1);
        }

        if (!showPongResult(playerScore, aiScore)) return;
    }
}

// ---------------------------------------------------------------------------
// Reflex - a marker sweeps back and forth across a bar; press Sel while it's
// inside the target zone. Each hit shrinks the zone and speeds up the sweep,
// so it gets progressively harder. Directly the "press OK at the right
// moment" game type, as opposed to Snake/Pong's continuous movement.
// ---------------------------------------------------------------------------
namespace {
    constexpr int   REFLEX_BAR_X    = 8;
    constexpr int   REFLEX_BAR_W    = 112;
    constexpr int   REFLEX_BAR_Y    = 34; // sprite-local
    constexpr int   REFLEX_BAR_H    = 16;
    constexpr float REFLEX_SPEED0   = 1.1f;
    constexpr float REFLEX_SPEED_STEP = 0.12f;
    constexpr float REFLEX_SPEED_MAX  = 3.6f;
    constexpr float REFLEX_ZONE0     = 34.0f;
    constexpr float REFLEX_ZONE_MIN  = 10.0f;
    constexpr float REFLEX_ZONE_STEP = 2.0f;
}

static void reflexGame() {
    while (true) { // retry loop
        uint16_t score = 0;
        uint16_t best  = loadHighScore(EEPROM_REFLEX_HIGHSCORE_ADDR);
        float zoneW = REFLEX_ZONE0;
        float speed = REFLEX_SPEED0;
        float pos = 0.0f;
        int dir = 1;

        randomSeed(micros());
        float zoneX = random(0, (int)(REFLEX_BAR_W - zoneW));

        TFT_eSprite spr = TFT_eSprite(&tft);
        spr.setColorDepth(16);
        bool hasSprite = spr.createSprite(WIDTH, 128 - 26) != nullptr;

        drawMainBorder();
        feedActivity();

        bool exitRequested = false;
        int lastDrawnScore = -1;

        while (true) {
            checkScreenTimeout();

            if (checkEscPress()) {
                if (consumeWakePress()) continue;
                resetComboState();
                exitRequested = true;
                break;
            }

            bool sel = checkSelPress();
            if (sel) {
                if (consumeWakePress()) continue;
                bool hit = (pos >= zoneX && pos <= zoneX + zoneW);
                if (hit) {
                    score++;
                    zoneW = fmaxf(REFLEX_ZONE_MIN, zoneW - REFLEX_ZONE_STEP);
                    speed = fminf(REFLEX_SPEED_MAX, speed + REFLEX_SPEED_STEP);
                    zoneX = random(0, (int)(REFLEX_BAR_W - zoneW));
                } else {
                    break; // missed - game over
                }
            }

            pos += dir * speed;
            if (pos <= 0) { pos = 0; dir = 1; }
            if (pos >= REFLEX_BAR_W) { pos = REFLEX_BAR_W; dir = -1; }

            if (score != lastDrawnScore) {
                tft.fillRect(0, 26, WIDTH, 12, BGCOLOR);
                tft.setTextSize(FP);
                tft.setTextColor(FGCOLOR, BGCOLOR);
                tft.setCursor(6, 27);
                tft.printf("Score %d   Best %d", score, best);
                lastDrawnScore = score;
            }

            if (hasSprite) {
                spr.fillSprite(BGCOLOR);
                int barY = REFLEX_BAR_Y;
                spr.drawRoundRect(REFLEX_BAR_X, barY, REFLEX_BAR_W, REFLEX_BAR_H, 4,
                                  blend565(BGCOLOR, FGCOLOR, 60));
                spr.fillRoundRect(REFLEX_BAR_X + (int)zoneX, barY, (int)zoneW, REFLEX_BAR_H, 3, TFT_GREEN);
                spr.fillRect(REFLEX_BAR_X + (int)pos - 1, barY - 4, 3, REFLEX_BAR_H + 8, TFT_YELLOW);

                spr.setTextSize(FP);
                spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
                spr.drawCentreString("Sel: press when on green", WIDTH / 2, barY + REFLEX_BAR_H + 14, SMOOTH_FONT);

                spr.pushSprite(0, 26);
            }

            delay(16);
        }

        if (hasSprite) spr.deleteSprite();
        if (exitRequested) return;

        bool newRecord = score > best;
        if (newRecord) { best = score; saveHighScore(EEPROM_REFLEX_HIGHSCORE_ADDR, best); }

        if (!showGameOver(score, best, newRecord, false)) return;
    }
}

// ---------------------------------------------------------------------------
// Flappy - the purest fit for a 3-button device: only Sel is used (flap).
// Gravity pulls down constantly; pipes auto-scroll in from the right.
// ---------------------------------------------------------------------------
namespace {
    constexpr int   FLAPPY_FIELD_X = 4;
    constexpr int   FLAPPY_FIELD_Y = 39;
    constexpr int   FLAPPY_FIELD_W = 120;
    constexpr int   FLAPPY_FIELD_H = 84;
    constexpr int   BIRD_X = 24; // fixed horizontal position, sprite-local
    constexpr int   BIRD_R = 4;
    constexpr float GRAVITY = 0.35f;
    constexpr float FLAP_IMPULSE = -3.6f;
    constexpr float MAX_FALL_SPEED = 5.0f;

    constexpr int   PIPE_COUNT   = 3;
    constexpr int   PIPE_W       = 12;
    constexpr int   PIPE_GAP     = 34;
    constexpr int   PIPE_SPACING = 46;
    constexpr float SCROLL_SPEED = 1.6f;

    struct Pipe { float x; int gapY; bool passed; };
}

static int flappyRandomGapY() {
    return 6 + random(FLAPPY_FIELD_H - PIPE_GAP - 12);
}

static void flappyGame() {
    while (true) { // retry loop
        float birdY = FLAPPY_FIELD_H / 2.0f;
        float velY = 0;
        uint16_t score = 0;
        uint16_t best = loadHighScore(EEPROM_FLAPPY_HIGHSCORE_ADDR);

        randomSeed(micros());
        Pipe pipes[PIPE_COUNT];
        for (int i = 0; i < PIPE_COUNT; i++) {
            pipes[i] = { (float)(FLAPPY_FIELD_W + i * PIPE_SPACING), flappyRandomGapY(), false };
        }

        TFT_eSprite spr = TFT_eSprite(&tft);
        spr.setColorDepth(16);
        bool hasSprite = spr.createSprite(FLAPPY_FIELD_W, FLAPPY_FIELD_H) != nullptr;

        drawMainBorder();
        tft.drawRect(FLAPPY_FIELD_X - 1, FLAPPY_FIELD_Y - 1, FLAPPY_FIELD_W + 2, FLAPPY_FIELD_H + 2, FGCOLOR);
        drawCountdown();

        bool exitRequested = false;
        int lastDrawnScore = -1;
        feedActivity();

        while (true) {
            checkScreenTimeout();

            if (checkEscPress()) {
                if (consumeWakePress()) continue;
                resetComboState();
                exitRequested = true;
                break;
            }

            if (checkSelPress() && !consumeWakePress()) velY = FLAP_IMPULSE;

            velY += GRAVITY;
            if (velY > MAX_FALL_SPEED) velY = MAX_FALL_SPEED;
            birdY += velY;

            bool hit = (birdY - BIRD_R < 0) || (birdY + BIRD_R > FLAPPY_FIELD_H);

            for (int i = 0; i < PIPE_COUNT; i++) {
                pipes[i].x -= SCROLL_SPEED;
                if (pipes[i].x + PIPE_W < 0) {
                    float maxX = pipes[0].x;
                    for (int k = 1; k < PIPE_COUNT; k++) if (pipes[k].x > maxX) maxX = pipes[k].x;
                    pipes[i] = { maxX + PIPE_SPACING, flappyRandomGapY(), false };
                }

                bool overlapX = (BIRD_X + BIRD_R > pipes[i].x) && (BIRD_X - BIRD_R < pipes[i].x + PIPE_W);
                if (overlapX) {
                    bool inGap = (birdY - BIRD_R > pipes[i].gapY) && (birdY + BIRD_R < pipes[i].gapY + PIPE_GAP);
                    if (!inGap) hit = true;
                }

                if (!pipes[i].passed && pipes[i].x + PIPE_W < BIRD_X - BIRD_R) {
                    pipes[i].passed = true;
                    score++;
                }
            }

            if (hit) break;

            if (score != lastDrawnScore) {
                tft.fillRect(0, 26, WIDTH, 12, BGCOLOR);
                tft.setTextSize(FP);
                tft.setTextColor(FGCOLOR, BGCOLOR);
                tft.setCursor(6, 27);
                tft.printf("Score %d   Best %d", score, best);
                lastDrawnScore = score;
            }

            if (hasSprite) {
                spr.fillSprite(BGCOLOR);
                for (int i = 0; i < PIPE_COUNT; i++) {
                    int px = (int)pipes[i].x;
                    if (px + PIPE_W < 0 || px > FLAPPY_FIELD_W) continue;
                    spr.fillRect(px, 0, PIPE_W, pipes[i].gapY, FGCOLOR);
                    spr.fillRect(px, pipes[i].gapY + PIPE_GAP, PIPE_W, FLAPPY_FIELD_H - (pipes[i].gapY + PIPE_GAP), FGCOLOR);
                }
                uint16_t birdColor = blend565(TFT_YELLOW, TFT_WHITE, velY < 0 ? 140 : 0);
                spr.fillCircle(BIRD_X, (int)birdY, BIRD_R, birdColor);
                spr.pushSprite(FLAPPY_FIELD_X, FLAPPY_FIELD_Y);
            }

            delay(20);
        }

        if (hasSprite) spr.deleteSprite();
        if (exitRequested) return;

        bool newRecord = score > best;
        if (newRecord) { best = score; saveHighScore(EEPROM_FLAPPY_HIGHSCORE_ADDR, best); }

        if (!showGameOver(score, best, newRecord, false)) return;
    }
}

// ---------------------------------------------------------------------------
// Simon - the classic memory game, mapped onto the 3 physical buttons: UP =
// top zone, Sel = middle zone, DOWN = bottom zone. Watch the sequence flash,
// then repeat it back; each successful round adds one more step.
// ---------------------------------------------------------------------------
namespace {
    constexpr int SIMON_MAX_LEN = 64;
    constexpr uint16_t kSimonColors[3] = {TFT_RED, TFT_GREEN, TFT_BLUE}; // top/mid/bottom
    constexpr int SIMON_ZONE_H = 28, SIMON_ZONE_GAP = 3, SIMON_ZONE_TOP = 26;
}

static void simonDrawZones(int highlightIdx) {
    tft.fillRect(0, SIMON_ZONE_TOP, WIDTH, HEIGHT - SIMON_ZONE_TOP, BGCOLOR);
    for (int i = 0; i < 3; i++) {
        int y = SIMON_ZONE_TOP + i * (SIMON_ZONE_H + SIMON_ZONE_GAP) + SIMON_ZONE_GAP;
        uint16_t col = (i == highlightIdx) ? blend565(kSimonColors[i], TFT_WHITE, 120)
                                            : blend565(BGCOLOR, kSimonColors[i], 90);
        tft.fillRoundRect(10, y, WIDTH - 20, SIMON_ZONE_H, 6, col);
    }
}

static void simonGame() {
    while (true) { // retry loop
        uint8_t sequence[SIMON_MAX_LEN];
        int len = 0;
        uint16_t best = loadHighScore(EEPROM_SIMON_HIGHSCORE_ADDR);
        randomSeed(micros());

        drawMainBorder();
        simonDrawZones(-1);
        feedActivity();
        bool exitRequested = false, lost = false;

        while (len < SIMON_MAX_LEN) {
            sequence[len] = (uint8_t)random(3);
            len++;

            tft.fillRect(0, 26, WIDTH, 12, BGCOLOR);
            tft.setTextSize(FP);
            tft.setTextColor(FGCOLOR, BGCOLOR);
            tft.setCursor(6, 27);
            tft.printf("Round %d   Best %d", len, best);
            delay(500);

            for (int i = 0; i < len; i++) {
                simonDrawZones(sequence[i]);
                delay(350);
                simonDrawZones(-1);
                delay(150);
            }

            int playerStep = 0;
            bool roundFailed = false;
            while (playerStep < len) {
                checkScreenTimeout();

                if (checkEscPress()) {
                    if (consumeWakePress()) continue;
                    resetComboState();
                    exitRequested = true;
                    break;
                }

                bool prev = checkPrevPress();
                bool sel  = checkSelPress();
                bool next = checkNextPress();
                if ((prev || sel || next) && consumeWakePress()) continue;

                int pressed = prev ? 0 : (sel ? 1 : (next ? 2 : -1));
                if (pressed >= 0) {
                    simonDrawZones(pressed);
                    delay(150);
                    simonDrawZones(-1);

                    if (pressed == sequence[playerStep]) {
                        playerStep++;
                    } else {
                        roundFailed = true;
                        break;
                    }
                }

                drawComboProgressBar();
                delay(20);
            }

            if (exitRequested) break;
            if (roundFailed) { lost = true; break; }
        }

        if (exitRequested) return;

        int score = lost ? (len - 1) : len;
        bool newRecord = score > (int)best;
        if (newRecord) { best = (uint16_t)score; saveHighScore(EEPROM_SIMON_HIGHSCORE_ADDR, best); }

        if (!showGameOver(score, best, newRecord, false)) return;
    }
}

// ---------------------------------------------------------------------------
// Breakout - paddle moved via isPrevHeld/isNextHeld (continuous, like Pong),
// Sel launches the ball. Destroy every brick to advance; missing the ball
// ends the game.
// ---------------------------------------------------------------------------
namespace {
    constexpr int BRK_FIELD_X = 4, BRK_FIELD_Y = 39;
    constexpr int BRK_FIELD_W = 120, BRK_FIELD_H = 84;
    constexpr int BRK_PADDLE_W = 22, BRK_PADDLE_H = 4;
    constexpr float BRK_PADDLE_SPEED = 2.6f;
    constexpr int BRK_BALL_SIZE = 4;
    constexpr float BRK_BALL_SPEED = 1.8f;

    constexpr int BRK_COLS = 8, BRK_ROWS = 4;
    constexpr int BRK_BRICK_W = BRK_FIELD_W / BRK_COLS; // 15
    constexpr int BRK_BRICK_H = 7;
    constexpr int BRK_BRICK_TOP = 4;
}

static void breakoutGame() {
    while (true) { // retry loop
        bool bricks[BRK_ROWS][BRK_COLS];
        for (int r = 0; r < BRK_ROWS; r++) for (int c = 0; c < BRK_COLS; c++) bricks[r][c] = true;
        int bricksLeft = BRK_ROWS * BRK_COLS;

        float paddleX = BRK_FIELD_W / 2.0f - BRK_PADDLE_W / 2.0f;
        float ballX = BRK_FIELD_W / 2.0f, ballY = BRK_FIELD_H - 14;
        float ballVX = 0, ballVY = 0;
        bool launched = false;

        uint16_t score = 0;
        uint16_t best = loadHighScore(EEPROM_BREAKOUT_HIGHSCORE_ADDR);
        randomSeed(micros());

        TFT_eSprite spr = TFT_eSprite(&tft);
        spr.setColorDepth(16);
        bool hasSprite = spr.createSprite(BRK_FIELD_W, BRK_FIELD_H) != nullptr;

        drawMainBorder();
        tft.drawRect(BRK_FIELD_X - 1, BRK_FIELD_Y - 1, BRK_FIELD_W + 2, BRK_FIELD_H + 2, FGCOLOR);
        drawCountdown();

        bool exitRequested = false, won = false;
        int lastDrawnScore = -1;
        feedActivity();

        while (true) {
            checkScreenTimeout();

            if (checkEscPress()) {
                if (consumeWakePress()) continue;
                resetComboState();
                exitRequested = true;
                break;
            }

            if (isPrevHeld()) paddleX -= BRK_PADDLE_SPEED;
            if (isNextHeld())  paddleX += BRK_PADDLE_SPEED;
            paddleX = constrain(paddleX, 0.0f, (float)(BRK_FIELD_W - BRK_PADDLE_W));

            if (!launched) {
                ballX = paddleX + BRK_PADDLE_W / 2.0f;
                if (checkSelPress() && !consumeWakePress()) {
                    launched = true;
                    ballVX = (random(2) ? 1.0f : -1.0f) * BRK_BALL_SPEED * 0.6f;
                    ballVY = -BRK_BALL_SPEED;
                }
            }

            if (score != lastDrawnScore) {
                tft.fillRect(0, 26, WIDTH, 12, BGCOLOR);
                tft.setTextSize(FP);
                tft.setTextColor(FGCOLOR, BGCOLOR);
                tft.setCursor(6, 27);
                tft.printf("Score %d   Best %d", score, best);
                lastDrawnScore = score;
            }

            if (launched) {
                ballX += ballVX;
                ballY += ballVY;

                if (ballX <= 0) { ballX = 0; ballVX = -ballVX; }
                if (ballX + BRK_BALL_SIZE >= BRK_FIELD_W) { ballX = BRK_FIELD_W - BRK_BALL_SIZE; ballVX = -ballVX; }
                if (ballY <= 0) { ballY = 0; ballVY = -ballVY; }

                float paddleY = BRK_FIELD_H - 6;
                if (ballY + BRK_BALL_SIZE >= paddleY && ballY + BRK_BALL_SIZE <= paddleY + BRK_PADDLE_H + 2 &&
                    ballX + BRK_BALL_SIZE >= paddleX && ballX <= paddleX + BRK_PADDLE_W && ballVY > 0) {
                    ballY = paddleY - BRK_BALL_SIZE;
                    float rel = ((ballX + BRK_BALL_SIZE / 2.0f) - (paddleX + BRK_PADDLE_W / 2.0f)) / (BRK_PADDLE_W / 2.0f);
                    ballVX = constrain(rel, -1.0f, 1.0f) * BRK_BALL_SPEED;
                    ballVY = -BRK_BALL_SPEED;
                }

                // Brick collision: locate which cell the ball centre is over,
                // only when moving into the brick field's row band.
                int col = (int)((ballX + BRK_BALL_SIZE / 2.0f) / BRK_BRICK_W);
                int row = (int)((ballY - BRK_BRICK_TOP) / BRK_BRICK_H);
                if (row >= 0 && row < BRK_ROWS && col >= 0 && col < BRK_COLS && bricks[row][col]) {
                    bricks[row][col] = false;
                    bricksLeft--;
                    score++;
                    ballVY = -ballVY;
                }

                if (ballY > BRK_FIELD_H) break; // missed - game over
                if (bricksLeft <= 0) { won = true; break; }
            }

            if (hasSprite) {
                spr.fillSprite(BGCOLOR);
                for (int r = 0; r < BRK_ROWS; r++) {
                    for (int c = 0; c < BRK_COLS; c++) {
                        if (!bricks[r][c]) continue;
                        uint16_t col = blend565(TFT_RED, TFT_GREEN, (uint8_t)(r * 255 / (BRK_ROWS - 1)));
                        spr.fillRect(c * BRK_BRICK_W + 1, BRK_BRICK_TOP + r * BRK_BRICK_H, BRK_BRICK_W - 2, BRK_BRICK_H - 2, col);
                    }
                }
                spr.fillRect((int)paddleX, BRK_FIELD_H - 6, BRK_PADDLE_W, BRK_PADDLE_H, FGCOLOR);
                spr.fillRect((int)ballX, (int)ballY, BRK_BALL_SIZE, BRK_BALL_SIZE, TFT_YELLOW);
                if (!launched) {
                    spr.setTextSize(FP);
                    spr.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
                    spr.drawCentreString("Sel: launch", BRK_FIELD_W / 2, BRK_FIELD_H / 2, SMOOTH_FONT);
                }
                spr.pushSprite(BRK_FIELD_X, BRK_FIELD_Y);
            }

            delay(16);
        }

        if (hasSprite) spr.deleteSprite();
        if (exitRequested) return;

        bool newRecord = score > best;
        if (newRecord) { best = score; saveHighScore(EEPROM_BREAKOUT_HIGHSCORE_ADDR, best); }

        if (!showGameOver(score, best, newRecord, won)) return;
    }
}

// ---------------------------------------------------------------------------
// High Scores - all four games' best results in one place.
// ---------------------------------------------------------------------------
static void highScoresScreen() {
    drawMainBorder();

    struct Row { const char* name; String value; uint16_t color; };
    Row rows[6] = {
        {"Snake",    String(loadHighScore(EEPROM_SNAKE_HIGHSCORE_ADDR)),    TFT_GREEN},
        {"Pong",     String(loadHighScore(EEPROM_PONG_WINS_ADDR)) + "W",    TFT_CYAN},
        {"Reflex",   String(loadHighScore(EEPROM_REFLEX_HIGHSCORE_ADDR)),   TFT_YELLOW},
        {"Flappy",   String(loadHighScore(EEPROM_FLAPPY_HIGHSCORE_ADDR)),   TFT_ORANGE},
        {"Simon",    String(loadHighScore(EEPROM_SIMON_HIGHSCORE_ADDR)),    TFT_MAGENTA},
        {"Breakout", String(loadHighScore(EEPROM_BREAKOUT_HIGHSCORE_ADDR)), TFT_RED},
    };

    tft.setTextSize(FP);
    tft.setTextColor(FGCOLOR, BGCOLOR);
    tft.drawCentreString("High Scores", WIDTH / 2, 28, SMOOTH_FONT);

    constexpr int colW = 58, rowH = 26, gap = 4, startX = 4, startY = 40;
    for (int i = 0; i < 6; i++) {
        int col = i % 2, row = i / 2;
        int x = startX + col * (colW + gap);
        int y = startY + row * rowH;

        tft.fillRoundRect(x, y, colW, rowH - 4, 5, rows[i].color);
        tft.setTextColor(BGCOLOR, rows[i].color);
        tft.drawCentreString(rows[i].name, x + colW / 2, y + 2, SMOOTH_FONT);
        tft.drawCentreString(rows[i].value, x + colW / 2, y + 12, SMOOTH_FONT);
    }

    tft.setTextColor(blend565(BGCOLOR, FGCOLOR, 170), BGCOLOR);
    tft.drawCentreString("Press any key", WIDTH / 2, 122, SMOOTH_FONT);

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

void gameMenu() {
    options = {
        {"Snake",       [=]() { snakeGame(); }},
        {"Pong",        [=]() { pongGame(); }},
        {"Reflex",      [=]() { reflexGame(); }},
        {"Flappy",      [=]() { flappyGame(); }},
        {"Simon",       [=]() { simonGame(); }},
        {"Breakout",    [=]() { breakoutGame(); }},
        {"High Scores", [=]() { highScoresScreen(); }},
        {"Main Menu",   [=]() { backToMenu(); }},
    };
    delay(200);
    loopOptions(options, false, true, "Game");
}
