#include "aquarium.h"
#include "config.h"
#include "display.h"
#include "interaction.h"
#include "network.h"
#include "sdcard.h"
#include "splash.h"

#include <Arduino.h>
#include <esp32-hal-rgb-led.h>
#include <lvgl.h>

namespace
{
bool aquariumReady = false;
}

void setup()
{
    // The onboard WS2812 can retain its last color across a software reset.
    neopixelWrite(39, 0, 0, 0);
    Serial.begin(115200);

    // 没插卡不影响任何功能，只是位图场景不可用
    startSdCard();

    if (!startDisplay())
        return;

    // The panel is already filled black, so lighting it here cannot flash white.
    enableBacklight();

    // Bring the access point up first, then hold the splash while it settles.
    startWebUi();
    showSplash();

    aquariumReady = startAquarium();
    if (!aquariumReady)
        return;

    startInteraction();
}

void loop()
{
    if (aquariumReady)
    {
        pollInteraction();
        pollWebUi();
        lv_timer_handler();
    }
    delay(5);
}
