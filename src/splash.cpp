#include "splash.h"
#include "config.h"

#include <Arduino.h>
#include <lvgl.h>

#include <cstdio>

namespace
{
constexpr uint32_t SplashHoldMs = 2200;
constexpr int SplashWidth = 240;

lv_obj_t *makeLabel(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, const char *text, int y)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_remove_style_all(label);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_text(label, text);
    lv_obj_set_width(label, SplashWidth);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}
} // namespace

void showSplash()
{
    lv_obj_t *screen = lv_scr_act();
    lv_obj_clean(screen);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

    makeLabel(screen, &lv_font_montserrat_28, lv_color_white(), "CYBER FISH", 52);
    makeLabel(screen, &lv_font_montserrat_14, lv_color_hex(0x5f8fa8), ProductVersion, 86);

    lv_obj_t *rule = lv_obj_create(screen);
    lv_obj_remove_style_all(rule);
    lv_obj_set_size(rule, 132, 1);
    lv_obj_set_style_bg_color(rule, lv_color_hex(0x1d4155), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_align(rule, LV_ALIGN_TOP_MID, 0, 116);

    char wifiLine[48];
    char passLine[48];
    snprintf(wifiLine, sizeof(wifiLine), "WiFi  %s", AccessPointSsid);
    snprintf(passLine, sizeof(passLine), "Pass  %s", AccessPointPassword);

    const char *lines[] = {
        wifiLine,
        passLine,
        "http://192.168.4.1",
    };
    for (int i = 0; i < 3; ++i)
        makeLabel(screen, &lv_font_montserrat_14, lv_color_hex(0xbfe6f5), lines[i], 136 + i * 24);

    lv_refr_now(nullptr);
    delay(SplashHoldMs);

    lv_obj_clean(screen);
    lv_refr_now(nullptr);
}
