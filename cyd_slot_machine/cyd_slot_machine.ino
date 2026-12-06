/*
 * CYD Slot Machine (ESP32-2432S028R "Cheap Yellow Display")
 *
 * Features:
 * - Horizontal (landscape) layout
 * - Touchscreen handle pull to spin
 * - 3-reel slot machine with animated spins
 * - Sound effects via speaker/buzzer on GPIO 26
 * - Fireworks + money rain celebration on wins
 * - Persistent running total of winnings (NVS)
 *
 * Board: ESP32-2432S028R (CYD)
 * Display: ILI9341 320x240 (TFT_eSPI)
 * Touch: XPT2046 (shared SPI bus)
 *
 * Libraries (PlatformIO will install via platformio.ini):
 *   - bodmer/TFT_eSPI
 *   - PaulStoffregen/XPT2046_Touchscreen
 */

#include <Arduino.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <Preferences.h>
#include <math.h>
#include <WiFi.h>
#include <time.h>

#if __has_include("secrets.h")
  #include "secrets.h"
  #define HAS_WIFI_CREDS 1
#else
  #define HAS_WIFI_CREDS 0
#endif

// ---------------------------------------------------------------------------
// Pins / hardware
// ---------------------------------------------------------------------------
static constexpr uint8_t TFT_BL_PIN = 21;

// Touch (separate SPI bus on CYD - do NOT share TFT SPI pins)
static constexpr uint8_t TOUCH_CLK  = 25;
static constexpr uint8_t TOUCH_MISO = 39;
static constexpr uint8_t TOUCH_MOSI = 32;
#ifndef TOUCH_CS
static constexpr uint8_t TOUCH_CS   = 33;
#endif
static constexpr uint8_t TOUCH_IRQ  = 36;

static constexpr uint8_t SPEAKER_PIN = 26;

// ---------------------------------------------------------------------------
// Display / touch
// ---------------------------------------------------------------------------
static constexpr int16_t SCREEN_W = 320;
static constexpr int16_t SCREEN_H = 240;

// Touch calibration for CYD in landscape rotation 1.
// Raw XPT2046 values are mapped to screen coordinates. If your touch feels
// mirrored or swapped, tweak these values and/or the swap/invert flags.
static constexpr int TOUCH_RAW_X_MIN = 200;
static constexpr int TOUCH_RAW_X_MAX = 3700;
static constexpr int TOUCH_RAW_Y_MIN = 240;
static constexpr int TOUCH_RAW_Y_MAX = 3800;
static constexpr bool TOUCH_SWAP_XY  = false;
static constexpr bool TOUCH_INV_X    = false;
static constexpr bool TOUCH_INV_Y    = false;

// Set to 1 to print raw/mapped touch coordinates to Serial for calibration.
static constexpr bool TOUCH_DEBUG    = false;

TFT_eSPI tft = TFT_eSPI();
SPIClass touchSPI = SPIClass(VSPI);
XPT2046_Touchscreen ts(TOUCH_CS, TOUCH_IRQ);
Preferences prefs;

// ---------------------------------------------------------------------------
// Colors
// ---------------------------------------------------------------------------
static constexpr uint16_t C_BG       = TFT_BLACK;
static constexpr uint16_t C_PANEL    = 0x1082; // dark gray
static constexpr uint16_t C_GOLD     = 0xFEA0;
static constexpr uint16_t C_FRAME    = 0xC618;
static constexpr uint16_t C_REEL_BG  = 0xFFFF;
static constexpr uint16_t C_RED      = TFT_RED;
static constexpr uint16_t C_GREEN    = TFT_GREEN;
static constexpr uint16_t C_TEXT     = TFT_WHITE;

// ---------------------------------------------------------------------------
// Game config
// ---------------------------------------------------------------------------
static constexpr int BET_AMOUNT    = 10;
static constexpr int START_CREDITS = 100;

enum Symbol : uint8_t { CHERRY = 0, LEMON, ORANGE, BELL, DIAMOND, SEVEN, SYM_COUNT };

static const char *SYMBOL_NAMES[SYM_COUNT] = {
  "CHERRY", "LEMON", "ORANGE", "BELL", "DIAMOND", "7"
};

// 3-of-a-kind payout multipliers (times BET_AMOUNT)
static const int PAYOUT_3[SYM_COUNT] = {
  2,  // CHERRY
  4,  // LEMON
  6,  // ORANGE
  10, // BELL
  20, // DIAMOND
  50  // SEVEN
};

// 2-of-a-kind payout (flat, times BET_AMOUNT)
static const int PAYOUT_2[SYM_COUNT] = {
  0, 1, 1, 2, 5, 10
};

struct GameState {
  int credits;
  int totalWinnings;
  int lastWin;
  Symbol reels[3];
  bool spinning;
} game;

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
static constexpr int16_t REEL_Y = 56;
static constexpr int16_t REEL_W = 68;
static constexpr int16_t REEL_H = 96;
static constexpr int16_t REEL_GAP = 8;
static constexpr int16_t REEL_X0 = 10; // first reel x

static constexpr int16_t HANDLE_CX = 285;
static constexpr int16_t HANDLE_BASE_Y = 168;
static constexpr int16_t HANDLE_TOP_Y = 72;   // knob rest Y
static constexpr int16_t HANDLE_MAX_PULL = 70; // max pixels knob moves down
static constexpr int16_t KNOB_R = 16;

static int16_t knobOffset = 0; // 0 = rest, >0 = pulled down
static bool pulling = false;
static int16_t pullStartY = 0;
static int16_t pullStartOffset = 0;

struct TouchPoint {
  int16_t x;
  int16_t y;
  bool pressed;
};

// ---------------------------------------------------------------------------
// Sound (non-blocking sequencer)
// ---------------------------------------------------------------------------
struct Note {
  uint16_t freq; // Hz, 0 = rest
  uint16_t ms;
};

// LEDC compatibility: Arduino-ESP32 2.x (ledcSetup/ledcAttachPin/ledcWriteTone(channel,...))
// vs 3.x (ledcAttach(pin,...)/ledcWriteTone(pin,...)).
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
static inline void sndInit() { ledcAttach(SPEAKER_PIN, 2000, 8); }
static inline void sndTone(uint32_t freq) { ledcWriteTone(SPEAKER_PIN, freq); }
#else
static inline void sndInit() { ledcSetup(0, 2000, 8); ledcAttachPin(SPEAKER_PIN, 0); }
static inline void sndTone(uint32_t freq) { ledcWriteTone(0, freq); }
#endif

static const Note SND_PULL[] = {
  {600, 40}, {500, 40}, {400, 40}, {300, 60}, {0, 0}
};
static const Note SND_TICK[] = {
  {1200, 18}, {0, 0}
};
static const Note SND_STOP[] = {
  {220, 60}, {0, 0}
};
static const Note SND_WIN[] = {
  {523, 100}, {659, 100}, {784, 100}, {1047, 180},
  {784, 80}, {1047, 260}, {0, 0}
};
static const Note SND_BIGWIN[] = {
  {523, 90}, {659, 90}, {784, 90}, {1047, 120},
  {1319, 120}, {1568, 120}, {2093, 300},
  {1568, 100}, {2093, 400}, {0, 0}
};
static const Note SND_LOSE[] = {
  {200, 120}, {150, 180}, {0, 0}
};
static const Note SND_COIN[] = {
  {1800, 30}, {2200, 30}, {0, 0}
};

static const Note *sndSeq = nullptr;
static int sndIndex = 0;
static unsigned long sndNext = 0;
static bool sndPlaying = false;

static void sndStart(const Note *seq) {
  sndSeq = seq;
  sndIndex = 0;
  sndNext = 0;
  sndPlaying = true;
}

static void sndStop() {
  sndPlaying = false;
  sndSeq = nullptr;
  sndTone(0);
}

static void sndUpdate() {
  if (!sndPlaying || !sndSeq) return;
  unsigned long now = millis();
  if (now < sndNext) return;
  const Note &n = sndSeq[sndIndex];
  if (n.ms == 0 && n.freq == 0) {
    sndStop();
    return;
  }
  if (n.freq == 0) {
    sndTone(0);
  } else {
    sndTone(n.freq);
  }
  sndNext = now + n.ms;
  sndIndex++;
}

// Play a short blocking tone (for quick feedback inside loops)
static void sndBeep(uint16_t freq, uint16_t ms) {
  sndTone(freq);
  delay(ms);
  sndTone(0);
}

// ---------------------------------------------------------------------------
// Utilities
// ---------------------------------------------------------------------------
static int16_t reelX(int i) { return REEL_X0 + i * (REEL_W + REEL_GAP); }

