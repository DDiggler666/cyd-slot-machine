# CYD Slot Machine (ESP32-2432S028R)

A touchscreen slot machine app for the **ESP32-2432S028R "Cheap Yellow Display" (CYD)**.

## Features

- **Landscape orientation** (320x240, rotation 1)
- **Touchscreen handle pull** — touch and drag the red knob down to spin
- **3 animated reels** with staggered stops
- **Sound effects** via the onboard/speaker DAC pin (GPIO 26)
- **Win celebration** — fireworks burst + gold coin rain animation
- **Running totals** — credits, last win, and cumulative winnings (saved to NVS)

## Hardware

- Board: ESP32-2432S028R (CYD), 2.8" ILI9341 TFT + XPT2046 resistive touch
- Display SPI (HSPI): SCK=14, MISO=12, MOSI=13, CS=15, DC=2, BL=21
- Touch SPI (separate): SCK=25, MISO=39, MOSI=32, CS=33, IRQ=36
- Speaker/buzzer: connect a small piezo speaker or amplified speaker to **GPIO 26** and GND
  - Many CYD setups use GPIO 26 as the audio/DAC output. If your board has an onboard speaker, confirm its pin.
  - If you have no speaker attached, the app still works (silent).

## Build (PlatformIO)

This project is set up for PlatformIO and includes TFT_eSPI build flags for the CYD, so no manual `User_Setup.h` editing is required.

```bash
# from this folder
pio run -t upload
pio device monitor
```

## Build (Arduino IDE)

1. Install libraries:
   - **TFT_eSPI** by Bodmer
   - **XPT2046_Touchscreen** by Paul Stoffregen
2. Configure TFT_eSPI for the CYD (edit `User_Setup.h` or use a CYD setup). The key pins are:
   - TFT: MISO=12, MOSI=13, SCLK=14, CS=15, DC=2, RST=-1, BL=21
   - Driver: ILI9341, 240x320
3. Open `cyd_slot_machine/cyd_slot_machine.ino` in Arduino IDE.
4. (Optional, for NTP daily refill) copy `cyd_slot_machine/secrets.example.h` to `cyd_slot_machine/secrets.h` and set your Wi-Fi credentials. `secrets.h` is gitignored.
5. Select board **ESP32 Dev Module** and upload.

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

- **Pull the handle:** touch the red knob/handle area on the right and drag down, then release.
- **Quick spin:** a quick tap on the handle also triggers a spin.
- The handle springs back automatically after a pull.

## Files

- `platformio.ini` — PlatformIO config (ESP32 + TFT_eSPI flags for CYD)
- `src/main.cpp` — main application
