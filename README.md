# MurderNet

<p align="center"><img src="docs/img/crow-skull.png" alt="MurderNet crow skull" width="260"></p>

## What it does
MurderNet is a dashboard and courier for your wardriving rig.

Your nodes do the scanning. Each one sits in the car noting every Wi-Fi network it passes. On its own, a node is a small box you can't see into, so you never know whether it's alive or whether it's finding anything. MurderNet fixes that. It's one screen that watches all the nodes at once and shows you which are working, how hot they are and what they're picking up. It also adds a GPS position to every network they report and keeps a copy on its SD card, with the padlock counting what's been saved.

The courier part comes at the end. Your phone talks to the hub over Bluetooth, pulls the saved logs off the card, and sends them to WDG Wars over mobile data. Your finds reach the map without you pulling cards out or waiting until you get home to Wi-Fi.

It's a passive system. It only writes down what Wi-Fi networks already announce to anyone nearby, and it never touches the networks themselves.

Flash it from your browser: **https://castdragon-hub.github.io/the-murder/**

## About
MurderNet is by [castdragon-hub](https://github.com/castdragon-hub), a fork of [WardriveESP](https://github.com/RocketGod-git/WardriveESP) by RocketGod.
It is a **monitor for a WDG Wars fleet** ([wdgwars.pl](https://wdgwars.pl), LOCOSP's WDGWMarauderV8 core and ESP32-C5
nodes). Flash it on a screen board and it finds the fleet on its own: it listens to the nodes' ESP-NOW traffic on the
fleet's channel and shows every node at once. It never transmits to the fleet, needs no fleet key and doesn't join;
adopting, configuring and flashing nodes stays with the WDG core.

The monitor boards, each with its own build:

> **Known issue in 1.4.0:** the Marauder 4-in-1 and AWOK Dual ESP32 builds run out of memory (these boards have no
> PSRAM). They're off the web flasher until fixed. The ThingPulse Grande, Freenove 4.0", CYD 2.8" and CYD 3.5" builds
> are fine (both CYD builds were updated: they fit in memory without the Wi-Fi dashboard; the 2.8" runs the USB-C
> model's ST7789 panel too, and the 3.5"'s touch was fixed).

- **ThingPulse Color Kit Grande** (ESP32-WROVER, 3.5" 320x480 ILI9488, FT6236 touch). It finds itself at boot (or send
  `board thingpulse_grande`). Its background is a pencil crow skull over the radar.
- **Freenove ESP32-S3 Display 4.0"** (320x480).
- **CYD 2.8"** (ESP32-2432S028, 240x320 ILI9341, XPT2046 touch): the pages laid out for the smaller screen, six tiles
  to a page (2 across, 3 down), and the radar without the crow art.
- **CYD 3.5"** (ESP32-3248S035, 320x480 ST7796): the same screens as the Grande. Works with the resistive (R, XPT2046)
  and capacitive (C, GT911) models.
- **Marauder 4-in-1 v2's screen ESP32** (240x320 ILI9341, XPT2046), build `marauder-v6`.
- **AWOK Dual ESP32 Touch** (classic ESP32, Marauder v6.1 pins: the same panel, touch and SD pins as the 4-in-1),
  build `marauder-v6`. Not yet tested on this board.

CYD batches differ: if the colors look inverted, tap **COLORS** on the Board page (the last page) or send
`lcd invert on` over USB; if taps land in the wrong place, use
`lcd flip x|y|xy` and add `swap` if the axes are crossed. Both settings are saved.

What the monitor shows:
- **Fleet grid:** a 3x3 grid of node tiles per page (swipe for more), over a dark radar sweep; the core first, then its
  nodes. Each tile shows the node's nickname, the frames heard from it, its role (CORE, FLEET or JOINING), the chip
  temperature from its status beacon, and signal. Dropped nodes stay on screen, dimmed.
- **Node details and renaming:** tap a node for its details; RENAME gives it a nickname of up to 6 characters, kept on
  the monitor by the node's MAC address (the node itself is not changed).
- **Coverage page:** every 2.4 and 5 GHz channel, lit when a node's wardrive records came from it in the last minute or
  two (read from the records the nodes send their core).
- **Fleet alarm:** a node lost or running hot.
- **Fleet channel:** the monitor listens on channel 1 by default; `wdg ch <n>` sets the fleet's control channel (saved),
  `wdg` lists what it hears.
- **ISS overhead:** when the ISS tracker (a Raspberry Pi sending the `WD-ISS` Bluetooth beacon) says the station is
  passing, the grid shows the ISS over a green radar with the downlink, the pass's max elevation and the packets heard.
  A tap puts it away for that pass.
- **Event log on microSD:** with a card in (FAT32), the monitor writes `murder/log_<n>.txt`, one CSV line per event:
  a node joining, dropping or coming back, a snapshot of every live node each 30 s, renames and ISS pass states.
  Freenove 4.0 (SDMMC slot) and both CYDs (SPI slot); the Grande has no slot. A card put in later is found within a
  minute; `hublog` over USB shows the file. This is an event log, not a wardrive file.
- **Wi-Fi dashboard:** network `TheMurder`, `http://192.168.4.1`. Each monitor makes its own random password on first
  boot; it's on the board page (or `dash` in the console). Change it with `dash pass <new>`.
- **Screensaver:** after a minute untouched, the crow over the radar with a pulsing red eye; a tap wakes it, alerts
  break through.
- **Roost:** tap the title five times to show the nest and battery screen, then sleep; BOOT wakes it. Hold the screen
  5 s to go dark.

| Folder | What's in it |
|---|---|
| `source/` | ESP-IDF firmware (all boards, the hub included); builds with idf.py or PlatformIO |
| `crow/` | Crow art pipeline: `crow/tools/crow_export.py` writes `source/main/crow_art.h` from the crow skull in `crow/reference/mascot/` (the project's own art, see NOTICE.md). Without `crow_art.h` the hub draws the radar alone. |
| `firmware-bins/` | Upstream-style node builds per chip |
| `tools/` | `runner.py`: idf.py with MSYS scrubbed, for Git Bash on Windows (set `IDF_PATH`, `IDF_PYTHON_ENV_PATH`) |

**Flashing the hub:** for updates, write only the app (`wardrive_bridge.bin` at `0x20000`). A full image at `0x0`
erases the saved settings, and the board forgets it's a Freenove 4.0. To fix that, send `wdusb hello`,
`board freenove_s3_disp40` and `reboot` over USB.

**Building with PlatformIO:** `source/` is also a PlatformIO project (ESP-IDF framework, via the
[pioarduino](https://github.com/pioarduino/platform-espressif32) platform, which ships ESP-IDF 6.1). Open `source/`
in VS Code with the PlatformIO extension, or from a terminal:

```sh
cd source
pio run -e esp32s3                     # Freenove S3 4.0 hub (and every S3 node)
pio run -e esp32-grande                # ThingPulse Color Kit Grande hub
pio run -e cyd28 -e cyd35              # CYD 2.8" and 3.5" hubs
pio run -e esp32c3 -e esp32c5 -e esp32c6   # nodes
pio run -e esp32s3 -t upload           # full image at 0x0: erases saved settings (see above)
pio device monitor -e esp32s3
```

The app alone is `.pio/build/<env>/firmware.bin` (write it at `0x20000` to keep settings); `firmware.factory.bin` is
the full image. On Windows, run `pio` from PowerShell or cmd, not Git Bash: ESP-IDF's tool installer refuses to run
under MSYS. The idf.py build above still works unchanged.

**Web flasher:** https://castdragon-hub.github.io/the-murder/ flashes any hub from Chrome or Edge: pick the board, then
a full install or an update that keeps the settings.

The original WardriveESP README follows.

---

# WardriveESP

ESP32 firmware that turns a small board into a Wi-Fi and Bluetooth scanner for the Wardrive Go app on iOS and
Android. The board links to the app over Bluetooth and streams everything it hears. No pairing, no setup.
Several boards can link at once and split the channels between them.

## Supported chips

- ESP32-C3
- ESP32-C5 (dual-band, 2.4 + 5 GHz)
- ESP32-C6
- ESP32-S3

## Flash

- Web flasher: https://rocketgod.dev/WardriveESP/
- Android: plug the board into your phone and use the USB flasher in Wardrive Go.
- esptool: grab `WardriveESP-<chip>-merged.bin` from
  [Releases](https://github.com/RocketGod-git/WardriveESP/releases) and write it at `0x0`.

```sh
esptool --chip esp32c6 -p <PORT> erase_flash
esptool --chip esp32c6 -p <PORT> -b 460800 write_flash 0x0 WardriveESP-esp32c6-merged.bin
```

## Updates

After the first flash, updates install over Bluetooth from the app.

## Build

ESP-IDF 5.5.

```sh
idf.py set-target esp32c6
idf.py build flash
```

## Protocol

BLE and USB protocol: [PROTOCOL.md](PROTOCOL.md)

## For flasher tools

- Release assets, per chip (`esp32c3`, `esp32c5`, `esp32c6`, `esp32s3`):
  - `WardriveESP-<chip>-merged.bin`: full image, flash at `0x0`
  - `WardriveESP-<chip>-app.bin`: app image only, for OTA
- Flash size: 4 MB.
- Latest build: `https://github.com/RocketGod-git/WardriveESP/releases/latest/download/WardriveESP-<chip>-merged.bin`
- Latest version: https://rocketgod.dev/WardriveESP/version.json (`latest`)

## License

MIT. See [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md).