static bool inRect(int16_t x, int16_t y, int16_t rx, int16_t ry, int16_t rw, int16_t rh) {
  return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static uint16_t randColor() {
  // bright-ish random color
  uint8_t r = random(80, 256);
  uint8_t g = random(80, 256);
  uint8_t b = random(80, 256);
  return tft.color565(r, g, b);
}

// ---------------------------------------------------------------------------
// Touch
// ---------------------------------------------------------------------------

static TouchPoint readTouch() {
  TouchPoint tp{0, 0, false};
  if (!ts.touched()) return tp;

  TS_Point p = ts.getPoint();
  // Basic sanity filter (XPT2046 can report garbage when not firmly pressed)
  if (p.z < 200 || p.z > 4000) return tp;

  int16_t rx = map(p.x, TOUCH_RAW_X_MIN, TOUCH_RAW_X_MAX, 0, SCREEN_W);
  int16_t ry = map(p.y, TOUCH_RAW_Y_MIN, TOUCH_RAW_Y_MAX, 0, SCREEN_H);

  int16_t sx, sy;
  if (TOUCH_SWAP_XY) {
    sx = ry;
    sy = rx;
  } else {
    sx = rx;
    sy = ry;
  }
  if (TOUCH_INV_X) sx = SCREEN_W - 1 - sx;
  if (TOUCH_INV_Y) sy = SCREEN_H - 1 - sy;

  sx = constrain(sx, 0, SCREEN_W - 1);
  sy = constrain(sy, 0, SCREEN_H - 1);

  tp.x = sx;
  tp.y = sy;
  tp.pressed = true;

  if (TOUCH_DEBUG) {
    Serial.printf("Touch raw x=%d y=%d z=%d -> screen x=%d y=%d\n", p.x, p.y, p.z, sx, sy);
  }
  return tp;
}

// ---------------------------------------------------------------------------
// Drawing - symbols
// ---------------------------------------------------------------------------
static void drawSymbol(Symbol s, int16_t cx, int16_t cy) {
  switch (s) {
    case CHERRY: {
      // stems
      tft.drawLine(cx - 10, cy + 4, cx - 2, cy - 20, 0x7BE0); // green-brown
      tft.drawLine(cx - 10, cy + 4, cx - 3, cy - 20, 0x7BE0);
      tft.drawLine(cx + 10, cy + 4, cx + 2, cy - 20, 0x7BE0);
      tft.drawLine(cx + 10, cy + 4, cx + 3, cy - 20, 0x7BE0);
      tft.drawLine(cx - 2, cy - 20, cx + 2, cy - 20, 0x7BE0);
      // leaf
      tft.fillEllipse(cx + 8, cy - 24, 8, 4, TFT_GREEN);
      // cherries
      tft.fillCircle(cx - 10, cy + 10, 10, TFT_RED);
      tft.fillCircle(cx + 10, cy + 10, 10, 0xD000); // darker red
      tft.fillCircle(cx - 13, cy + 7, 3, 0xFDA0);  // highlight
      tft.fillCircle(cx + 7, cy + 7, 3, 0xFDA0);
      break;
    }
    case LEMON: {
      tft.fillEllipse(cx, cy + 2, 20, 14, TFT_YELLOW);
      tft.fillEllipse(cx, cy + 2, 20, 14, 0xFFE0);
      tft.drawEllipse(cx, cy + 2, 20, 14, 0xD6A0);
      // tip
      tft.fillTriangle(cx + 18, cy - 2, cx + 26, cy + 2, cx + 18, cy + 6, 0xC600);
      tft.fillTriangle(cx - 18, cy - 2, cx - 24, cy + 2, cx - 18, cy + 6, 0xC600);
      // leaf
      tft.fillEllipse(cx - 2, cy - 16, 7, 3, TFT_GREEN);
      break;
    }
    case ORANGE: {
      tft.fillCircle(cx, cy + 4, 18, 0xFD20);
      tft.drawCircle(cx, cy + 4, 18, 0xE400);
      // texture
      tft.drawCircle(cx, cy + 4, 10, 0xFC00);
      // stem
      tft.fillRect(cx - 2, cy - 18, 4, 7, 0x7A00);
      // leaf
      tft.fillEllipse(cx + 8, cy - 16, 9, 4, TFT_GREEN);
      break;
    }
    case BELL: {
      // bell body
      tft.fillEllipse(cx, cy + 8, 18, 16, 0xFEA0);
      tft.fillRect(cx - 20, cy + 8, 40, 14, C_REEL_BG); // mask bottom to make bell shape
      // redraw bottom curve
      tft.fillEllipse(cx, cy + 8, 18, 16, 0xFEA0);
      tft.fillRect(cx - 22, cy + 18, 44, 10, C_REEL_BG);
      tft.fillRoundRect(cx - 22, cy + 14, 44, 8, 2, 0xFEA0);
      // top dome
      tft.fillCircle(cx, cy - 8, 8, 0xFEA0);
      // knob
      tft.fillCircle(cx, cy - 18, 4, 0xFEC0);
      // clapper
      tft.fillCircle(cx, cy + 20, 4, 0xD580);
      // outline
      tft.drawLine(cx - 18, cy + 10, cx - 8, cy - 8, 0xD580);
      tft.drawLine(cx + 18, cy + 10, cx + 8, cy - 8, 0xD580);
      tft.drawCircle(cx, cy - 18, 4, 0xD580);
      break;
    }
    case DIAMOND: {
      // diamond polygon
      int16_t top = cy - 22;
      int16_t mid = cy - 8;
      int16_t bot = cy + 24;
      int16_t l = cx - 20;
      int16_t r = cx + 20;
      tft.fillTriangle(cx, top, r, mid, l, mid, 0x07FF); // cyan top
      tft.fillTriangle(l, mid, r, mid, cx, bot, 0x05DF); // darker bottom
      // facets
      tft.drawLine(cx, top, cx, bot, 0xAFFF);
      tft.drawLine(l, mid, cx - 6, top + 6, 0xAFFF);
      tft.drawLine(r, mid, cx + 6, top + 6, 0xAFFF);
      tft.drawTriangle(cx, top, r, mid, l, mid, TFT_WHITE);
      tft.drawLine(l, mid, cx, bot, TFT_WHITE);
      tft.drawLine(r, mid, cx, bot, TFT_WHITE);
      tft.drawLine(l, mid, r, mid, TFT_WHITE);
      break;
    }
    case SEVEN: {
      // shadow
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(0x8000, C_REEL_BG);
      tft.drawString("7", cx + 2, cy + 4, 6);
      // main
      tft.setTextColor(TFT_RED, C_REEL_BG);
      tft.drawString("7", cx, cy + 2, 6);
      // small outline effect (cheap)
      tft.setTextColor(0xFBE0, C_REEL_BG);
      tft.drawString("7", cx - 1, cy + 1, 6);
      tft.setTextColor(TFT_RED, C_REEL_BG);
      tft.drawString("7", cx, cy + 2, 6);
      break;
    }
    default:
      break;
  }
}

// ---------------------------------------------------------------------------
// Drawing - reels / frame / handle / UI
// ---------------------------------------------------------------------------
static void drawReel(int index, Symbol sym) {
  int16_t x = reelX(index);
  int16_t y = REEL_Y;

  // outer frame
  tft.fillRoundRect(x - 2, y - 2, REEL_W + 4, REEL_H + 4, 6, C_FRAME);
  // inner background
  tft.fillRoundRect(x, y, REEL_W, REEL_H, 4, C_REEL_BG);
  // symbol
  drawSymbol(sym, x + REEL_W / 2, y + REEL_H / 2);
}

static void drawReelBlur(int index, int phase) {
  // Simple "spinning" look: colored horizontal strips + motion lines
  int16_t x = reelX(index);
  int16_t y = REEL_Y;
  tft.fillRoundRect(x - 2, y - 2, REEL_W + 4, REEL_H + 4, 6, C_FRAME);
  tft.fillRoundRect(x, y, REEL_W, REEL_H, 4, C_REEL_BG);

  // draw a few blurred symbol hints
  for (int i = 0; i < 4; i++) {
    int16_t yy = y + 10 + ((i * 28 + phase * 12) % (REEL_H - 20));
    uint16_t col = (i % 2 == 0) ? 0xC618 : 0xE71C;
    tft.fillRoundRect(x + 10, yy, REEL_W - 20, 12, 3, col);
  }
  // center window highlight
  tft.drawRoundRect(x + 3, y + REEL_H / 2 - 22, REEL_W - 6, 44, 4, TFT_RED);
}

static void drawHandle(int16_t offset) {
  // Clear handle area
  int16_t hx = HANDLE_CX - 40;
  int16_t hy = HANDLE_TOP_Y - 30;
  int16_t hw = 80;
  int16_t hh = HANDLE_BASE_Y - HANDLE_TOP_Y + 70;
  tft.fillRect(hx, hy, hw, hh, C_BG);

  // Slot track
  tft.fillRoundRect(HANDLE_CX - 10, HANDLE_TOP_Y - 5, 20, HANDLE_MAX_PULL + KNOB_R * 2 + 10, 8, 0x2104);
  tft.drawRoundRect(HANDLE_CX - 10, HANDLE_TOP_Y - 5, 20, HANDLE_MAX_PULL + KNOB_R * 2 + 10, 8, 0x8410);

  // Shaft
  int16_t knobY = HANDLE_TOP_Y + offset;
  int16_t shaftTop = knobY + KNOB_R;
  int16_t shaftBot = HANDLE_BASE_Y;
  tft.fillRoundRect(HANDLE_CX - 5, shaftTop, 10, shaftBot - shaftTop, 3, 0xC618);
  tft.drawRoundRect(HANDLE_CX - 5, shaftTop, 10, shaftBot - shaftTop, 3, 0x8410);

  // Base housing
  tft.fillRoundRect(HANDLE_CX - 22, HANDLE_BASE_Y - 5, 44, 34, 6, 0x4208);
  tft.fillRoundRect(HANDLE_CX - 18, HANDLE_BASE_Y - 1, 36, 26, 4, 0x8410);
  tft.drawRoundRect(HANDLE_CX - 22, HANDLE_BASE_Y - 5, 44, 34, 6, 0xC618);

  // Knob shadow
  tft.fillCircle(HANDLE_CX + 2, knobY + 2, KNOB_R, 0x2104);
  // Knob
  tft.fillCircle(HANDLE_CX, knobY, KNOB_R, TFT_RED);
  tft.fillCircle(HANDLE_CX - 5, knobY - 5, 5, 0xFD20); // highlight
  tft.drawCircle(HANDLE_CX, knobY, KNOB_R, 0xFBE0);

  // Label
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(0xAD55, C_BG);
  tft.drawString("PULL", HANDLE_CX, HANDLE_BASE_Y + 32, 2);
}

static void drawHeader() {
  tft.fillRect(0, 0, SCREEN_W, 50, C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(C_GOLD, C_BG);
  tft.drawString("SLOT MACHINE", 10, 4, 4);

  tft.setTextDatum(TR_DATUM);
  tft.setTextColor(TFT_GREEN, C_BG);
  tft.drawString("WINNINGS: $" + String(game.totalWinnings), 310, 6, 2);
  tft.setTextColor(TFT_CYAN, C_BG);
  tft.drawString("CREDITS: $" + String(game.credits), 310, 24, 2);
}

static void drawFooter(const String &msg, uint16_t color = TFT_WHITE) {
  tft.fillRect(0, 200, 250, 40, C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(color, C_BG);
  tft.drawString(msg, 10, 205, 2);
  tft.setTextColor(0x8410, C_BG);
  tft.drawString("Last win: $" + String(game.lastWin) + "   Bet: $" + String(BET_AMOUNT), 10, 224, 2);
}

static void drawReelFrame() {
  // Decorative frame around reels
  int16_t fx = REEL_X0 - 8;
  int16_t fy = REEL_Y - 10;
  int16_t fw = 3 * REEL_W + 2 * REEL_GAP + 16;
  int16_t fh = REEL_H + 20;
  tft.drawRoundRect(fx, fy, fw, fh, 8, C_GOLD);
  tft.drawRoundRect(fx - 1, fy - 1, fw + 2, fh + 2, 9, 0xD580);

  // payline markers
  int16_t midY = REEL_Y + REEL_H / 2;
  tft.fillTriangle(fx - 6, midY - 6, fx - 6, midY + 6, fx + 2, midY, TFT_RED);
  tft.fillTriangle(fx + fw + 6, midY - 6, fx + fw + 6, midY + 6, fx + fw - 2, midY, TFT_RED);
}

static void drawPaytable() {
  int16_t y = 158;
  tft.fillRect(0, y - 2, 246, 42, C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(C_GOLD, C_BG);
  tft.drawString("PAYOUTS (3x):  777=$1000 JACKPOT", 10, y, 1);
  tft.setTextColor(0xFBE0, C_BG); // light yellow
  tft.drawString("DIA=$200  BEL=$100  ORG=$60", 10, y + 11, 1);
  tft.setTextColor(0xAD55, C_BG); // light gray
  tft.drawString("LEM=$40  CHR=$20  2x=bonus", 10, y + 22, 1);
}

static void drawMenuButton() {
  // small menu button in footer-right
  tft.fillRoundRect(250, 206, 60, 28, 4, 0x2104);
  tft.drawRoundRect(250, 206, 60, 28, 4, 0x8410);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, 0x2104);
  tft.drawString("MENU", 280, 220, 2);
}

static bool menuButtonTouched(int16_t x, int16_t y) {
  return inRect(x, y, 250, 206, 60, 28);
}

static void drawUI() {
  tft.fillScreen(C_BG);
  drawHeader();
  drawReelFrame();
  for (int i = 0; i < 3; i++) drawReel(i, game.reels[i]);
  drawPaytable();
  drawHandle(knobOffset);
  drawFooter("Pull the handle to spin!", 0xAD55);
  drawMenuButton();
}

// ---------------------------------------------------------------------------
// Game logic
// ---------------------------------------------------------------------------
static Symbol randomSymbol() {
  return (Symbol)random(0, SYM_COUNT);
}

static void animateSpinTo(const Symbol result[3]) {
  // Staggered stop times (ms from spin start)
  const unsigned long stopAt[3] = {900, 1500, 2100};
  bool stopped[3] = {false, false, false};
  unsigned long start = millis();
  int phase = 0;

  while (!(stopped[0] && stopped[1] && stopped[2])) {
    unsigned long elapsed = millis() - start;
    phase++;

    for (int i = 0; i < 3; i++) {
      if (stopped[i]) continue;
      if (elapsed >= stopAt[i]) {
        game.reels[i] = result[i];
        drawReel(i, game.reels[i]);
        stopped[i] = true;
        sndBeep(220 + i * 80, 60);
      } else {
        // show a cycling symbol / blur
        if (phase % 2 == 0) {
          game.reels[i] = randomSymbol();
          drawReel(i, game.reels[i]);
        } else {
          drawReelBlur(i, phase);
        }
      }
    }

    // tick sound (non-blocking-ish)
    if (phase % 3 == 0) sndBeep(900 + (phase % 5) * 60, 10);
    delay(60);
  }
}

static int evaluateWin(const Symbol r[3], String &label) {
  // 3 of a kind
  if (r[0] == r[1] && r[1] == r[2]) {
    if (r[0] == SEVEN) {
      label = "JACKPOT 777!!!";
      return 1000; // flat jackpot bonus
    }
    label = String(SYMBOL_NAMES[r[0]]) + " x3!";
    return BET_AMOUNT * PAYOUT_3[r[0]];
  }

  // 2 of a kind (any pair)
  Symbol matched;
  int matchCount = 0;
  if (r[0] == r[1]) { matched = r[0]; matchCount = 2; }
  else if (r[1] == r[2]) { matched = r[1]; matchCount = 2; }
  else if (r[0] == r[2]) { matched = r[0]; matchCount = 2; }

  if (matchCount == 2) {
    int p = PAYOUT_2[matched];
    if (p > 0) {
      label = String(SYMBOL_NAMES[matched]) + " x2!";
      return BET_AMOUNT * p;
    }
  }

  label = "No win - try again!";
  return 0;
}

// ---------------------------------------------------------------------------
// Celebration effects: fireworks + money rain
// ---------------------------------------------------------------------------
struct FParticle {
  float x, y;
  float px, py; // previous position for erase
  float vx, vy;
  int life;     // frames remaining
  uint16_t color;
  bool active;
};

struct Coin {
  float x, y;
  float px, py;
  float vy;
  float vx;
  bool active;
};

static constexpr int MAX_FP = 90;
static constexpr int MAX_COINS = 28;
static FParticle fps[MAX_FP];
static Coin coins[MAX_COINS];

static void spawnFirework(float cx, float cy) {
  uint16_t col = randColor();
  int count = 18 + random(0, 10);
  for (int i = 0; i < MAX_FP && count > 0; i++) {
    if (fps[i].active) continue;
    float ang = random(0, 628) / 100.0f; // 0..2*pi
    float spd = random(10, 40) / 10.0f;
    fps[i].x = cx;
    fps[i].y = cy;
    fps[i].px = cx;
    fps[i].py = cy;
    fps[i].vx = cosf(ang) * spd;
    fps[i].vy = sinf(ang) * spd;
    fps[i].life = 30 + random(0, 25);
    fps[i].color = (random(0, 3) == 0) ? TFT_WHITE : col;
    fps[i].active = true;
    count--;
  }
}

static void spawnCoin() {
  for (int i = 0; i < MAX_COINS; i++) {
    if (coins[i].active) continue;
    coins[i].x = random(10, SCREEN_W - 10);
    coins[i].y = -5;
    coins[i].px = coins[i].x;
    coins[i].py = coins[i].y;
    coins[i].vy = random(15, 35) / 10.0f;
    coins[i].vx = random(-10, 10) / 10.0f;
    coins[i].active = true;
    return;
  }
}

static void celebration(int winAmount, bool jackpot = false) {
  // Full-screen takeover
  tft.fillScreen(TFT_BLACK);

  // Title
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(jackpot ? TFT_RED : C_GOLD, TFT_BLACK);
  tft.drawString(jackpot ? "JACKPOT!!!" : "WINNER!", SCREEN_W / 2, 30, 4);
  tft.setTextColor(TFT_GREEN, TFT_BLACK);
  tft.drawString("+$" + String(winAmount), SCREEN_W / 2, 60, 4);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("Total: $" + String(game.totalWinnings), SCREEN_W / 2, 90, 2);

  for (int i = 0; i < MAX_FP; i++) fps[i].active = false;
  for (int i = 0; i < MAX_COINS; i++) coins[i].active = false;

  unsigned long start = millis();
  unsigned long lastSpawn = 0;
  unsigned long lastCoin = 0;
  unsigned long lastSound = 0;
  int bursts = 0;
  bool bigWin = jackpot || (winAmount >= BET_AMOUNT * 10);

  // Opening fanfare (blocking but short)
  if (jackpot) {
    const uint16_t notes[] = {523,659,784,1047,1319,1568,2093,1568,2093,2637};
    for (int i = 0; i < 10; i++) { sndBeep(notes[i], 100); }
  } else if (bigWin) {
    const uint16_t notes[] = {523, 659, 784, 1047, 1319, 1568, 2093};
    for (int i = 0; i < 7; i++) { sndBeep(notes[i], 90); }
  } else {
    const uint16_t notes[] = {523, 659, 784, 1047};
    for (int i = 0; i < 4; i++) { sndBeep(notes[i], 100); }
  }

  unsigned long duration = jackpot ? 7000 : 4500;
  while (millis() - start < duration) {
    unsigned long now = millis();

    // Spawn firework bursts periodically
    int maxBursts = jackpot ? 16 : 8;
    if (now - lastSpawn > (jackpot ? 260 : 450) && bursts < maxBursts) {
      float fx = random(40, SCREEN_W - 40);
      float fy = random(40, 150);
      spawnFirework(fx, fy);
      if (jackpot && random(0,2)==0) spawnFirework(random(40,SCREEN_W-40), random(30,140));
      lastSpawn = now;
      bursts++;
      // sparkle beep
      sndBeep(1200 + random(0, 800), 10);
    }

    // Spawn coins
    if (now - lastCoin > (jackpot ? 70 : 120)) {
      spawnCoin();
      if (random(0, 3) == 0) spawnCoin();
      if (jackpot) spawnCoin();
      lastCoin = now;
    }

    // Occasional coin tinkle
    if (now - lastSound > 300) {
      sndBeep(1800 + random(0, 600), 8);
      lastSound = now;
    }

    // Update & draw particles
    for (int i = 0; i < MAX_FP; i++) {
      if (!fps[i].active) continue;
      // erase old
      tft.fillCircle((int)fps[i].px, (int)fps[i].py, 2, TFT_BLACK);

      // physics
      fps[i].px = fps[i].x;
      fps[i].py = fps[i].y;
      fps[i].x += fps[i].vx;
      fps[i].y += fps[i].vy;
      fps[i].vy += 0.12f; // gravity
      fps[i].vx *= 0.98f;
      fps[i].life--;

      if (fps[i].life <= 0 || fps[i].y > SCREEN_H + 5 || fps[i].x < -5 || fps[i].x > SCREEN_W + 5) {
        fps[i].active = false;
        continue;
      }
      // draw new
      uint16_t c = fps[i].color;
      if (fps[i].life < 10) c = 0x8410; // fade to dim
      tft.fillCircle((int)fps[i].x, (int)fps[i].y, 2, c);
    }

    // Update & draw coins
    for (int i = 0; i < MAX_COINS; i++) {
      if (!coins[i].active) continue;
      // erase old (coin is a small circle with '$')
      tft.fillCircle((int)coins[i].px, (int)coins[i].py, 7, TFT_BLACK);

      coins[i].px = coins[i].x;
      coins[i].py = coins[i].y;
      coins[i].x += coins[i].vx;
      coins[i].y += coins[i].vy;
      coins[i].vy += 0.05f;
      if (coins[i].vy > 4.0f) coins[i].vy = 4.0f;

      if (coins[i].y > SCREEN_H + 10) {
        coins[i].active = false;
        continue;
      }
      if (coins[i].x < 8) { coins[i].x = 8; coins[i].vx = -coins[i].vx * 0.6f; }
      if (coins[i].x > SCREEN_W - 8) { coins[i].x = SCREEN_W - 8; coins[i].vx = -coins[i].vx * 0.6f; }

      // draw coin
      tft.fillCircle((int)coins[i].x, (int)coins[i].y, 6, C_GOLD);
      tft.drawCircle((int)coins[i].x, (int)coins[i].y, 6, 0xD580);
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(0x8400, C_GOLD);
      tft.drawString("$", (int)coins[i].x, (int)coins[i].y, 1);
    }

    // Keep the winner text visible (redraw occasionally in case particles erased it)
    if (random(0, 20) == 0) {
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(jackpot ? TFT_RED : C_GOLD, TFT_BLACK);
      tft.drawString(jackpot ? "JACKPOT!!!" : "WINNER!", SCREEN_W / 2, 30, 4);
      tft.setTextColor(TFT_GREEN, TFT_BLACK);
      tft.drawString("+$" + String(winAmount), SCREEN_W / 2, 60, 4);
    }

    delay(30);
  }

  // Let sound finish naturally
  sndStop();
}

// ---------------------------------------------------------------------------
// Spin flow
// ---------------------------------------------------------------------------
static void saveTotals() {
  prefs.putInt("credits", game.credits);
  prefs.putInt("totalWin", game.totalWinnings);
  prefs.putInt("lastWin", game.lastWin);
}

static String todayString() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 50)) return String("");
  char buf[16];
  strftime(buf, sizeof(buf), "%Y-%m-%d", &timeinfo);
  return String(buf);
}

