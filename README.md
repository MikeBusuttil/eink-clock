# eInk Digital Clock

Minimalist, high-contrast digital clock firmware for the **Seeed Studio XIAO 7.5" ePaper Panel** (XIAO ESP32-C3 + 800×480 UC8179 monochrome display).

![eInk Digital Clock](clock_preview.jpg)

## Quick Start

1. **Connect** the Seeed Studio XIAO 7.5" ePaper Panel to your computer via USB-C with the battery switch toggled **ON**.
2. **Flash & configure Wi-Fi NTP** (reads `WIFI_SSID` and `WIFI_PASSWORD` from `~/.config/wifi/credentials.env`):
   ```sh
   ./tools/flash.sh /dev/ttyACM0
   source ~/.config/wifi/credentials.env
   sudo python3 tools/clock_ctl.py wifi "$WIFI_SSID" "$WIFI_PASSWORD"
   ```
3. **Desolder the flickering charge LED** *(optional)*: unplug USB, flip the battery switch **OFF**, and desolder the exposed `CHG0` red LED next to the USB-C port on the top XIAO ESP32-C3 board (leave the pads open — do not bridge them), then switch the battery back **ON**:

   ![Desolder CHG0 LED](charge_led.png)

## Features

- **Oversized white-on-black display**: Crisp custom 1-bit `Noto Sans Display` glyphs (`8:57 pm` 12-hour format) on a solid black background.
- **Fixed layout**: `:`, `m`, and all digit slots stay locked in place so only changing glyphs transition between minutes.
- **Night progress bars (10:00 pm → 8:00 am)**: Linear left-to-right white bars gradually fill the top and bottom margins over 600 minutes, separated from the time by a 28 px black gutter, and clear back to black at 8:00 am.
- **Zero-flash partial refreshes**: Differential updates run every minute on both USB and battery (by reloading the previous frame into UC8179 memory after wake), with a single full clean refresh once per day at 12:00 pm (noon).
- **Smart power management**:
  - **USB connected**: Stays awake on the 40 MHz crystal and keeps `/dev/ttyACM0` live for commands or reflashing.
  - **Battery only**: Hibernates the panel, thermally recalibrates the internal RTC slow clock before sleep, and deep-sleeps between minute boundaries.
- **Automatic NTP sync**: Syncs over Wi-Fi on cold boot and every 6 hours (with 15-minute backoff on failure) using `EST5EDT,M3.2.0,M11.1.0` (automatic DST) by default.

## Hardware Pinout (XIAO ESP32-C3)

| Signal | XIAO Pin | GPIO |
| ------ | -------- | ---- |
| RST    | `D0`     | 2    |
| CS     | `D1`     | 3    |
| BUSY   | `D2`     | 4    |
| DC     | `D3`     | 5    |
| SCK    | `D8`     | 8    |
| MOSI   | `D10`    | 10   |

## Project Layout

- `clock_firmware/clock_firmware.ino` — ESP32-C3 Arduino firmware
- `clock_firmware/clock_font.h` — Generated 1-bit glyph bitmaps and fixed-slot layout constants
- `tools/generate_font.py` — Regenerates `clock_font.h` (requires Python Pillow)
- `tools/flash.sh` — Compiles (`arduino-cli`, `esp32:esp32:XIAO_ESP32C3`), flashes, and syncs time
- `tools/clock_ctl.py` — USB serial utility for time sync, Wi-Fi/NTP, timezone, and diagnostics

## Usage

Build, flash, and sync time:
```bash
./tools/flash.sh /dev/ttyACM0
```

Configure Wi-Fi NTP (saved in NVS flash):
```bash
source ~/.config/wifi/credentials.env && sudo python3 tools/clock_ctl.py wifi "$WIFI_SSID" "$WIFI_PASSWORD"
```

Regenerate font bitmaps (after tweaking typography or gutter size in `tools/generate_font.py`):
```bash
python3 tools/generate_font.py
```

### Serial Commands (while plugged into USB)

Print current clock time, progress bar width, Wi-Fi/NTP state, and USB status:
```bash
sudo python3 tools/clock_ctl.py status
```

Sync the clock to this PC's exact time:
```bash
sudo python3 tools/clock_ctl.py sync
```

Trigger an immediate Wi-Fi NTP sync:
```bash
sudo python3 tools/clock_ctl.py ntp
```

Scan visible 2.4 GHz Wi-Fi networks:
```bash
sudo python3 tools/clock_ctl.py scan
```

Force a full clean e-ink refresh:
```bash
sudo python3 tools/clock_ctl.py refresh
```

Change the POSIX timezone string (saved in NVS):
```bash
sudo python3 tools/clock_ctl.py tz "EST5EDT,M3.2.0,M11.1.0"
```

Remove saved Wi-Fi credentials from NVS:
```bash
sudo python3 tools/clock_ctl.py clearwifi
```

## Q&A

**Should I leave the battery switch ON? What does it do?**
Yes — leave it **ON**.  When off the clock doesn't update. The switch sits inline with the internal 2000 mAh LiPo battery:
- **ON** connects the battery to the charging/power circuitry so it charges when plugged in and seamlessly runs on battery when unplugged
- **OFF** stops the application by physically disconnecting the battery.  Turn off for long-term storage or hardware work.

**How long will it last before a recharge is needed?**
Roughly **6 to 12 weeks** per charge. Each 1-minute wake is short (~0.8 s active for SPI + 0.45 s partial refresh with Wi-Fi off) and the 6-hour NTP sync adds negligible draw (~0.4 mAh/day), working out to roughly 15–30 mAh/day from the 2000 mAh battery.

**Is there currently any way to know when a recharge is needed?**
Not in software on stock hardware — `VBAT` is not wired to any ESP32-C3 ADC pin on the XIAO 7.5" ePaper Panel (measuring battery level requires a hardware mod such as soldering a voltage divider to an unused ADC pin or attaching an I²C fuel gauge). When the battery runs low, the ESP32-C3 stops waking and the display freezes on the last time shown; plugging in USB-C recharges it and automatically re-syncs time over NTP.

**Is it possible to do OTA updates, or is that not recommended?**
Push OTA (keeping Wi-Fi listening for uploads) is not recommended because it would drain the battery in ~1–2 days. **Pull OTA** is feasible — the 4 MB flash already uses dual 1.2 MB OTA partitions, so the clock could check a URL during its scheduled Wi-Fi wake and update itself with almost no extra battery draw. For an infrequently changed clock, USB flashing via `./tools/flash.sh` is simpler and lower-risk.

**Is the darker shadow behind changing digits permanent burn-in?**
No — it is temporary partial-refresh ghosting, which is normal on white-on-black e-ink displays. During a fast partial update, newly erased `White → Black` pixels are driven deeply jet-black while untouched `Black → Black` background pixels gradually relax slightly lighter, leaving darker outlines of previous digits. Eliminating it completely requires frequent full-screen black/white flashes (which are distracting and use more battery). As a balance, this firmware uses silent partial refreshes all day and night and performs one full clean refresh per day at **12:00 pm (noon)** to clear ghosting and keep the panel electrically DC-balanced.

![Temporary partial-refresh ghosting example](burn-in.png)
