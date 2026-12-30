# Operation Manual

## Target

- Device: ESP32-S3 N16R8 reader.
- Display: 4.26 inch 480 x 800 black/white high-refresh E-Ink.
- Controller: SSD1677.
- Interface: SPI.

## ESP32 Firmware Build

Build the real-device firmware:

```bash
pio run -e esp32-n16r8
```

Upload to the connected ESP32:

```bash
pio run -e esp32-n16r8 -t upload
```

Open the serial monitor:

```bash
pio device monitor -e esp32-n16r8
```

## E-Ink Wiring

The wiring map is centralized in `src/platform/esp_board_config.h`. Change that file first if hardware wiring changes, then update this table and `requires01.md`.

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

Button wiring:

| Button | ESP32 pin | Note |
|--------|-----------|------|
| BACK | GPIO42 | Internal pull-up; button connects to GND |
| POWER | GPIO41 | External 10k pull-up to 3.3V |
| UP | GPIO38 | External 10k pull-up to 3.3V |
| HOME | GPIO39 | External 10k pull-up to 3.3V |
| DOWN | GPIO40 | External 10k pull-up to 3.3V |

SD expansion-board wiring (shared SPI bus):

| SD pin | ESP32-S3 pin | Note |
|--------|----------------|------|
| CS | GPIO13 | Independent from E-Ink CS |
| MOSI | GPIO17 | Shared with E-Ink SDA/MOSI |
| CLK | GPIO18 | Shared with E-Ink SCK |
| MISO | GPIO21 | Kept away from native USB GPIO19/20 |
| GND | GND | Common ground |
| VCC | 3V3 | The module must be 3.3V compatible |

Use a FAT32 card and put UTF-8 TXT and EPUB books in `/books`. The firmware mounts the card at `/sdcard` and builds the shelf in the background.
An absent or invalid card leaves the bookshelf empty; the display and other
applications continue to start. Both E-Ink and SD chip-select lines must remain high
while the other device is using the shared bus.

## Reading controls

| Screen | Action |
|---|---|
| Home | Short POWER continues the most recently opened shelf book. HOME on 阅读 opens the shelf. |
| Shelf | Hold UP or DOWN to move nine books. Short POWER opens 书架管理. Use UP and DOWN to choose a row, HOME to cycle and BACK to close. |
| Shelf management | 收藏 toggles a favorite. 排序 cycles name, reverse name, last read, import time and progress. 筛选 selects all, ten most recent, favorites, unread, in progress, finished, TXT or EPUB. 开机续读 toggles startup resume. |
| Files | Hold an arrow to move eight items. HOME opens the selected file or directory. BACK from reading returns to the same item. |
| Reader | HOME opens the menu. 查看目录 starts on the current chapter. Holding an arrow in the catalog moves 14 chapters. 全屏刷新 clears residual ink. |
| Reading settings | 长按翻页 selects one page, five pages or disabled. 刷新模式 selects 清晰, 均衡 or 快速. The cumulative area limit can force an earlier full refresh. |
| Jump | Wait for pagination to finish. Open 进度跳转 and short press POWER to choose percentage, page or chapter. UP increases and DOWN decreases. Hold either to cycle through step sizes. HOME jumps and BACK cancels. 返回上次位置 switches back. |
| Bookmarks | HOME on a bookmark jumps there. Short POWER removes it. Each book holds up to eight bookmarks. |

A directional hold starts at 500 ms and repeats at 400 ms intervals. POWER long press remains reserved for sleep. The last-read timestamp depends on a valid device clock.

## Reader tools

Open a book, then press HOME to open the reading menu. BACK closes a tool.