static void maybeDailyRefill() {
  String today = todayString();
  if (today.length() == 0) return; // no valid time
  String last = prefs.getString("lastRefill", "");
  if (today != last) {
    if (game.credits < START_CREDITS) {
      game.credits = START_CREDITS;
    }
    prefs.putString("lastRefill", today);
    saveTotals();
    Serial.println("Daily refill applied for " + today);
  }
}

static void trySyncTime() {
#if HAS_WIFI_CREDS
  Serial.println("WiFi: connecting for NTP time sync...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 7000) {
    delay(250);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("WiFi connected, syncing time...");
    // UTC offset 0 by default; daily refill only needs day boundary.
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    struct tm timeinfo;
    if (getLocalTime(&timeinfo, 5000)) {
      Serial.println("Time synced.");
      maybeDailyRefill();
    } else {
      Serial.println("NTP sync failed.");
    }
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  } else {
    Serial.println("WiFi connect failed (daily refill will use fallback).");
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
#else
  Serial.println("No WiFi credentials (src/secrets.h). Daily refill uses fallback.");
#endif
}

static void doSpin() {
  if (game.spinning) return;
  if (game.credits < BET_AMOUNT) {
    // Auto-refill so the player is never stuck (daily/when-broke refresh).
    game.credits = START_CREDITS;
    saveTotals();
    drawHeader();
    drawFooter("Credits refilled to $100!", TFT_GREEN);
    sndBeep(500, 70);
    sndBeep(800, 70);
    sndBeep(1100, 100);
    delay(400);
  }

  game.spinning = true;
  game.credits -= BET_AMOUNT;
  game.lastWin = 0;
  drawHeader();
  drawFooter("Spinning...", TFT_YELLOW);

  // Animate handle pull-down then release
  for (int o = knobOffset; o <= HANDLE_MAX_PULL; o += 8) {
    knobOffset = o;
    drawHandle(knobOffset);
    sndBeep(500 - o * 3, 8);
    delay(10);
  }
  knobOffset = HANDLE_MAX_PULL;
  drawHandle(knobOffset);
  delay(80);
  // spring back
  for (int o = HANDLE_MAX_PULL; o >= 0; o -= 10) {
    knobOffset = o;
    drawHandle(knobOffset);
    delay(10);
  }
  knobOffset = 0;
  drawHandle(knobOffset);

  // Determine result
  Symbol result[3] = { randomSymbol(), randomSymbol(), randomSymbol() };

  // Small house edge tweak? no, keep it fair/fun.
  // Animate
  animateSpinTo(result);

  // Evaluate
  String label;
  int win = evaluateWin(game.reels, label);
  game.lastWin = win;

  if (win > 0) {
    bool jackpot = (label.indexOf("JACKPOT") >= 0);
    game.credits += win;
    game.totalWinnings += win;
    saveTotals();
    drawHeader();
    drawFooter(label + "  +$" + String(win), jackpot ? C_GOLD : TFT_GREEN);

    // Brief pause then celebration
    sndBeep(800, 80);
    sndBeep(1200, 120);
    delay(400);
    celebration(win, jackpot);

    // Restore UI after celebration
    drawUI();
    drawFooter(label + "  +$" + String(win), jackpot ? C_GOLD : TFT_GREEN);
  } else {
    saveTotals();
    drawHeader();
    drawFooter(label, 0xAD55);
    // lose sound
    sndStart(SND_LOSE);
    unsigned long t0 = millis();
    while (millis() - t0 < 350) { sndUpdate(); delay(10); }
    sndStop();
  }

  game.spinning = false;
}

// ---------------------------------------------------------------------------
// Setup / loop
// ---------------------------------------------------------------------------
static void resetCredits() {
  game.credits = START_CREDITS;
  // Keep totalWinnings as lifetime total? Or reset it too? 
  // "Running total of winnings" sounds like lifetime/session total; keep it.
  saveTotals();
  drawHeader();
  drawFooter("Credits reset! Pull to spin.", TFT_GREEN);
  sndBeep(600, 60);
  sndBeep(900, 100);
}


// ---------------------------------------------------------------------------
// Menu / Launcher
// ---------------------------------------------------------------------------

static void runSlotMachine() {
  game.spinning = false;
  drawUI();
  drawMenuButton();
  drawFooter("Pull handle to spin!", 0xAD55);

  bool wasPressed = false;
  unsigned long lastTouchMs = 0;

  while (true) {
    sndUpdate();

    // Periodic daily-refill check (works when NTP time is available).
    static unsigned long lastDayCheck = 0;
    if (millis() - lastDayCheck > 60000) {
      lastDayCheck = millis();
      maybeDailyRefill();
    }

    if (game.spinning) {
      delay(10);
      continue;
    }

    TouchPoint tp = readTouch();
    unsigned long now = millis();

    // Basic debounce / rate limit
    if (tp.pressed && (now - lastTouchMs < 30)) {
      continue;
    }
    if (tp.pressed) lastTouchMs = now;

    // Handle touch release
    if (!tp.pressed && wasPressed) {
      wasPressed = false;
      if (pulling) {
        pulling = false;
        if (knobOffset > 40) {
          // Pulled far enough: spin!
          doSpin();
          drawMenuButton();
        } else if (knobOffset < 6) {
          // Quick tap on handle: auto-pull + spin for convenience.
          doSpin();
          drawMenuButton();
        } else {
          // Partial pull: spring back without spinning.
          for (int o = knobOffset; o >= 0; o -= 10) {
            knobOffset = o;
            drawHandle(knobOffset);
            delay(10);
          }
          knobOffset = 0;
          drawHandle(knobOffset);
        }
      }
      delay(20);
      continue;
    }

    if (!tp.pressed) {
      wasPressed = false;
      delay(20);
      continue;
    }

    // Touch is pressed
    if (!wasPressed) {
      wasPressed = true;

      // Menu button
      if (menuButtonTouched(tp.x, tp.y)) {
        sndBeep(600, 40);
        return; // back to launcher menu
      }

      // If out of credits, auto-refill happens in doSpin(), but also allow tap on footer.
      if (game.credits < BET_AMOUNT && inRect(tp.x, tp.y, 0, 195, 250, 45)) {
        resetCredits();
        drawMenuButton();
        delay(250);
        continue;
      }

      // Check if touch is on the knob/handle area to start pull
      int16_t knobY = HANDLE_TOP_Y + knobOffset;
      bool onKnob = (abs(tp.x - HANDLE_CX) <= 35 && abs(tp.y - knobY) <= 35);
      bool onShaft = inRect(tp.x, tp.y, HANDLE_CX - 25, HANDLE_TOP_Y - 20, 50, HANDLE_MAX_PULL + 60);

      if (onKnob || onShaft) {
        pulling = true;
        pullStartY = tp.y;
        pullStartOffset = knobOffset;
        // small feedback
        sndBeep(500, 15);
      } else {
        // Also allow tap on "SPIN" / handle base area as convenience
        if (inRect(tp.x, tp.y, HANDLE_CX - 45, HANDLE_TOP_Y - 30, 90, HANDLE_BASE_Y - HANDLE_TOP_Y + 70)) {
          pulling = true;
          pullStartY = tp.y;
          pullStartOffset = knobOffset;
          sndBeep(500, 15);
        }
      }
    } else {
      // Continued touch (drag)
      if (pulling) {
        int16_t delta = tp.y - pullStartY;
        int16_t newOffset = constrain(pullStartOffset + delta, 0, HANDLE_MAX_PULL);

        // Only redraw if changed meaningfully (reduces flicker)
        if (abs(newOffset - knobOffset) >= 3) {
          knobOffset = newOffset;
          drawHandle(knobOffset);
          // subtle pull sound
          if (knobOffset % 12 < 4) {
            sndTone(300 + knobOffset * 4);
            delay(5);
            sndTone(0);
          }
        }
      }
    }

    delay(15);
  }
}

// ---------------------------------------------------------------------------
// Example game: Lucky Dice (simple starter game for beginners)
// ---------------------------------------------------------------------------
static const int DICE_SIDES[] = {4,6,8,10,12,20,3,5,16,24,30,100,7,9,11,13,14,15,17,18,19,22,34,50,60};
static const int DICE_SIDES_COUNT = sizeof(DICE_SIDES) / sizeof(DICE_SIDES[0]);

static void drawDiceValueBox(int16_t x, int16_t y, int16_t w, int16_t h, int value, bool empty) {
  tft.fillRoundRect(x, y, w, h, 8, TFT_WHITE);
  tft.drawRoundRect(x, y, w, h, 8, C_GOLD);
  tft.setTextDatum(MC_DATUM);
  if (empty) {
    tft.setTextColor(0x8410, TFT_WHITE);
    tft.drawString("?", x + w / 2, y + h / 2 + 1, 4);
  } else {
    tft.setTextColor(TFT_RED, TFT_WHITE);
    int font = (value >= 10) ? 2 : 4;
    tft.drawString(String(value), x + w / 2, y + h / 2 + 1, font);
  }
}

static void drawDiceControls(int sides, int diceCount) {
  // Config labels
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, C_BG);
  tft.drawString("Sides", 60, 44, 2);
  tft.drawString("Count", 220, 44, 2);

  // Sides controls
  tft.fillRoundRect(10, 54, 28, 24, 4, 0x2104);
  tft.drawRoundRect(10, 54, 28, 24, 4, 0x8410);
  tft.setTextColor(TFT_WHITE, 0x2104);
  tft.drawString("-", 24, 66, 2);
  tft.fillRoundRect(82, 54, 28, 24, 4, 0x2104);
  tft.drawRoundRect(82, 54, 28, 24, 4, 0x8410);
  tft.drawString("+", 96, 66, 2);
  tft.fillRect(40, 54, 40, 24, C_BG);
  tft.setTextColor(TFT_CYAN, C_BG);
  tft.drawString("d" + String(sides), 60, 66, 2);

  // Count controls
  tft.fillRoundRect(170, 54, 28, 24, 4, 0x2104);
  tft.drawRoundRect(170, 54, 28, 24, 4, 0x8410);
  tft.setTextColor(TFT_WHITE, 0x2104);
  tft.drawString("-", 184, 66, 2);
  tft.fillRoundRect(242, 54, 28, 24, 4, 0x2104);
  tft.drawRoundRect(242, 54, 28, 24, 4, 0x8410);
  tft.drawString("+", 256, 66, 2);
  tft.fillRect(200, 54, 40, 24, C_BG);
  tft.setTextColor(TFT_CYAN, C_BG);
  tft.drawString(String(diceCount), 220, 66, 2);
}

