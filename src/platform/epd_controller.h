#ifndef EPD_CONTROLLER_H
#define EPD_CONTROLLER_H

#include "platform/epd_panel.h"
#include "platform/epd_io.h"

typedef epd_io_t epd_controller_io_t;

#if EPD_PANEL_MODEL == EPD_PANEL_HINK_E037A03_A1
#include "platform/il0324.h"
_Static_assert(EPD_NATIVE_WIDTH == IL0324_PANEL_WIDTH &&
               EPD_NATIVE_HEIGHT == IL0324_PANEL_HEIGHT, "panel/controller size mismatch");
typedef il0324_t epd_controller_t;
#define epd_controller_init il0324_init
#define epd_controller_present il0324_present
#define epd_controller_present_partial il0324_present_partial
#define epd_controller_sleep il0324_sleep
#else
#include "platform/ssd1677.h"
_Static_assert(EPD_NATIVE_WIDTH == SSD1677_PANEL_WIDTH &&
               EPD_NATIVE_HEIGHT == SSD1677_PANEL_HEIGHT, "panel/controller size mismatch");
typedef ssd1677_t epd_controller_t;
#define epd_controller_init ssd1677_init
#define epd_controller_present ssd1677_present
#define epd_controller_present_partial ssd1677_present_partial
#define epd_controller_sleep ssd1677_sleep
#endif

#endif