| Menu | Controls and behavior |
|---|---|
| 全文搜索 | Once pagination finishes, use UP/DOWN to move the start of a phrase on the current page. Hold DOWN to move ten characters. Hold UP to cycle through the last five keywords. Short POWER cycles the length from one to twelve characters. HOME searches. BACK cancels a scan. Results group exact matches by page. Select 继续搜索 for the next 64 pages of results. HOME jumps to a page with matches underlined. Hold UP or DOWN to move between results in this batch. POWER returns to the list. 返回上次位置 returns to the previous page. |
| 阅读统计 | Shows today's reading time, total time, current book activity, forward page turns and the current reading streak. UP/DOWN cycle through 7-day and 30-day reading charts and the last recorded battery level for each of 30 days. HOME cycles the daily goal through 30, 45, 60 and 15 minutes. Time pauses in menus and after two inactive minutes. Jumping or moving backward adds no turns. Reading the same pages again can add turns. The date and streak require a synchronized clock. The reader saves counters to the SD card in `.ai_mobile/activity.dat`. |
| 页面样式 | Use UP/DOWN to select paragraph spacing, header, footer or progress bar. HOME toggles the option. Paragraph spacing changes pagination. Use 阅读设置 for external font families, font size, margins, indentation, line spacing and bold. |
| 封面与插图 | UP/DOWN browse JPEG resources from the EPUB manifest. A declared JPEG cover appears first. The ESP32 decoder supports baseline JPEG files up to 2 MiB. The gallery displays pictures separately from the reading text. The catalog reads nested EPUB NAV or NCX links and uses XHTML headings when a useful navigation document is unavailable. |
| 添加摘录 | Move the start on the current page with UP/DOWN. POWER switches between start and length. Hold an arrow to move ten characters. HOME saves up to 64 characters (192 UTF-8 bytes), book, chapter, original page, byte position and time. |
| 我的笔记 | Browse this book's excerpts with UP/DOWN. HOME jumps using the saved byte position after layout changes. Wait for pagination if the position is outside the preview. |
| 导出笔记 | Press HOME to write this book's TXT and Markdown files under `/sdcard/.ai_mobile/notes-<book ID>.*`. The editable records live in `notes.dat`. Older excerpts with an unset clock have time zero. |

Older indexes rebuild on first use. EPUB headings and whitespace are extracted differently in this release. Check the restored position and bookmarks in previously opened EPUBs after upgrading.

## Storage and diagnostics

Open 系统设置 → 存储空间 to see total, free and used space and the sizes of books, fonts, EPUB text and indexes. A warning appears below 16 MiB free. UP/DOWN select an operation and HOME confirms. 浏览文件 opens the file browser. 清理失效缓存 removes orphaned EPUB text, tables of contents and index files. A complete shelf scan also cleans orphaned caches. Reading records, notes and bookmarks are separate.

Select 重建单本索引 and tap POWER to change books. Holding an arrow skips ten books. Rebuilding a long book can take time. 重建全部索引 discards derived indexes and rescans the shelf. The first books receive previews and the rest rebuild on demand. Wait for active indexing or pagination to finish before performing maintenance.

Open 关于设备 or use 设备 → 设备诊断与存储 in the Web UI to inspect the running firmware, panel, chip, flash, app partition, memory, battery, SD, Wi-Fi signal, uptime and reset reason.

## Power and screensavers

Select 电池节能模式 in system settings. HOME toggles power saving. Hold UP/DOWN to select an idle interval of 30, 60, 180 or 300 seconds. Reading gets at least 120 seconds so the idle timer can finish counting active time. Short POWER changes what a long POWER press does. Light sleep is the default and supports button wake. The optional timed deep sleep restarts the reader after 30 minutes. The existing five buttons use GPIO38 through GPIO42 and cannot wake this board from deep sleep. Reset the board for an earlier restart. Enable bookshelf startup resume to reopen the last shelf book on boot.

Select 书架布局 and tap POWER to cycle through the current page, a static clock showing the sleep time, an EPUB cover and a custom image. Long POWER saves the reading state and shows the selected screensaver. A missing image falls back to the clock. Wait for indexing, pagination, uploads, Wi-Fi scanning and weather requests to finish before requesting sleep.

## Web controls

Connect to a trusted LAN and open the reader's IP in a browser. Use the 16-character password shown on the reader's Wi-Fi settings screen. Restarting the Web service generates a new password. A new login replaces the previous session. After 15 minutes without requests, log in again. The provisioning hotspot only accepts Wi-Fi setup operations after login. Disable power saving to keep the server available during a session. The books tab accepts multiple TXT and EPUB files, shows favorites and progress, filters names, and asks for confirmation before deleting selected visible books. Refresh progress after reindexing. Each book can be up to 200 MiB. The browser first computes a checksum, then sends 512 KiB chunks. The queue shows progress, speed and estimated time remaining. Confirm overwrites before uploading. The existing book remains available until the completed upload passes CRC32 verification. Leave enough space for both copies. After a disconnect, reselect the same file to resume from the last saved offset. Incomplete files use the suffixes `.resume` and `.state`.

In 设备, open 查看笔记 to edit comments of up to 255 UTF-8 bytes. Save changes before downloading TXT or Markdown. Web exports include all books.

Open 全文搜索 on the reader and wait for pagination. In the browser's 设备 tab submit a keyword of up to 64 UTF-8 bytes. View results on the reader. The same tab can convert PNG or JPEG to a 480 × 800 JPEG screensaver and upload it to `/sdcard/sleep.jpg`.

## Firmware updates