static void drawDiceValues(int diceCount, const int *values, bool hasRoll) {
  // clear dice area
  tft.fillRect(0, 86, 320, 62, C_BG);
  int16_t boxW = 44;
  int16_t boxH = 50;
  int16_t gap = 6;
  int16_t totalW = diceCount * boxW + (diceCount - 1) * gap;
  int16_t startX = (SCREEN_W - totalW) / 2;
  for (int i = 0; i < diceCount; i++) {
    drawDiceValueBox(startX + i * (boxW + gap), 92, boxW, boxH, values[i], !hasRoll);
  }
}

static void drawDiceStats(int diceCount, const int *values, bool hasRoll, int rolls, int total) {
  tft.fillRect(0, 152, 320, 34, C_BG);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(TFT_CYAN, C_BG);
  if (hasRoll) {
    int sum = 0;
    for (int i = 0; i < diceCount; i++) sum += values[i];
    tft.drawString("Roll sum: " + String(sum), SCREEN_W / 2, 154, 2);
  } else {
    tft.drawString("Pick dice and tap ROLL", SCREEN_W / 2, 154, 2);
  }
  String stats = "Rolls: " + String(rolls) + "   Total: " + String(total);
  tft.drawString(stats, SCREEN_W / 2, 170, 2);
}

static void drawDiceButtons() {
  // ROLL button (centered text)
  tft.fillRoundRect(40, 194, 120, 38, 8, TFT_GREEN);
  tft.drawRoundRect(40, 194, 120, 38, 8, TFT_WHITE);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_BLACK, TFT_GREEN);
  tft.drawString("ROLL", 100, 213, 4);

  // MENU button
  tft.fillRoundRect(190, 194, 90, 38, 8, 0x2104);
  tft.drawRoundRect(190, 194, 90, 38, 8, 0x8410);
  tft.setTextColor(TFT_WHITE, 0x2104);
  tft.drawString("MENU", 235, 213, 2);
}

