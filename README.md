# AI Mobile E-Ink Reader

ESP32-S3 reader firmware and desktop simulators for selectable black/white E-Ink panels.

Current hardware target:

- MCU: ESP32-S3 N16R8.
- Panels: OSPTEK 4.26 inch 480 x 800 (default), or HINK-E037A03-A1 3.7 inch 240 x 416.
- Driver ICs: SSD1677 or UC8171/IL0324.
- Display interface: SPI.
- Framebuffer: one 1bpp black/white plane, 48,000 bytes per frame.

The project is now reader-first. The old game module has been removed from the shared app state, home screen, renderer, and simulator flow.

## Version 1.5.0

The reader can import nested book folders, detect common Chinese TXT encodings, rebuild indexes in the background and display excerpts across pages. The Web interface adds file and upload management, filtered note exports and portable reading backups. See [backup and recovery](docs/OPERATION_MANUAL.md#backup-and-recovery) before changing devices or resetting credentials.

## Build

```bash
make reader_sim
make reader_sim_sdl
```

## Test

```bash
make test
make test-external-font
node tests/test_admin.js
PYTHONPATH=. python3 tests/test_reader_soak.py
```

The Web tests use Node 18+ with mocked requests. For JPEG previews in desktop builds, install libjpeg-turbo with pkg-config metadata before building. ESP32 uses the on-chip JPEG decoder.

Run `make benchmark-scan` to measure the CPU time of a cold scan and five repeated scans of 5,000 short TXT files on the host.

The largest host fixture contains 5,000 books, including one with 200,000 pages and 20,000 chapters. The suites exercise 10,000 sequential page reads, 1,000 layout open/release cycles, 10,000 notes, 100 restore cycles, 100 interrupted uploads and transfers up to 200 MiB. Allow at least 500 MiB of free space. These counts measure host software paths. See [hardware validation](docs/OPERATION_MANUAL.md#hardware-validation) for physical tests.

GitHub Actions runs host tests with and without AddressSanitizer and UndefinedBehaviorSanitizer, the SDL smoke test, Node tests and both ESP-IDF builds. The build summary compares RAM and flash bytes to the previous push or pull request base when available. To compare local PlatformIO logs, run `python3 tools/firmware_sizes.py current.log previous.log`. Each log must contain both environments. Firmware artifacts are unsigned.

Use `make test-panels` to run just the display tests. It compiles the same
window and controller tests for both panels and checks HINK text rendering.
The tests use a simulated SPI bus. Electrical timing, contrast and ghosting
still require the corresponding physical panel.

## Run

SDL2 windowed simulator:

```bash
./reader_sim_sdl
```

PPM export simulator:

```bash
./reader_sim
```

Controls:

- Use `w` or Up to move up. Use `s` or Down to move down.
- Use uppercase `W` and `S` in the terminal simulator or Page Up and Page Down in SDL to simulate a held arrow key.
- `h`, Space, or Enter: home/select.
- `b` or Esc: back.
- `p` or Backspace: power.
- `q`: quit.

The headless simulator writes the latest 480 x 800 frame to `out/frame.ppm`.

## Reader tools and updates

The [operation manual](docs/OPERATION_MANUAL.md#reader-tools) covers full-text search, statistics, notes, storage management, device diagnostics, page styles, EPUB images, screensavers, timed deep sleep and Web controls. Open Wi-Fi settings for the temporary Web password. Use HTTP only on a trusted network. Install the matching bootloader and partition table over USB before using [Web firmware updates](docs/OPERATION_MANUAL.md#firmware-updates). The default light sleep supports waking with the buttons. Timed deep sleep requires a reset or a 30-minute wait on this board.

## Current Modules

- Home: six app entries, `阅读 / 文件 / 天气 / 日历 / 英语 / 设置`.
- Files lists directories and opens TXT or EPUB files. BACK from a book returns to the same file selection. The device starts at `/sdcard`, and the simulators use `assets/books`.
- The bookshelf shows nine books per screen. Hold an arrow to move a screen at a time. Short POWER opens shelf management. HOME cycles the selected option and BACK closes the menu. Choose a sort or filter, mark favorites or enable startup resume. Recent reading shows up to ten available books.
- Short POWER on the home page continues the latest available shelf book. Long POWER still saves and sleeps on the device.
- Press HOME in the reader to open the catalog, manage up to eight bookmarks, change settings, jump by percentage, page or chapter, return to a previous position or request a full refresh. In the bookmark list, HOME jumps and short POWER removes the selected bookmark.
- In the jump dialog, short POWER chooses a unit. UP increases the value, DOWN decreases it, and holding either arrow changes the step by a factor of ten. HOME confirms and BACK cancels. Jumping becomes available when full pagination finishes.
- The version 4 snapshot holds settings and the active reading record. The simulators use `out/app_state.txt` and the ESP32 uses NVS. When switching books, the reader archives the previous record by book ID in `out/` or `/sdcard/.ai_mobile/`. Versions 1 through 3 remain readable.
- Web uploads, SD snapshots and index files use a staged write. The reader flushes the new file before replacing the destination. On recovery it restores a missing destination from `.ai-old` and discards uncommitted `.ai-part` files.
- Back: the dedicated BACK key returns to the parent page; POWER long press saves app state and requests display sleep.
- Weather: mock city switching, refresh state, WiFi/offline cache behavior.
- Calendar: month switching and selected-day detail strip.
- English: front/back word card, known/review counts, answer-state dots.
- Settings: font size, line spacing, WiFi, city, and power-saving state.
- About shows the running firmware, chip, selected panel, driver, flash and memory usage, battery, SD, Wi-Fi, uptime and reset reason. The simulator labels itself and leaves unsupported readings blank.
- Storage management shows usage by category, removes orphaned cache files and supports single-book rebuilds or a complete library refresh.
- The device saves excerpts and comments to the SD card. Use the Web device tab to edit comments and download TXT or Markdown. The reader can export the current book directly to SD.

## ESP32 Firmware

The PlatformIO + ESP-IDF firmware reuses the same portable `gfx`, `font`, `app`, and `ui` modules as the simulators.

Build firmware:

```bash
pio run -e esp32-n16r8
```

Build the HINK-E037A03-A1 firmware:

```bash
pio run -e esp32-n16r8-hink-e037a03-a1
```

The HINK target lays out reader text on its native 240 x 416 grid. Built-in
text sizes are 12, 14, 16, 18 and 20 pixels. External families use the nearest
available bitmap size and pagination accounts for its glyph height. The other
UI elements use the shared 480 x 800 canvas with half-coverage sampling.
Its physical frame is 12,480 bytes and
BUSY is active-low. Use the same GPIO-level SPI signals listed below when the
panel is connected through a compatible 24-pin EPD power/adapter circuit.
Do not plug the bare HINK FPC into the existing SSD1677 PCB until its FPC pinout
and high-voltage reference circuit have been checked against the exact panel
datasheet.

Upload firmware:

```bash
pio run -e esp32-n16r8 -t upload
```

Monitor serial logs:

```bash
pio device monitor -e esp32-n16r8
```

### Firmware modules

- `src/main_esp.c` coordinates startup, user input, task results and display updates.
- `src/platform/esp_state_store.c` owns NVS/SD snapshots, background writes and synchronous flushes.
- `src/platform/esp_reader_tasks.c` starts indexing, pagination and prefetch workers.
- `src/platform/esp_device_services.c` manages network sessions, weather, clock and battery updates. The main loop handles the requested header or page refresh.
- `src/ui/pages.c` dispatches to the individual `page_*.c` renderers. Shared drawing helpers and status bars live in `page_common.c`.

### Hardware status

- `src/platform/epd_panel.h` selects panel geometry, controller family, frame size, and BUSY polarity at compile time.
- `src/platform/esp_board_config.h` centralizes the shared SPI wiring and timing constants.
- `src/platform/epd_frame.c` converts between UI and native rectangles, aligns partial windows to bytes, and packs full or partial 1bpp frames. Automatic updates reuse the packed frame used for comparison.
- `src/platform/epd_controller.h` selects the driver. Both controllers use the command, data, BUSY and delay callbacks defined in `epd_io.h`.
- `src/platform/ssd1677.c` implements SSD1677 reset-time setup, RAM addressing, full-frame transfer, refresh, BUSY synchronization, power-off, and deep sleep.
- `src/platform/il0324.c` implements the HINK 240 x 416 UC8171/IL0324 command sequence, full/partial transfer, refresh, and sleep.
- `src/platform/esp_display.c` connects the selected controller to ESP-IDF GPIO/SPI.
- `src/platform/esp_input.c` scans BACK/POWER/UP/HOME/DOWN in a dedicated 20ms FreeRTOS task, applies 40ms debounce, and queues events while E-Ink refresh blocks the UI loop.
- `src/platform/esp_sd.c` mounts a FAT-formatted SPI SD card at `/sdcard`; startup indexes alphabetically sorted `.txt` and `.epub` files from `/sdcard/books`.
- POWER long press is detected after 1200ms, synchronously saves reading state, sleeps the active panel, stops Wi-Fi/Web services, and enters GPIO-wakeable light sleep.
- `src/app/reader_library.c` indexes TXT and EPUB files. Per-book `.idx` files under `/sdcard/.ai_mobile/indexes` or `out/indexes` store variable-length offset and chapter tables. The first nine books get previews. Large indexes load when selected. Background work saves checkpoints at 2,048 pages and each doubling thereafter. Corrupt indexes are rebuilt and a successful directory scan removes obsolete indexes.
- `shelf.dat` and its incremental journal `shelf.log` hold favorites, first-seen order, reading times, progress and the startup resume preference. Books imported in one scan use modification time to break ties. Sort and filter choices last for the session.
- `src/app/app_persistence.c` captures durable app state into a versioned text payload, with simulator file save/load wired through `out/app_state.txt` and ESP32 NVS save/load wired through the `reader/app_state` key.
- The desktop simulators load TXT and EPUB files from `assets/books/realbook`; no built-in book-text fallback is provided.
- Text sources may use form-feed (`\f`) for explicit page breaks; plain text without page breaks is split automatically on UTF-8-safe boundaries.
- The 480 x 800 UI framebuffer is allocated from PSRAM instead of the ESP-IDF main-task stack.
- The SSD1677 display layer keeps a 48,000-byte previous-frame cache in PSRAM and derives one byte-aligned dirty rectangle from actual framebuffer differences. Unchanged frames are skipped, small changes use one differential partial refresh, and generic UI changes covering at least 70% of the panel use a full refresh. Entering the reader and turning text pages explicitly use a partial refresh for the reader area; the cumulative ghosting limit still promotes an occasional update to a full refresh.
- Reader refresh limits for clear, balanced and fast modes are 5/12/24 updates on SSD1677 and 5/10/20 on HINK. The area budget can trigger an earlier full refresh. Adjust the count limits in `src/platform/reading_refresh.h` after measuring actual ghosting.
- The reader matches content across moves and renames and migrates older path-and-size records. For large files it caches a fingerprint using size, modification time and three samples. Web replacement invalidates the hint. An offline edit that leaves all those inputs unchanged can require clearing the affected `.fid` and `.idx` files. Identical copies on one shelf use path information to distinguish them.
- Uploads receive data outside the storage lock and write at most 16 KiB per lock acquisition. The Web UI supports cancellation, overwrite confirmation and retries. Books up to 200 MiB use 512 KiB chunks with a persisted offset and CRC32. Select the same file again to resume. Each chunk has its own timeout.
- Opening a newly indexed book exposes its first 16 pages immediately and continues full-book pagination on the other CPU core. Rendering a page synchronously caches the next ready page, and background progress never triggers an E-Ink refresh by itself, so page turns within the ready range remain responsive.
- The home screen is displayed before Wi-Fi starts. The station starts NTP when it receives an IP address. Weather requests wait for a valid clock within the network window. Clock, battery and weather updates redraw the header and home info card unless the page body also changes.
- Serial logs report `first frame` (from entry to `app_main`), `input loop ready`, and `page turn` (from input dispatch to display completion, per successful same-book button batch). Memory samples show free bytes and the minimum free bytes for internal RAM and PSRAM at the first frame, library completion, first turn and every 20 turns.
- Open Settings and press HOME to edit SSID/password on the device. With battery saving enabled, Wi-Fi turns off after boot-time sync/weather work and is restarted only for Wi-Fi settings, manual sync, or scheduled weather; the Web admin follows the same lifecycle.
- Battery saving enables 40–160MHz dynamic frequency scaling and automatic tickless light sleep. After the selected idle interval (30, 60, 180 or 300 seconds, at least 120 seconds in the reading view) and once background work is idle, the device enters GPIO-wakeable light sleep with a 10-minute maintenance wake. Non-interactive reader status clocks update every 10 minutes, or every 30 minutes below 15% battery; automatic weather refresh is disabled below 15%.

Current E-Ink wiring:

| EPD pin | ESP32 pin |
|---------|-----------|
| BUSY | GPIO4 |
| RST | GPIO16 |
| DC | GPIO15 |
| CS | GPIO5 |
| SCK | GPIO18 |
| SDA/MOSI | GPIO17 |
| GND | GND |
| VCC | 3V |

Current button wiring:

| Button | ESP32 pin | Note |
|--------|-----------|------|
| BACK | GPIO42 | Internal pull-up; button connects to GND |
| POWER | GPIO41 | External 10k pull-up to 3.3V |
| UP | GPIO38 | External 10k pull-up to 3.3V |
| HOME | GPIO39 | External 10k pull-up to 3.3V |
| DOWN | GPIO40 | External 10k pull-up to 3.3V |

Current SD expansion-board wiring:

| SD pin | ESP32-S3 pin | Note |
|--------|----------------|------|
| CS | GPIO13 | Dedicated SD chip select |
| MOSI | GPIO17 | Shared with E-Ink SDA/MOSI |
| CLK | GPIO18 | Shared with E-Ink SCK |
| MISO | GPIO21 | SD data back to ESP32-S3 |
| GND | GND | Common ground |
| VCC | 3V3 | Use a 3.3V-compatible module |

Format the card as FAT32 and place UTF-8 text files under `/books`. The SD module
normally provides the required SPI pull-ups; if yours does not, add external
10k pull-ups as required by the card/module design.

## Font Asset

The simulator uses tracked bitmap font assets in `assets/fonts/` so host output stays deterministic.

To regenerate them on macOS:

```bash
python3 tools/generate_font.py
```
