# CYD Arcade (ESP32-2432S028R)

A beginner-friendly touchscreen game launcher for the **ESP32-2432S028R "Cheap Yellow Display" (CYD)**.

It starts with a simple **game menu** and includes:
- **Slot Machine** (3 reels, jackpot, sounds, fireworks/coin celebration)
- **Lucky Dice** (pick from common/unusual dice types including d4-d100 and 1-6 dice; starter example game)
- **Reaction Test** (tap when the screen turns green)
- **Pong** (single-player paddle game)
- **Breakout** (brick-breaking game)

The goal of this repo is to give beginners a working CYD project they can learn from and extend by adding their own games.

## Installation (Flashing)

This is firmware for the ESP32 board — you **flash** it to the CYD (you can’t install it by copying files to the SD card).

### Option A: Arduino IDE (beginner-friendly)

1. Install the **Arduino IDE**.
2. Add ESP32 board support in Arduino IDE (Espressif ESP32 boards).
3. Install these libraries (Library Manager):
   - **TFT_eSPI** by Bodmer
   - **XPT2046_Touchscreen** by Paul Stoffregen
4. Configure TFT_eSPI for the CYD:
   - Copy this repo’s `User_Setup_CYD.h` over your TFT_eSPI `User_Setup.h` (in your Arduino libraries folder), **or** apply the same settings manually.
5. Open `cyd_slot_machine/cyd_slot_machine.ino` in Arduino IDE.
6. Plug in the CYD via USB.
7. In Arduino IDE, select board **ESP32 Dev Module** and the correct COM/serial port.
8. Click **Upload**.

If upload fails, try a different USB cable/port (data-capable cable) or lower upload speed.

### Option B: PlatformIO

1. Install VS Code + PlatformIO (or PlatformIO CLI).
2. Open this project folder.
3. Run:

```bash
pio run -t upload
pio device monitor
```

PlatformIO will download the ESP32 toolchain and libraries automatically on first build.

## Features

- **Launcher menu** — tap a game to play, tap **MENU** to return
- **Landscape orientation** (320x240, rotation 1)
- **Touchscreen controls** (drag the slot handle, tap buttons)
- **Sound effects** via speaker/buzzer pin (GPIO 26)
- **Slot Machine** — 3 animated reels, payouts, JACKPOT 777, fireworks + coin rain celebration
- **Persistent totals** — slot credits/winnings saved to NVS (ESP32 flash)
- **Lucky Dice** — small example game to copy when making your own

## Hardware

- Board: ESP32-2432S028R (CYD), 2.8" ILI9341 TFT + XPT2046 resistive touch
- Display SPI (HSPI): SCK=14, MISO=12, MOSI=13, CS=15, DC=2, BL=21
- Touch SPI (separate): SCK=25, MISO=39, MOSI=32, CS=33, IRQ=36
- Speaker/buzzer: connect a small piezo speaker or amplified speaker to **GPIO 26** and GND
  - Many CYD setups use GPIO 26 as the audio/DAC output. If your board has an onboard speaker, confirm its pin.
  - If you have no speaker attached, the app still works (silent).

## Build Notes