static void drawDiceScreen(int sides, int diceCount, const int *values, bool hasRoll, int rolls, int total) {
  tft.fillScreen(C_BG);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(C_GOLD, C_BG);
  tft.drawString("LUCKY DICE", SCREEN_W / 2, 6, 4);
  drawDiceControls(sides, diceCount);
  drawDiceValues(diceCount, values, hasRoll);
  drawDiceStats(diceCount, values, hasRoll, rolls, total);
  drawDiceButtons();
}

static void runLuckyDice() {
  int sidesIndex = 1; // d6 default (index in DICE_SIDES)
  int sides = DICE_SIDES[sidesIndex];
  int diceCount = 1;
  int rolls = 0;
  int total = 0;
  int values[6] = {0, 0, 0, 0, 0, 0};
  bool hasRoll = false;

  drawDiceScreen(sides, diceCount, values, hasRoll, rolls, total);

  bool wasPressed = false;
  while (true) {
    TouchPoint tp = readTouch();
    if (!tp.pressed) { wasPressed = false; delay(20); continue; }
    if (wasPressed) { delay(20); continue; }
    wasPressed = true;

    // MENU
    if (inRect(tp.x, tp.y, 190, 194, 90, 38)) {
      sndBeep(600, 40);
      return; // back to menu
    }

    // Sides minus/plus (cycle through DICE_SIDES list in given order)
    if (inRect(tp.x, tp.y, 10, 54, 28, 24)) {
      sidesIndex = (sidesIndex - 1 + DICE_SIDES_COUNT) % DICE_SIDES_COUNT;
      sides = DICE_SIDES[sidesIndex];
      sndBeep(500, 30);
      drawDiceControls(sides, diceCount);
      delay(120); continue;
    }
    if (inRect(tp.x, tp.y, 82, 54, 28, 24)) {
      sidesIndex = (sidesIndex + 1) % DICE_SIDES_COUNT;
      sides = DICE_SIDES[sidesIndex];
      sndBeep(600, 30);
      drawDiceControls(sides, diceCount);
      delay(120); continue;
    }

    // Count minus/plus
    if (inRect(tp.x, tp.y, 170, 54, 28, 24)) {
      if (diceCount > 1) {
        diceCount--;
        sndBeep(500, 30);
        drawDiceControls(sides, diceCount);
        drawDiceValues(diceCount, values, hasRoll);
        drawDiceStats(diceCount, values, hasRoll, rolls, total);
      }
      delay(120); continue;
    }
    if (inRect(tp.x, tp.y, 242, 54, 28, 24)) {
      if (diceCount < 6) {
        diceCount++;
        sndBeep(600, 30);
        drawDiceControls(sides, diceCount);
        drawDiceValues(diceCount, values, hasRoll);
        drawDiceStats(diceCount, values, hasRoll, rolls, total);
      }
      delay(120); continue;
    }

    // ROLL
    if (inRect(tp.x, tp.y, 40, 194, 120, 38)) {
      // roll animation (update only values/stats to avoid flashing)
      hasRoll = true;
      for (int i = 0; i < 10; i++) {
        for (int d = 0; d < diceCount; d++) values[d] = random(1, sides + 1);
        drawDiceValues(diceCount, values, hasRoll);
        drawDiceStats(diceCount, values, hasRoll, rolls, total);
        sndBeep(300 + i * 50, 20);
        delay(40);
      }
      int sum = 0;
      for (int d = 0; d < diceCount; d++) {
        values[d] = random(1, sides + 1);
        sum += values[d];
      }
      rolls++;
      total += sum;
      sndBeep(900, 100);
      drawDiceValues(diceCount, values, hasRoll);
      drawDiceStats(diceCount, values, hasRoll, rolls, total);
      delay(200);
    }

    delay(20);
  }
}

