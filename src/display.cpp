#include "display.h"

#include <Arduino_GFX_Library.h>
#include <lvgl.h>

namespace
{
constexpr int LcdSck = 41;
constexpr int LcdMosi = 42;
constexpr int LcdDc = 40;
constexpr int LcdReset = 45;
constexpr int LcdBacklight = 46;
constexpr int BufferRows = 30;

Arduino_ESP32SPI bus(LcdDc, GFX_NOT_DEFINED, LcdSck, LcdMosi, GFX_NOT_DEFINED);
Arduino_ST7789 display(&bus, LcdReset, 0, true, DisplayWidth, DisplayHeight);
alignas(4) lv_color_t pixels[DisplayWidth * BufferRows];
lv_disp_draw_buf_t drawBuffer;
lv_disp_drv_t displayDriver;

void flushDisplay(lv_disp_drv_t *driver, const lv_area_t *area, lv_color_t *colors)
{
    display.draw16bitRGBBitmap(area->x1, area->y1, &colors->full,
                               lv_area_get_width(area), lv_area_get_height(area));
    lv_disp_flush_ready(driver);
}
} // namespace

bool startDisplay()
{
    pinMode(LcdBacklight, OUTPUT);
    digitalWrite(LcdBacklight, HIGH);
    if (!display.begin(80000000))
        return false;

    // Match the orientation of the film on the transparent HoloCubic S3.
    bus.beginWrite();
    bus.writeCommand(ST7789_MADCTL);
    bus.write(ST7789_MADCTL_MX | ST7789_MADCTL_RGB);
    bus.endWrite();
    display.fillScreen(BLACK);

    lv_init();
    lv_disp_draw_buf_init(&drawBuffer, pixels, nullptr, DisplayWidth * BufferRows);
    lv_disp_drv_init(&displayDriver);
    displayDriver.hor_res = DisplayWidth;
    displayDriver.ver_res = DisplayHeight;
    displayDriver.flush_cb = flushDisplay;
    displayDriver.draw_buf = &drawBuffer;
    return lv_disp_drv_register(&displayDriver) != nullptr;
}

void enableBacklight()
{
    digitalWrite(LcdBacklight, LOW);
}
