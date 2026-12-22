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

#include "LedColor.h"
#include "Globals.h"

constexpr const char *LED_NUM_PARAM = "lednum";
constexpr const char *LED_NUM_FILENAME = "led_number.json";
constexpr const char *WHITE_TEMP_PARAM = "whitetemp";
constexpr const char *WHITE_TEMP_FILENAME = "whitetemp.json";
constexpr uint8_t WHITE_TEMP_CORRECTION_DISABLE = 65;
constexpr uint8_t DOTSTAR_MODE = 5;

class LedManager {

public:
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
    LedColor::Rgb startColor{};
    LedColor::Rgb endColor{};
    LedColor::Rgb currentColor{};
    const uint16_t totalSteps = 100;
    const uint16_t transitionDurationMs = 300;
    uint16_t currentStep = 0;
    bool transitioning = false;
    uint32_t transitionStartTime = 0;

    /** Releases the current output. @return false if a driver could not be stopped safely. */
    bool cleanLEDs();

    /**
     * Selects DotStar, parallel or single-strip ESP32 output, or the ESP8266 driver
     * for the configured GPIO. Stops if the previous output cannot be released safely.
     */
    void initLeds();

    /**
     * Applies pending stream pin or length changes and retries an unavailable
     * output at a bounded rate. Only a new length is saved to LittleFS.
     * @param count physical LED count after any group expansion
     */
    void prepareStream(uint16_t count);

    /** Replaces the active strip with a black DotStar frame, logging GPIO or allocation failures. */
    void initDotStar();

    /** Submits the logical strip. @return false if the output is unavailable or submission failed. */
    bool ledShow() const;

    /** Returns true when the active strip can start a transfer without waiting for its predecessor. */
    bool canShow() const;

    /** @return UDP transfer budget in microseconds, including the reset allowance. */
    uint32_t transferTimeUs() const;

    /**
     * Corrects and orders a pixel in the editable frame. Ignores unavailable pixels.
     * @param index zero-based LED index across all segments
     * @param r uncorrected red channel
     * @param g uncorrected green channel
     * @param b uncorrected blue channel
     */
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

    /**
     * Updates the separate status LED unless disabled or shared with a strip pin.
     * @param r raw red byte
     * @param g raw green byte
     * @param b raw blue byte
     */
    static void manageBuiltInLed(uint8_t r, uint8_t g, uint8_t b);

    /**
     * Reads the editable pixel for effects, even while the previous frame is in flight.
     * @param index zero-based LED index across all segments
     * @return the stored color converted to RGB, or black for an unavailable pixel
     */
    LedColor::Rgb getPixelColor(uint16_t index) const;

    void updateTransition();

};

#endif //GLOW_WORM_LUCIFERIN_LEDMANAGER_H