// ---------------------------------------------------------------------------
// Game: Reaction Test
// ---------------------------------------------------------------------------
static void runReaction() {
  int bestMs = -1;
  tft.fillScreen(C_BG);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(C_GOLD, C_BG);
  tft.drawString("REACTION TEST", SCREEN_W / 2, 10, 4);
  tft.setTextColor(TFT_WHITE, C_BG);
  tft.drawString("Tap START, wait for GREEN, then tap!", SCREEN_W / 2, 44, 2);

  auto drawButtons = [&]() {
    tft.fillRoundRect(40, 190, 120, 40, 8, TFT_GREEN);
    tft.drawRoundRect(40, 190, 120, 40, 8, TFT_WHITE);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_BLACK, TFT_GREEN);
    tft.drawString("START", 100, 210, 4);

    tft.fillRoundRect(190, 190, 90, 40, 8, 0x2104);
    tft.drawRoundRect(190, 190, 90, 40, 8, 0x8410);
    tft.setTextColor(TFT_WHITE, 0x2104);
    tft.drawString("MENU", 235, 210, 2);
  };

  auto drawStatus = [&](const String &msg, uint16_t color) {
    tft.fillRect(0, 70, 320, 110, C_BG);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(color, C_BG);
    tft.drawString(msg, SCREEN_W / 2, 110, 4);
    if (bestMs >= 0) {
      tft.setTextColor(TFT_CYAN, C_BG);
      tft.drawString("Best: " + String(bestMs) + " ms", SCREEN_W / 2, 150, 2);
    }
  };

  drawStatus("Press START", TFT_WHITE);
  drawButtons();

  bool wasPressed = false;
  while (true) {
    TouchPoint tp = readTouch();
    if (!tp.pressed) { wasPressed = false; delay(15); continue; }
    if (wasPressed) { delay(15); continue; }
    wasPressed = true;

    if (inRect(tp.x, tp.y, 190, 190, 90, 40)) {
      sndBeep(600, 40);
      return;
    }

    if (inRect(tp.x, tp.y, 40, 190, 120, 40)) {
      // wait for finger release after pressing START
      while (readTouch().pressed) delay(10);
      delay(100);

      // wait random time
      drawStatus("Wait...", TFT_RED);
      tft.fillRect(40, 190, 120, 40, C_BG); // hide start during test
      uint32_t waitMs = random(1200, 3500);
      uint32_t startWait = millis();
      while (millis() - startWait < waitMs) {
        TouchPoint t2 = readTouch();
        if (t2.pressed) {
          drawStatus("Too soon!", TFT_ORANGE);
          sndBeep(150, 250);
          drawButtons();
          // wait for release before continuing
          while (readTouch().pressed) delay(10);
          delay(200);
          goto next_loop;
        }
        delay(10);
      }

      // GO
      tft.fillRect(0, 70, 320, 110, TFT_GREEN);
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(TFT_BLACK, TFT_GREEN);
      tft.drawString("TAP NOW!", SCREEN_W / 2, 120, 4);
      sndBeep(1000, 30);
      uint32_t goTime = millis();
      while (true) {
        TouchPoint t3 = readTouch();
        if (t3.pressed) {
          int ms = (int)(millis() - goTime);
          if (bestMs < 0 || ms < bestMs) bestMs = ms;
          drawStatus(String(ms) + " ms", TFT_GREEN);
          sndBeep(1200, 60);
          // wait for release before showing buttons
          while (readTouch().pressed) delay(10);
          drawButtons();
          delay(200);
          break;
        }
        delay(5);
      }
    }
    next_loop:
    delay(20);
  }
}

