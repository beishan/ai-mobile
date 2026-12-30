# AI Mobile E-Ink Reader

ESP32-S3 reader firmware and desktop simulators for selectable black/white E-Ink panels.

Current hardware target:

- MCU: ESP32-S3 N16R8.
- Panels: OSPTEK 4.26 inch 480 x 800 (default), or HINK-E037A03-A1 3.7 inch 240 x 416.
- Driver ICs: SSD1677 or UC8171/IL0324.
- Display interface: SPI.
- Framebuffer: one 1bpp black/white plane, 48,000 bytes per frame.

The project is now reader-first. The old game module has been removed from the shared app state, home screen, renderer, and simulator flow.

## Build

```bash
make reader_sim
make reader_sim_sdl
```

## Test

```bash
make test
make test-external-font
```

The reader tests create an isolated library with over 100 files and a 2,500-chapter novel. They check delayed progress restoration, font changes, bookmark navigation, snapshot migration and interrupted file replacement.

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

- `w` / Up: up or previous item.
- `s` / Down: down or next item.
- `h`, Space, or Enter: home/select.
- `b` or Esc: back.
- `p` or Backspace: power.
- `q`: quit.

The headless simulator writes the latest 480 x 800 frame to `out/frame.ppm`.

## Current Modules

- Home: six app entries, `阅读 / 文件 / 天气 / 日历 / 英语 / 设置`.
- Files: browses `/sdcard`, enters folders, returns to parent folders, and opens selected UTF-8 `.txt` files in the reader.
- The bookshelf shows nine TXT or EPUB books per screen. Move past the last item to reach the next screen. The first nine books get startup previews. Later books load their text and page index when opened.
- Press HOME in the reader to open the menu. Add or remove a bookmark on the current page, or open `我的书签` to choose from up to eight bookmarks per book. HOME jumps to the selected bookmark, a short POWER press removes it and BACK closes the list.
- The version 4 snapshot holds settings and the active reading record. The simulators use `out/app_state.txt` and the ESP32 uses NVS. When switching books, the reader archives the previous record by book ID in `out/` or `/sdcard/.ai_mobile/`. Versions 1 through 3 remain readable.
- Web uploads, SD snapshots and index files use a staged write. The reader flushes the new file before replacing the destination. On recovery it restores a missing destination from `.ai-old` and discards uncommitted `.ai-part` files.
- Back: the dedicated BACK key returns to the parent page; POWER long press saves app state and requests display sleep.
- Weather: mock city switching, refresh state, WiFi/offline cache behavior.
- Calendar: month switching and selected-day detail strip.
- English: front/back word card, known/review counts, answer-state dots.
- Settings: font size, line spacing, WiFi, city, and power-saving state.
- About: ESP32-S3 N16R8 plus 4.26 inch 480 x 800 SSD1677 SPI panel target.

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
- `src/app/reader_library.c` indexes SD TXT and EPUB files used by the bookshelf and reader. EPUB package metadata and spine-ordered XHTML are extracted into a hidden SD cache. Page offsets and chapter titles grow on demand in PSRAM. The startup cache skips indexes larger than 2,048 pages or 128 chapters. Such indexes are rebuilt when needed.
- `src/app/app_persistence.c` captures durable app state into a versioned text payload, with simulator file save/load wired through `out/app_state.txt` and ESP32 NVS save/load wired through the `reader/app_state` key.
- The desktop simulators load TXT and EPUB files from `assets/books/realbook`; no built-in book-text fallback is provided.
- Text sources may use form-feed (`\f`) for explicit page breaks; plain text without page breaks is split automatically on UTF-8-safe boundaries.
- The 480 x 800 UI framebuffer is allocated from PSRAM instead of the ESP-IDF main-task stack.
- The SSD1677 display layer keeps a 48,000-byte previous-frame cache in PSRAM and derives one byte-aligned dirty rectangle from actual framebuffer differences. Unchanged frames are skipped, small changes use one differential partial refresh, and generic UI changes covering at least 70% of the panel use a full refresh. Entering the reader and turning text pages explicitly use a partial refresh for the reader area; the cumulative ghosting limit still promotes an occasional update to a full refresh.
- Partial refreshes are counted globally by the display driver. A full refresh clears ghosting after either 24 consecutive partial updates or roughly 12 screenfuls of cumulative updated area. Reader pages therefore normally remain partial for about 12 page turns; adjust `ESP_EPD_PARTIAL_REFRESH_LIMIT` or `ESP_EPD_PARTIAL_AREA_SCREENS` in `esp_board_config.h` if the panel needs a different interval.
- TXT/EPUB pagination follows the selected font size/family, line spacing, margins, indentation, and bold width. The reader uses path and size to identify a book across shelf reordering. It restores the page containing the saved byte position after a layout change. A saved position beyond the preview remains pending until pagination completes. Renaming a file or changing its size gives it a new ID.
- Opening a newly indexed book exposes its first 16 pages immediately and continues full-book pagination on the other CPU core. Rendering a page synchronously caches the next ready page, and background progress never triggers an E-Ink refresh by itself, so page turns within the ready range remain responsive.
- The home screen is displayed before Wi-Fi starts. The station starts NTP when it receives an IP address. Weather requests wait for a valid clock within the network window. Clock, battery and weather updates redraw the header and home info card unless the page body also changes.
- Serial logs report `first frame` (from entry to `app_main`), `input loop ready`, and `page turn` (from input dispatch to display completion, per successful same-book button batch). Memory samples show free bytes and the minimum free bytes for internal RAM and PSRAM at the first frame, library completion, first turn and every 20 turns.
- Open Settings and press HOME to edit SSID/password on the device. With battery saving enabled, Wi-Fi turns off after boot-time sync/weather work and is restarted only for Wi-Fi settings, manual sync, or scheduled weather; the Web admin follows the same lifecycle.
- Battery saving enables 40–160MHz dynamic frequency scaling and automatic tickless light sleep. After 30 seconds without input and once background work is idle, the device enters GPIO-wakeable light sleep with a 10-minute maintenance wake. Non-interactive reader status clocks update every 10 minutes, or every 30 minutes below 15% battery; automatic weather refresh is disabled below 15%.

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
