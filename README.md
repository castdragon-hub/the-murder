# The Murder

The Murder is by [castdragon-hub](https://github.com/castdragon-hub), a fork of [WardriveESP](https://github.com/RocketGod-git/WardriveESP) by RocketGod. It adds a **hub**:
a Freenove ESP32-S3 Display 4.0" that doesn't scan itself. It listens to the scanning nodes over Bluetooth and shows
them all at once. Every node is a **crow**; together they're the murder.

A second hub board works too: the **ThingPulse Color Kit Grande** (ESP32-WROVER, 3.5" 320x480 ILI9488, FT6236 touch).
Build it with `idf.py -B build-esp32 -DIDF_TARGET=esp32 -DSDKCONFIG=sdkconfig.esp32 build`; it finds itself at boot
(or send `board thingpulse_grande`). The hub's background is a pencil crow skull over the radar.

Two "Cheap Yellow Display" boards are hubs too, each with its own build (a CYD has no chip that identifies it):
- **CYD 2.8"** (ESP32-2432S028, 240x320 ILI9341, XPT2046 touch): the hub's pages laid out for the smaller screen, six
  crows to a page (2 across, 3 down), and the radar without the crow art.
- **CYD 3.5"** (ESP32-3248S035, 320x480 ST7796): the same screens as the other hubs. Works with the resistive (R,
  XPT2046) and capacitive (C, GT911) models.

CYD batches differ: if the colors look inverted, send `lcd invert on` over USB; if taps land in the wrong place, use
`lcd flip x|y|xy` and add `swap` if the axes are crossed. Both settings are saved.

What the hub adds:
- **Murder Status:** a 3x3 grid of crow tiles per page (swipe for more), over a dark radar sweep. Each tile shows the
  crow's nickname, its count, the band it's searching, temperature and signal. Dropped crows stay on screen, dimmed.
- **Crow colors by type:** 2.4 GHz yellow, 5 GHz blue, dual-band green, mesh (Wi-Fi radar) orange, Bluetooth purple,
  ISS tracker gold (reserved), unknown gray.
- **Crow details and renaming:** tap a crow for its details; RENAME gives it a nickname of up to 6 characters, kept on
  the hub by the crow's MAC address (also `nodename <id> <name>` from the console).
- **ISS overhead:** when the ISS tracker crow (a Raspberry Pi sending the `WD-ISS` beacon) says the station is passing,
  the grid shows the ISS over a green radar with the downlink, the pass's max elevation and the packets heard. A tap
  puts it away for that pass.
- **Master log on microSD:** with a card in (FAT32; 512 MB is plenty), the hub writes `murder/log_<n>.txt`, one CSV
  line per event: a crow joining, dropping or coming back, a snapshot of every live crow each 30 s (count, band,
  signal, temperature, battery), renames and ISS pass states. Freenove 4.0 (SDMMC slot) and both CYDs (SPI slot); the
  Grande has no slot. A card put in later is found within a minute; `hublog` over USB shows the file.
- **Coverage page:** every 2.4 and 5 GHz channel, lit when some crow sweeps it.
- **Fleet alarm:** a crow lost, stopped, low on battery or hot.
- **Wi-Fi dashboard:** network `TheMurder`, `http://192.168.4.1`. Each hub makes its own random password on first boot;
  it's on the board page (or `dash` in the console). Change it with `dash pass <new>`.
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
