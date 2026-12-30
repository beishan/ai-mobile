CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -pedantic -I src -I assets
SDL_CFLAGS := $(shell sdl2-config --cflags)
SDL_LIBS := $(shell sdl2-config --libs)

HINK_BIN := out/test_hink
TEST_BIN := tests/test_runner
READER_TEST_BIN := out/test_reading
STAGE_TEST_BIN := out/test_stage8
JPEG_LIBS := $(shell pkg-config --libs libturbojpeg 2>/dev/null)
ifneq ($(strip $(JPEG_LIBS)),)
JPEG_FLAGS := -DUSE_TURBOJPEG $(shell pkg-config --cflags libturbojpeg)
endif
UI_SRCS := src/ui/reader_image.c src/ui/pages.c src/ui/page_simple.c src/ui/page_layout.c src/ui/icons.c \
           src/ui/page_common.c src/ui/page_home.c src/ui/page_library.c src/ui/page_reader.c \
           src/ui/page_weather.c src/ui/page_calendar.c src/ui/page_settings.c src/ui/page_wifi.c
COMMON_SRCS := src/app/text_codec.c src/app/archive.c src/platform/reader_info.c src/app/notes.c src/platform/resume.c src/app/book_search.c src/app/reading_stats.c src/app/reader_tools.c src/ui/page_tools.c src/platform/file_commit.c src/app/reading_position.c src/app/shelf.c src/gfx/gfx.c src/platform/epd_frame.c src/platform/input_debounce.c src/platform/storage_io.c \
               src/platform/esp_time_sync_host.c src/app/app_state.c src/app/app_page_names.c \
               src/app/app_persistence.c src/app/file_browser.c src/app/reader_library.c src/app/reader_index.c \
               src/app/reader_library_path.c src/app/epub_reader.c src/font/font.c \
               src/font/font_metadata.c $(UI_SRCS)
COMMON_HEADERS := $(wildcard src/app/*.h src/ui/*.h src/gfx/*.h src/font/*.h src/platform/*.h)
TEST_SRCS := tests/test_runner.c src/platform/ssd1677.c \
             src/platform/sim_display.c src/platform/sdl_display.c $(COMMON_SRCS)
SIM_SRCS := src/main.c src/platform/sim_display.c $(COMMON_SRCS)
SDL_SIM_SRCS := src/main_sdl.c src/platform/sdl_display.c $(COMMON_SRCS)

# External font test
EXT_FONT_TEST_BIN := out/test_external_font
EXT_FONT_TEST_SRCS := tests/test_external_font.c src/gfx/gfx.c src/platform/storage_io.c src/platform/sim_display.c src/font/font.c src/font/font_metadata.c

.PHONY: test clean test-external-font test-panels benchmark-scan

test: test-panels $(TEST_BIN) $(READER_TEST_BIN) $(STAGE_TEST_BIN)
	./$(TEST_BIN)
	./$(READER_TEST_BIN)
	./$(STAGE_TEST_BIN)

benchmark-scan: $(STAGE_TEST_BIN)
	./$(STAGE_TEST_BIN) --benchmark

$(STAGE_TEST_BIN): tests/test_stage8.c $(COMMON_SRCS) $(COMMON_HEADERS)
	mkdir -p out
	$(CC) $(CFLAGS) -DREADER_TEST_CACHE tests/test_stage8.c $(COMMON_SRCS) $(JPEG_FLAGS) $(JPEG_LIBS) -lz -o $@

$(READER_TEST_BIN): tests/test_reading.c $(COMMON_SRCS) $(COMMON_HEADERS)
	mkdir -p out
	$(CC) $(CFLAGS) -DREADER_TEST_CACHE tests/test_reading.c $(COMMON_SRCS) $(JPEG_FLAGS) $(JPEG_LIBS) -lz -o $@

PANEL_TEST_SRCS := tests/test_panel_config.c src/platform/epd_frame.c src/gfx/gfx.c
HINK_FLAGS := -DEPD_PANEL_MODEL=EPD_PANEL_HINK_E037A03_A1
test-panels: $(HINK_BIN) out/test_ssd1677_panel out/test_hink_panel
	./out/test_ssd1677_panel
	./out/test_hink_panel
	./$(HINK_BIN)

out/test_ssd1677_panel: $(PANEL_TEST_SRCS) src/platform/ssd1677.c $(COMMON_HEADERS)
	mkdir -p out
	$(CC) $(CFLAGS) $(PANEL_TEST_SRCS) src/platform/ssd1677.c -o $@

out/test_hink_panel: $(PANEL_TEST_SRCS) src/platform/il0324.c $(COMMON_HEADERS)
	mkdir -p out
	$(CC) $(CFLAGS) -DTEST_HINK $(HINK_FLAGS) $(PANEL_TEST_SRCS) src/platform/il0324.c -o $@

HINK_SRCS := tests/test_hink.c $(COMMON_SRCS)
$(HINK_BIN): $(HINK_SRCS) $(COMMON_HEADERS)
	mkdir -p out
	$(CC) $(CFLAGS) $(HINK_FLAGS) $(HINK_SRCS) $(JPEG_FLAGS) $(JPEG_LIBS) -lz -o $@

test-external-font: $(EXT_FONT_TEST_BIN)
	./$(EXT_FONT_TEST_BIN)

reader_sim: $(SIM_SRCS) $(COMMON_HEADERS)
	$(CC) $(CFLAGS) -DREADER_SIM_CACHE $(SIM_SRCS) $(JPEG_FLAGS) $(JPEG_LIBS) -lz -o reader_sim

reader_sim_sdl: $(SDL_SIM_SRCS) $(COMMON_HEADERS)
	$(CC) $(CFLAGS) -DREADER_SIM_CACHE $(SDL_CFLAGS) $(SDL_SIM_SRCS) $(SDL_LIBS) $(JPEG_FLAGS) $(JPEG_LIBS) -lz -o reader_sim_sdl

$(TEST_BIN): $(TEST_SRCS) $(COMMON_HEADERS)
	$(CC) $(CFLAGS) $(SDL_CFLAGS) $(TEST_SRCS) $(SDL_LIBS) $(JPEG_FLAGS) $(JPEG_LIBS) -lz -o $(TEST_BIN)

$(EXT_FONT_TEST_BIN): $(EXT_FONT_TEST_SRCS)
	mkdir -p out
	$(CC) $(CFLAGS) $(EXT_FONT_TEST_SRCS) -o $(EXT_FONT_TEST_BIN)

clean:
	rm -f $(TEST_BIN) $(READER_TEST_BIN) $(STAGE_TEST_BIN) reader_sim reader_sim_sdl $(EXT_FONT_TEST_BIN)
	rm -rf out
