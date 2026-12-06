# CYD Slot Machine (ESP32-2432S028R)

A touchscreen slot machine app for the **ESP32-2432S028R "Cheap Yellow Display" (CYD)**.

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
