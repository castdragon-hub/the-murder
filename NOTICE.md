# Notice

WardriveESP is original software under the MIT license. It contains no GhostESP source code; its BLE UUIDs, frame
layout and `WD:AP` line format match GhostESP's GhostLink bridge for interoperability only.

Third-party: ESP-IDF (NimBLE, esp_wifi), Apache-2.0, © Espressif Systems.

Fonts on the color screen (`main/lcd_fonts.h`, glyph bitmaps rasterized by `tools/fonts/gen.py`), each under the SIL
Open Font License 1.1 (full texts in `tools/fonts/`): Orbitron © 2018 The Orbitron Project Authors; Rajdhani © 2014
Indian Type Foundry; Share Tech Mono © 2012 Carrois Type Design, Ralph du Carrois.

Crow art: none is distributed. `crow/tools/crow_export.py` generates `source/main/crow_art.h` locally from art you supply (git-ignored); check that art's license before shipping a build with it. Reference images are not redistributed; see `crow/reference/SOURCES.txt` for where candidates came from.

The Murder (hub) changes are released under the same MIT license as WardriveESP.
