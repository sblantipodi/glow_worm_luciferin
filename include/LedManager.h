/*
  LedManager.h - Glow Worm Luciferin for Firefly Luciferin
  All in one Bias Lighting system for PC

  Copyright © 2020 - 2026  Davide Perini

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <https://www.gnu.org/licenses/>.
*/

#ifndef GLOW_WORM_LUCIFERIN_LEDMANAGER_H
#define GLOW_WORM_LUCIFERIN_LEDMANAGER_H

#include <NeoPixelBus.h>
#include <NeoPixelAnimator.h>
#include "Globals.h"

constexpr const char *LED_NUM_PARAM = "lednum";
constexpr const char *LED_NUM_FILENAME = "led_number.json";
constexpr const char *WHITE_TEMP_PARAM = "whitetemp";
constexpr const char *WHITE_TEMP_FILENAME = "whitetemp.json";
constexpr uint8_t WHITE_TEMP_CORRECTION_DISABLE = 65;

class LedManager {

public:
#if defined(ARDUINO_ARCH_ESP32)
    NeoPixelBus<NeoRgbFeature, NeoEsp32BitBangWs2812xMethod> *builtInLed = NULL;
    NeoPixelBus<NeoRgbFeature, NeoWs2812xMethod> *ledsEsp32 = NULL; // Hardware, ALL GPIO, yes serial read/write
    NeoPixelBus<NeoRgbwFeature, NeoSk6812Method> *ledsEsp32Rgbw = NULL; // Hardware, ALL GPIO, yes serial read/write
    NeoPixelBus<DotStarRgbFeature, DotStarMethod> *ledsEsp32DotStar = NULL; // Hardware, ALL GPIO, yes serial read/write
#else
    NeoPixelBus<NeoRgbFeature, Neo800KbpsMethod> *ledsDma = NULL; // Hardware DMA, GPIO3, no serial read, yes serial write
    NeoPixelBus<NeoRgbwFeature, NeoSk6812Method> *ledsDmaRgbw = NULL; // Hardware DMA, GPIO3, no serial read, yes serial write
    NeoPixelBus<NeoRgbFeature, NeoEsp8266Uart1800KbpsMethod> *ledsUart = NULL; // Hardware UART, GPIO2, yes serial read/write
    NeoPixelBus<NeoRgbwFeature, NeoEsp8266Uart1Sk6812Method> *ledsUartRgbw = NULL; // Hardware UART, GPIO2, yes serial read/write
    NeoPixelBus<NeoRgbFeature, NeoEsp8266BitBangWs2812xMethod> *ledsStandard = NULL; // No hardware, ALL GPIO, yes serial read/write
    NeoPixelBus<NeoRgbwFeature, NeoEsp8266BitBangSk6812Method> *ledsStandardRgbw = NULL; // No hardware, ALL GPIO, yes serial read/write
    NeoPixelBus<DotStarRgbFeature, DotStarMethod> *ledsDotStar = NULL; // No hardware, ALL GPIO, yes serial read/write
#endif
    static constexpr const char *COLOR_MODE_FILENAME = "color_mode.json";
    static constexpr const char *COLOR_ORDER_FILENAME = "color_order.json";
    static constexpr const char *COLOR_MODE_PARAM = "colorMode";
    static constexpr const char *COLOR_ORDER_PARAM = "colorOrder";
    static constexpr const char *LDR_FILENAME = "ldr.json";
    static constexpr const char *PIN_FILENAME = "pin.json";
    static constexpr const char *LDR_CAL_FILENAME = "ldrCal.json";
    static constexpr const char *LDR_PARAM = "ldr";
    static constexpr const char *LDR_TO_PARAM = "ldrTurnOff";
    static constexpr const char *LDR_INTER_PARAM = "ldrInterval";
    static constexpr const char *MIN_LDR_PARAM = "minLdr";
    static constexpr const char *MAX_LDR_PARAM = "maxLdr";
    static constexpr const char *RELAY_PIN_PARAM = "relayPin";
    static constexpr const char *RELAY_INV_PARAM = "relayInv";
    static constexpr const char *LED_BUILTIN_PARAM = "ledBuiltin";
    static constexpr const char *SB_PIN_PARAM = "sbPin";
    static constexpr const char *LDR_PIN_PARAM = "ldrPin";
    static constexpr const char *EFFECT_FILENAME = "effect.json";
    uint16_t dynamicLedNum = 511;
    byte red = 255;
    byte green = 82;
    byte blue = 0;
    bool stateOn = false;
    boolean reinitLEDTriggered = false;
    uint lastLedUpdate = 10000;
    bool led_state = true;
    uint8_t fireflyEffectInUse;
    RgbColor startColor;
    RgbColor endColor;
    RgbColor currentColor;
    const uint16_t totalSteps = 100;
    const uint16_t transitionDurationMs = 300;
    uint16_t currentStep = 0;
    bool transitioning = false;
    uint32_t transitionStartTime = 0;

    /** Releases the current output. @return false if the parallel driver could not be stopped safely. */
    bool cleanLEDs();

    void initEsp32();

    void initEsp32Rgbw();

    void initEsp32DotStar();

    /** Selects DotStar, a parallel driver for validated segments, or single-strip output on fallback. */
    void initLeds();

    void initStandard();

    void initStandardRgbw();

    void initUart();

    void initUartRgbw();

    void initDma();

    void initDmaRgbw();

    void initDotStar();

    /** Submits the logical strip. @return false if the output is unavailable or submission failed. */
    bool ledShow() const;

    /** Returns true when the active strip can start a transfer without waiting for its predecessor. */
    bool canShow() const;

    /** @return Microseconds needed by the active one-wire output, including reset time. */
    uint32_t transferTimeUs() const;

    void setPixelColor(uint16_t index, uint8_t r, uint8_t g, uint8_t b) const;

    void setColorMode(int colorModeToUse);

    void setColorOrder(int colorOrderToUse);

    void setColorModeInit(uint8_t newColorMode);

    void setColorOrderInit(uint8_t newColorOrder);

    static void setColor(uint8_t inR, uint8_t inG, uint8_t inB);

    static void setColorNoSolid(uint8_t inR, uint8_t inG, uint8_t inB);

    static void setColorLoop(uint8_t inR, uint8_t inG, uint8_t inB);

    static void setNumLed(int numLedFromLuciferin);

    static void setWhiteTemp(int whiteTemp);

    void setLdr(boolean ldrEnabledToSet, boolean ldrTurnOffToSet, uint8_t ldrIntervalToSet, uint8_t minLdr);

    void setLdr(int maxLdr);

    void setPins(uint8_t relayPinParam, uint8_t sbPinParam, uint8_t ldrPinParam, bool relInv, uint8_t ledBuiltin);

    void flushSerial();

    static void manageBuiltInLed(uint8_t r, uint8_t g, uint8_t b);

    RgbColor getPixelColor(uint16_t index) const;

    void updateTransition();

};

#endif //GLOW_WORM_LUCIFERIN_LEDMANAGER_H