1. First install the full matching PlatformIO build over USB, including the rollback-capable bootloader and the two 5 MiB OTA partitions in `partitions_16mb.csv`. For an older generated `sdkconfig.<environment>`, check that `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` and the custom partition table are enabled before rebuilding. Preserve local configuration overrides.
2. Use `esp32-n16r8` for SSD1677 or `esp32-n16r8-hink-e037a03-a1` for HINK. Release builds use `READER_VERSION` in the top-level CMake file and a panel suffix. Increment the numeric version for each new release.
3. Keep external power connected. In system settings select 软件更新 and press HOME. Enter the one-use six-digit code in 设备 on the Web page within two minutes. Leaving the setting cancels the code. Reauthorize after a failed attempt.
4. The device requires a valid battery reading of at least 30%. Sign the application with the matching private key using `python3 tools/ota_sign.py --sign .pio/build/<environment>/firmware.bin`. Upload the resulting `firmware.signed.bin`. The device checks the project, panel and version, verifies the ECDSA P-256 signature over the SHA-256 digest and validates the inactive partition. It saves progress and reading statistics before selecting the new image. Log in again to check the version and upgrade result.
5. The new app confirms boot after first display presentation and input task startup. The rollback-capable bootloader can restore the previous app if the new app resets before confirmation. This check does not cover failures after confirmation.

The signing tool uses the Python `cryptography` package. Keep a secure offline backup of `.reader-keys/ota.pem`. It is excluded from Git. The firmware embeds the corresponding public key from `src/platform/ota_public_key.h`. An independent installation without the matching private key can move the public header aside, run `python3 tools/ota_sign.py --init` to create its own key pair, then rebuild and install over USB. Existing devices require a USB installation to adopt that new public key.

The Web interface uses plain HTTP. Credentials, notes and book contents travel without transport encryption. Use an isolated trusted network and keep USB recovery available.

## Current Firmware Status

- `app_main` renders the shared UI into the 480 x 800 framebuffer.
- To enable automatic time, open Settings and press HOME to enter the Wi-Fi configuration page. Select SSID or password with UP/DOWN, press HOME to edit, use UP/DOWN to choose each character, HOME to add it, POWER to delete, and BACK to finish that field. Select “保存并重启校时” to persist the credentials in NVS and reboot. The home screen appears before networking starts. The clock shows `--:--` until time is available. After Wi-Fi connects, the device queries `ntp.aliyun.com` in the background and displays local time in `CST-8`. ESP32-S3 has no battery-backed RTC, so it must synchronize again after a power loss.
- The home page includes a file-browser entry. UP/DOWN selects an item, HOME enters a directory or opens a TXT or EPUB file, and BACK returns to the parent directory or home page.
- `esp_sd` initializes the shared SPI bus and mounts the card before the first E-Ink transaction; `esp_display` then attaches the SSD1677 device to the same bus.
- `esp_display` provides reset, busy wait, command send, and data send primitives.
- `platform/epd_frame` packs each rendered frame into one 48,000-byte black/white 1bpp plane.
- `esp_input` scans BACK/POWER/UP/HOME/DOWN in a dedicated 20ms FreeRTOS task with 40ms debounce. An eight-event queue retains presses made while the E-Ink refresh path is blocking.
- POWER long press uses a 1200ms threshold. Firmware saves app state to NVS and requests display sleep.
- App state persistence is backed by NVS at namespace/key `reader/app_state`; firmware restores it during boot and saves it after button events.
- Frame presentation rotates the portrait framebuffer 180 degrees into the panel's native 800 x 480 RAM order, writes previous/current RAM, triggers the OTP full-refresh waveform, and waits for BUSY to clear.
- Long-press sleep powers the controller off and sends the SSD1677 deep-sleep command. The next presentation performs a hardware reset and reinitializes it.
- On the home page, UP/DOWN redraws only the old and new selection-tile windows. Bookshelf selection and in-folder file-list navigation likewise refresh only the affected cards/rows; entering a folder reloads the list and therefore keeps a full refresh.
- In the reader, UP/DOWN page turns redraw the text/progress area only; reader-menu changes, catalog selection, and in-place reader-setting edits also use their respective partial windows. Weather, calendar, English cards, settings, and Wi-Fi editing use bounded same-page partial windows. Entering a different page remains a full refresh.
- Balanced mode performs a full refresh after up to 12 partial updates on SSD1677 or 10 on HINK. The cumulative area limit can trigger an earlier refresh. The counter resets after every successful full refresh.
- Before release, validate orientation, BUSY polarity, full refresh, home selection partial refresh, wake-after-sleep, and repeated refresh behavior on the exact GDEQ0426T82-compatible panel.
- The SSD1677 behavior and BUSY polarity follow the successfully run `ping_test`; GPIOs were remapped to pins exposed by the ESP32-S3 N16R8 board.