// ---------------------------------------------------------------------------
// Game: Pong (single player)
// ---------------------------------------------------------------------------
static void runPong() {
  const int16_t paddleW = 60, paddleH = 8;
  int16_t paddleX = SCREEN_W / 2 - paddleW / 2;
  const int16_t paddleY = 220;
  float ballX = SCREEN_W / 2, ballY = 120;
  float ballVX = 2.2f, ballVY = 2.0f;
  int score = 0;
  int best = 0;

  tft.fillScreen(C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(0x8410, C_BG);
  tft.drawString("Touch/drag anywhere to move paddle", 4, 2, 1);

  // menu button
  tft.fillRoundRect(260, 2, 56, 20, 4, 0x2104);
  tft.drawRoundRect(260, 2, 56, 20, 4, 0x8410);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, 0x2104);
  tft.drawString("MENU", 288, 12, 1);

  bool touchActive = false;
  int16_t touchStartX = 0;
  int16_t paddleStartX = paddleX;
  while (true) {
    // erase old
    tft.fillRect((int)ballX - 4, (int)ballY - 4, 9, 9, C_BG);
    tft.fillRect(paddleX, paddleY, paddleW, paddleH, C_BG);

    // input (relative: drag anywhere to move paddle)
    TouchPoint tp = readTouch();
    if (tp.pressed) {
      if (inRect(tp.x, tp.y, 260, 2, 56, 20)) {
        sndBeep(600, 40);
        return;
      }
      if (!touchActive) {
        touchActive = true;
        touchStartX = tp.x;
        paddleStartX = paddleX;
      } else {
        int16_t deltaX = tp.x - touchStartX;
        paddleX = constrain(paddleStartX + deltaX, 0, SCREEN_W - paddleW);
      }
    } else {
      touchActive = false;
    }

    // update ball
    ballX += ballVX;
    ballY += ballVY;

    if (ballX <= 4) { ballX = 4; ballVX = -ballVX; sndBeep(600, 10); }
    if (ballX >= SCREEN_W - 5) { ballX = SCREEN_W - 5; ballVX = -ballVX; sndBeep(600, 10); }
    if (ballY <= 24) { ballY = 24; ballVY = -ballVY; sndBeep(700, 10); }

    // paddle hit
    if (ballVY > 0 && ballY >= paddleY - 4 && ballY <= paddleY + paddleH && ballX >= paddleX - 2 && ballX <= paddleX + paddleW + 2) {
      ballY = paddleY - 4;
      ballVY = -ballVY;
      float hit = (ballX - (paddleX + paddleW / 2.0f)) / (paddleW / 2.0f);
      ballVX = constrain(ballVX + hit * 1.2f, -4.5f, 4.5f);
      score++;
      if (score > best) best = score;
      sndBeep(900, 15);
    }

    // miss
    if (ballY > SCREEN_H + 10) {
      sndBeep(150, 200);
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(TFT_RED, C_BG);
      tft.fillRect(60, 90, 200, 60, C_BG);
      tft.drawString("MISS! Score: " + String(score), SCREEN_W / 2, 110, 2);
      tft.setTextColor(TFT_WHITE, C_BG);
      tft.drawString("Tap to continue", SCREEN_W / 2, 135, 2);
      delay(300);
      // wait for tap
      while (true) {
        TouchPoint t2 = readTouch();
        if (t2.pressed) {
          if (inRect(t2.x, t2.y, 260, 2, 56, 20)) return;
          break;
        }
        delay(20);
      }
      // reset
      ballX = SCREEN_W / 2; ballY = 120;
      ballVX = 2.2f; ballVY = 2.0f;
      score = 0;
      touchActive = false;
      tft.fillScreen(C_BG);
      tft.setTextDatum(TL_DATUM);
      tft.setTextColor(0x8410, C_BG);
      tft.drawString("Touch/drag anywhere to move paddle", 4, 2, 1);
      tft.fillRoundRect(260, 2, 56, 20, 4, 0x2104);
      tft.drawRoundRect(260, 2, 56, 20, 4, 0x8410);
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(TFT_WHITE, 0x2104);
      tft.drawString("MENU", 288, 12, 1);
    }

    // draw
    tft.fillCircle((int)ballX, (int)ballY, 3, TFT_WHITE);
    tft.fillRoundRect(paddleX, paddleY, paddleW, paddleH, 3, C_GOLD);

    // score
    tft.fillRect(4, 14, 120, 10, C_BG);
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_CYAN, C_BG);
    tft.drawString("Score:" + String(score) + " Best:" + String(best), 4, 14, 1);

    delay(16);
  }
}