- **PlatformIO:** this project includes TFT_eSPI build flags for the CYD in `platformio.ini`, so no manual `User_Setup.h` editing is required.
- **Arduino IDE:** you must configure TFT_eSPI for the CYD (copy `User_Setup_CYD.h` over TFT_eSPI's `User_Setup.h`, or apply the same settings).
- Optional Wi-Fi daily refill: copy `cyd_slot_machine/secrets.example.h` to `cyd_slot_machine/secrets.h` and set your credentials before flashing (`secrets.h` is gitignored).

## Wi-Fi / Daily Refill (optional)

The game works fully offline. Wi-Fi is only used for NTP time sync so the "daily refill" can reset credits on a new day.

1. Copy `cyd_slot_machine/secrets.example.h` to `cyd_slot_machine/secrets.h`.
2. Edit `secrets.h` and set your Wi-Fi credentials:

```cpp
#define WIFI_SSID "YourWifiName"
#define WIFI_PASS "YourWifiPassword"
```

3. Build and flash as normal.

Notes:
- `secrets.h` is **gitignored** (do not commit it).
- If `secrets.h` is not present, the game still compiles and runs; credits auto-refill when you run out.
- Time sync uses `pool.ntp.org` / `time.nist.gov` (UTC). This is only for day-boundary refill.

## How to Add a New Game (beginner guide)

This project uses a simple "Option 1" setup: **one firmware, multiple games**. To add a game, you edit the code and reflash the CYD.

### 1) Open the code

- Arduino IDE: open `cyd_slot_machine/cyd_slot_machine.ino`
- PlatformIO: open `src/main.cpp`

(The `.ino` and `src/main.cpp` are kept in sync.)

### 2) Copy the example game

Find `runLuckyDice()` in the code. It is a small example game. Copy it and rename it, for example:

```cpp
static void runMyGame() {
  tft.fillScreen(C_BG);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, C_BG);
  tft.drawString("MY GAME", SCREEN_W / 2, 40, 4);
  tft.drawString("Touch MENU to go back", SCREEN_W / 2, 80, 2);

  // Draw a MENU button
  tft.fillRoundRect(110, 180, 100, 40, 8, 0x2104);
  tft.drawRoundRect(110, 180, 100, 40, 8, TFT_WHITE);
  tft.setTextColor(TFT_WHITE, 0x2104);
  tft.drawString("MENU", 160, 200, 2);

  bool wasPressed = false;
  while (true) {
    TouchPoint tp = readTouch();
    if (!tp.pressed) { wasPressed = false; delay(20); continue; }
    if (wasPressed) { delay(20); continue; }
    wasPressed = true;

    // If MENU button touched, return to launcher
    if (inRect(tp.x, tp.y, 110, 180, 100, 40)) {
      sndBeep(600, 40);
      return;
    }

    // TODO: add your game logic here
  }
}
```

### 3) Add it to the game list

Find the `GAMES[]` array and add a new entry:

```cpp
static const GameEntry GAMES[] = {
  {"Slot Machine", "Spin reels, win coins, hit the jackpot!", runSlotMachine},
  {"Lucky Dice",   "Tap to roll a dice (starter example).",   runLuckyDice},
  {"My Game",      "My first CYD game!",                      runMyGame}, // <-- new
};
```

That's it — no other menu code changes needed. The menu draws entries from this list.

### 4) Build and flash

Upload again with Arduino IDE or PlatformIO. Your new game will appear on the menu.

### Tips for beginners

- Start small: draw text/buttons first, then add touch, then add game logic.
- Use `readTouch()` to get touch coordinates (`tp.x`, `tp.y`, `tp.pressed`).
- Use `inRect(x, y, rx, ry, rw, rh)` to check button touches.
- Use `sndBeep(freq, ms)` for quick sounds.
- Always give the player a way back to the menu (`return;`).
- If the screen looks wrong, check `tft.setRotation(1)` and touch calibration.

## Touch calibration

Touch calibration varies slightly between CYD boards. If the handle doesn't respond where you tap, adjust these constants near the top of `src/main.cpp`:

```cpp
static constexpr int TOUCH_RAW_X_MIN = 200;
static constexpr int TOUCH_RAW_X_MAX = 3900;
static constexpr int TOUCH_RAW_Y_MIN = 200;
static constexpr int TOUCH_RAW_Y_MAX = 3900;
static constexpr bool TOUCH_SWAP_XY  = true;
static constexpr bool TOUCH_INV_X    = false;
static constexpr bool TOUCH_INV_Y    = true;
```

To calibrate:
1. Set `TOUCH_DEBUG` to `true`.
2. Upload and open Serial Monitor (115200).
3. Tap known corners and note raw/mapped coordinates.
4. Adjust min/max and swap/invert flags until mapped coordinates match the screen.

## Gameplay

- Starting credits: **$100**
- Bet per spin: **$10**
- Payouts (3 of a kind): Cherry x2, Lemon x4, Orange x6, Bell x10, Diamond x20
- **JACKPOT:** 3× 7s = **$1000** + extra fireworks/coin rain celebration
- Payouts (2 of a kind): smaller consolation wins for most symbols
- **Total winnings** is the cumulative amount won (persisted across reboots in NVS).
- If you run out of credits, they **auto-refill to $100** (on next spin/boot) so you never get stuck. Total winnings are kept.

## Controls

- **Launcher:** tap a game card to open it.
- **Slot Machine:** drag/tap the handle to spin. Tap **MENU** to return.
- **Lucky Dice:** choose sides/count with +/- then tap **ROLL**. Tap **MENU** to return.
- **Reaction Test:** tap **START**, wait for green, tap fast.
- **Pong / Breakout:** touch to move the paddle. Tap **MENU** to exit.

## Files

- `platformio.ini` — PlatformIO config (ESP32 + TFT_eSPI flags for CYD)
- `src/main.cpp` — main application