// ---------------------------------------------------------------------------
// Game: Breakout
// ---------------------------------------------------------------------------
static void runBreakout() {
  const int cols = 8, rows = 4;
  const int bw = 36, bh = 14;
  const int ox = 8, oy = 30;
  bool bricks[rows * cols];
  for (int i = 0; i < rows * cols; i++) bricks[i] = true;

  int16_t paddleW = 56, paddleH = 8;
  int16_t paddleX = SCREEN_W / 2 - paddleW / 2;
  const int16_t paddleY = 224;
  float ballX = SCREEN_W / 2, ballY = 160;
  float ballVX = 2.0f, ballVY = -2.4f;
  int score = 0;
  int lives = 3;

  auto drawBricks = [&]() {
    for (int r = 0; r < rows; r++) {
      for (int c = 0; c < cols; c++) {
        int idx = r * cols + c;
        int16_t x = ox + c * (bw + 2);
        int16_t y = oy + r * (bh + 2);
        if (bricks[idx]) {
          uint16_t colors[] = {TFT_RED, 0xFD20, TFT_YELLOW, TFT_GREEN};
          tft.fillRoundRect(x, y, bw, bh, 2, colors[r % 4]);
        } else {
          tft.fillRect(x, y, bw, bh, C_BG);
        }
      }
    }
  };

  auto drawHUD = [&]() {
    tft.fillRect(0, 0, 260, 18, C_BG);
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_WHITE, C_BG);
    tft.drawString("Score:" + String(score) + "  Lives:" + String(lives), 4, 2, 2);
    tft.fillRoundRect(260, 2, 56, 20, 4, 0x2104);
    tft.drawRoundRect(260, 2, 56, 20, 4, 0x8410);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, 0x2104);
    tft.drawString("MENU", 288, 12, 1);
  };

  tft.fillScreen(C_BG);
  drawHUD();
  drawBricks();
  // Draw hint
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(0x8410, C_BG);
  tft.drawString("Touch/drag anywhere to move paddle", 4, 18, 1);

  bool touchActive = false;
  int16_t touchStartX = 0;
  int16_t paddleStartX = paddleX;

  while (true) {
    // erase
    tft.fillCircle((int)ballX, (int)ballY, 3, C_BG);
    tft.fillRect(paddleX, paddleY, paddleW, paddleH, C_BG);

    TouchPoint tp = readTouch();
    if (tp.pressed) {
      if (inRect(tp.x, tp.y, 260, 2, 56, 20)) { sndBeep(600, 40); return; }
      if (!touchActive) {
        touchActive = true;
        touchStartX = tp.x;
        paddleStartX = paddleX;
      } else {
        int16_t deltaX = tp.x - touchStartX;
        paddleX = constrain(paddleStartX + deltaX, 0, SCREEN_W - paddleW);
      }
    } else {
      touchActive = false;
    }

    ballX += ballVX;
    ballY += ballVY;

    if (ballX <= 3) { ballX = 3; ballVX = -ballVX; sndBeep(500, 8); }
    if (ballX >= SCREEN_W - 4) { ballX = SCREEN_W - 4; ballVX = -ballVX; sndBeep(500, 8); }
    if (ballY <= 20) { ballY = 20; ballVY = -ballVY; sndBeep(500, 8); }

    // paddle
    if (ballVY > 0 && ballY >= paddleY - 4 && ballY <= paddleY + paddleH && ballX >= paddleX - 2 && ballX <= paddleX + paddleW + 2) {
      ballY = paddleY - 4;
      ballVY = -fabsf(ballVY);
      float hit = (ballX - (paddleX + paddleW / 2.0f)) / (paddleW / 2.0f);
      ballVX = constrain(ballVX + hit * 1.0f, -4.0f, 4.0f);
      sndBeep(800, 10);
    }

    // bricks
    for (int r = 0; r < rows; r++) {
      for (int c = 0; c < cols; c++) {
        int idx = r * cols + c;
        if (!bricks[idx]) continue;
        int16_t bx = ox + c * (bw + 2);
        int16_t by = oy + r * (bh + 2);
        if (ballX >= bx - 2 && ballX <= bx + bw + 2 && ballY >= by - 2 && ballY <= by + bh + 2) {
          bricks[idx] = false;
          ballVY = -ballVY;
          score += 10;
          sndBeep(1000, 15);
          tft.fillRect(bx, by, bw, bh, C_BG);
          drawHUD();
          goto after_bricks;
        }
      }
    }
    after_bricks:

    // miss
    if (ballY > SCREEN_H + 8) {
      lives--;
      sndBeep(150, 200);
      if (lives <= 0) {
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(TFT_RED, C_BG);
        tft.drawString("GAME OVER", SCREEN_W / 2, 140, 4);
        tft.setTextColor(TFT_WHITE, C_BG);
        tft.drawString("Tap to restart, MENU to exit", SCREEN_W / 2, 170, 2);
        delay(400);
        while (true) {
          TouchPoint t2 = readTouch();
          if (t2.pressed) {
            if (inRect(t2.x, t2.y, 260, 2, 56, 20)) return;
            // restart
            for (int i = 0; i < rows * cols; i++) bricks[i] = true;
            score = 0; lives = 3;
            ballX = SCREEN_W / 2; ballY = 160; ballVX = 2.0f; ballVY = -2.4f;
            touchActive = false;
            tft.fillScreen(C_BG);
            drawHUD(); drawBricks();
            tft.setTextDatum(TL_DATUM);
            tft.setTextColor(0x8410, C_BG);
            tft.drawString("Touch/drag anywhere to move paddle", 4, 18, 1);
            while (readTouch().pressed) delay(10);
            break;
          }
          delay(20);
        }
      } else {
        ballX = SCREEN_W / 2; ballY = 160; ballVX = 2.0f; ballVY = -2.4f;
        touchActive = false;
        drawHUD();
        delay(400);
      }
    }

    // win
    bool any = false;
    for (int i = 0; i < rows * cols; i++) if (bricks[i]) { any = true; break; }
    if (!any) {
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(TFT_GREEN, C_BG);
      tft.drawString("YOU WIN!", SCREEN_W / 2, 140, 4);
      sndBeep(800, 100); sndBeep(1000, 100); sndBeep(1200, 200);
      delay(1000);
      for (int i = 0; i < rows * cols; i++) bricks[i] = true;
      score += 100;
      ballX = SCREEN_W / 2; ballY = 160; ballVX = 2.2f; ballVY = -2.6f;
      tft.fillScreen(C_BG); drawHUD(); drawBricks();
    }

    // draw
    tft.fillCircle((int)ballX, (int)ballY, 3, TFT_WHITE);
    tft.fillRoundRect(paddleX, paddleY, paddleW, paddleH, 3, C_GOLD);
    delay(16);
  }
}

// ---------------------------------------------------------------------------
// Launcher menu
// ---------------------------------------------------------------------------
struct GameEntry {
  const char *name;
  const char *desc;
  void (*run)();
};

static const GameEntry GAMES[] = {
  {"Slot Machine",  "Spin reels, win coins, hit the jackpot!", runSlotMachine},
  {"Lucky Dice",    "Tap to roll a dice (starter example).",   runLuckyDice},
  {"Reaction Test", "Wait for green, then tap fast!",          runReaction},
  {"Pong",          "Touch to move paddle, bounce the ball.",  runPong},
  {"Breakout",      "Break bricks with paddle and ball.",      runBreakout},
};
static const int GAME_COUNT = sizeof(GAMES) / sizeof(GAMES[0]);

static const int16_t MENU_ITEM_Y = 58;
static const int16_t MENU_ITEM_H = 32;
static const int16_t MENU_ITEM_GAP = 4;

static void drawMenu() {
  tft.fillScreen(C_BG);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(C_GOLD, C_BG);
  tft.drawString("CYD ARCADE", SCREEN_W / 2, 6, 4);
  tft.setTextColor(0xAD55, C_BG);
  tft.drawString("Touch a game to play", SCREEN_W / 2, 36, 2);

  for (int i = 0; i < GAME_COUNT; i++) {
    int16_t y = MENU_ITEM_Y + i * (MENU_ITEM_H + MENU_ITEM_GAP);
    tft.fillRoundRect(14, y, 292, MENU_ITEM_H, 6, 0x1082);
    tft.drawRoundRect(14, y, 292, MENU_ITEM_H, 6, C_GOLD);
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_WHITE, 0x1082);
    tft.drawString(GAMES[i].name, 24, y + 2, 2);
    tft.setTextColor(0xAD55, 0x1082);
    tft.drawString(GAMES[i].desc, 24, y + 18, 1);
  }

  tft.setTextDatum(BC_DATUM);
  tft.setTextColor(0x8410, C_BG);
  tft.drawString("Add more games in src/main.cpp (see README)", SCREEN_W / 2, 238, 1);
}

static int menuHit(int16_t x, int16_t y) {
  for (int i = 0; i < GAME_COUNT; i++) {
    int16_t gy = MENU_ITEM_Y + i * (MENU_ITEM_H + MENU_ITEM_GAP);
    if (inRect(x, y, 14, gy, 292, MENU_ITEM_H)) return i;
  }
  return -1;
}

static void runMenu() {
  drawMenu();
  bool wasPressed = false;
  while (true) {
    TouchPoint tp = readTouch();
    if (!tp.pressed) { wasPressed = false; delay(20); continue; }
    if (wasPressed) { delay(20); continue; }
    wasPressed = true;
    int hit = menuHit(tp.x, tp.y);
    if (hit >= 0) {
      sndBeep(700, 50);
      sndBeep(1000, 50);
      GAMES[hit].run();
      drawMenu();
      delay(200);
    }
    delay(20);
  }
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println();
  Serial.println("CYD Arcade starting...");

  // Backlight
  pinMode(TFT_BL_PIN, OUTPUT);
  digitalWrite(TFT_BL_PIN, HIGH);

  // Speaker
  sndInit();
  sndTone(0);

  // Display
  tft.init();
  tft.setRotation(1); // landscape
  tft.fillScreen(C_BG);

  // Touch (separate SPI bus)
  touchSPI.begin(TOUCH_CLK, TOUCH_MISO, TOUCH_MOSI, TOUCH_CS);
  ts.begin(touchSPI);
  // NOTE: We do manual coordinate mapping in readTouch() for rotation 1.
  // If touch alignment is off, adjust TOUCH_* calibration constants at top.

  // Random seed
  randomSeed((uint32_t)esp_random() ^ (uint32_t)micros());

  // Load saved totals
  prefs.begin("slotmachine", false);
  game.credits = prefs.getInt("credits", START_CREDITS);
  game.totalWinnings = prefs.getInt("totalWin", 0);
  game.lastWin = prefs.getInt("lastWin", 0);
  game.spinning = false;

  // Auto-refill if broke (so player never gets stuck).
  if (game.credits < BET_AMOUNT) {
    game.credits = START_CREDITS;
  }

  // Optional daily refill when real time is available (NTP via secrets.h).
  trySyncTime();
  maybeDailyRefill();

  // Initial reels
  game.reels[0] = CHERRY;
  game.reels[1] = BELL;
  game.reels[2] = SEVEN;

  // Splash / boot sound
  sndBeep(440, 60);
  sndBeep(660, 60);
  sndBeep(880, 100);

  Serial.println("Ready.");
}

void loop() {
  runMenu();
}
