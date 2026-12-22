/*
  EffectsManager.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "EffectsManager.h"
#include <new>

/**
 * Advances the heat simulation and displays one frame. Skips empty strips and
 * retries on the next call if the heat buffer cannot be allocated.
 * @param cooling heat loss factor
 * @param sparking ignition threshold on the 0–255 scale
 * @param speedDelay delay in milliseconds after displaying a frame
 */
void EffectsManager::fire(int cooling, int sparking, int speedDelay) {
  constexpr int sparkCells = 7;
  const int count = ledManager.dynamicLedNum;
  if (heatSize != count) freeFireBuffer();
  if (!count) return;
  if (!heat) {
    heat = new (std::nothrow) byte[count]();
    if (!heat) return;
    heatSize = count;
  }

  // Cool down every cell a little
  for (int i = 0; i < count; i++) {
    const int cooldown = random(0, ((cooling * 10) / count) + 2);
    heat[i] = (cooldown > heat[i]) ? 0 : heat[i] - cooldown;
  }
  // Heat from each cell drifts 'up' and diffuses a little
  for (int k = count - 1; k >= 3; k--) {
    heat[k] = (heat[k - 1] + heat[k - 2] + heat[k - 3]) / 3;
  }
  // Randomly ignite new 'sparks' near the bottom
  if (random(255) < sparking) {
    const int y = random(count < sparkCells ? count : sparkCells);
    heat[y] = heat[y] + random(160, 255);
  }
  // Convert heat to LED colors
  for (int j = 0; j < count; j++) {
    byte t192 = (byte) round((heat[j] / 255.0) * 191);
    byte heatramp = t192 & 0x3F;
    heatramp <<= 2;
    if (t192 > 0x80) {
      ledManager.setPixelColor(j, 255, 255, heatramp);
    } else if (t192 > 0x40) {
      ledManager.setPixelColor(j, 255, heatramp, 0);
    } else {
      ledManager.setPixelColor(j, heatramp, 0, 0);
    }
  }
  ledManager.ledShow();
  delay(speedDelay);
}

void EffectsManager::freeFireBuffer() {
  if (heat != nullptr) {
    delete[] heat;
    heat = nullptr;
    heatSize = 0;
  }
}

void EffectsManager::randomColors() {
  unsigned long curMill = millis();
  if (curMill - preMill >= 150) {
    preMill = curMill;
    for (int i = 0; i < ledManager.dynamicLedNum; i++) {
      ledManager.setPixelColor(i, (brightness * random(0, 255)), (brightness * random(0, 255)),
                               (brightness * random(0, 255)));
    }
    ledManager.ledShow();
  }
}

/** Displays successive fully saturated hues and advances the starting hue. */
void EffectsManager::rainbowColors() {
  unsigned long curMill = millis();
  if (curMill - preMill >= 20) {
    preMill = curMill;
    for (uint16_t i = 0; i < ledManager.dynamicLedNum; i++) {
      const auto c = LedColor::rainbow(hue / 255.0f);
      ledManager.setPixelColor(i, c.R, c.G, c.B);
    }
    ledManager.ledShow();
    hue++;
  }
}

void EffectsManager::meteor() {
  unsigned long curMill = millis();
  if (curMill - preMill >= 10) {
    previousMillis = curMill;
    ledManager.setPixelColor(position, ledManager.red, ledManager.green, ledManager.blue);
    ledManager.setPixelColor(ledManager.dynamicLedNum - 1, 0,0,0);
    if (position > 0) { ledManager.setPixelColor(position - 1, 0,0,0); }
    ledManager.ledShow();
    position = (position + 1) % ledManager.dynamicLedNum;
  }
}

/** Fills the strip with a random color when the waterfall interval expires. */
void EffectsManager::colorWaterfall() {
  unsigned long curMill = millis();
  if (curMill - preMill >= 400) {
    preMill = curMill;
    const uint8_t r = random(0, 255);
    const uint8_t g = random(0, 255);
    const uint8_t b = random(0, 255);
    for (uint16_t i = 0; i < ledManager.dynamicLedNum; i++) {
      ledManager.setPixelColor(i, r, g, b);
    }
    ledManager.ledShow();
    delay(20);
  }
}

void EffectsManager::randomMarquee() {
  unsigned long curMill = millis();
  if (curMill - preMill >= 150) {
    preMill = curMill;
    for (int i = 0; i < ledManager.dynamicLedNum; i++) {
      if (i % 3 == currentPixel % 3) {
        ledManager.setPixelColor(i, random(0, 255), random(0, 255), random(0, 255));
      } else {
        ledManager.setPixelColor(i, 0,0,0);
      }
    }
    ledManager.ledShow();
    currentPixel++;
  }
}

/** Lights every third pixel with its rainbow hue and advances the marquee. */
void EffectsManager::rainbowMarquee() {
  unsigned long curMill = millis();
  if (curMill - preMill >= 150) {
    preMill = curMill;
    for (int i = 0; i < ledManager.dynamicLedNum; i++) {
      if (i % 3 == currentPixel % 3) {
        float h = (i * 256.0f / ledManager.dynamicLedNum + hue) / 256.0f;
        h -= floorf(h);
        const auto c = LedColor::rainbow(h);
        ledManager.setPixelColor(i, c.R, c.G, c.B);
      } else {
        ledManager.setPixelColor(i, 0, 0, 0);
      }
    }
    hue++;
    ledManager.ledShow();
    currentPixel++;
  }
}


/** Draws one full rainbow along the strip and advances its hue at the effect interval. */
void EffectsManager::pulsing_rainbow() {
  unsigned long curMill = millis();
  if (curMill - preMill >= 20) {
    preMill = curMill;
    for (uint16_t i = 0; i < ledManager.dynamicLedNum; i++) {
      float h = (hue + (i * 256.0f / ledManager.dynamicLedNum)) / 256.0f;
      h = fmodf(h, 1.0f);
      const auto c = LedColor::rainbow(h);
      ledManager.setPixelColor(i, c.R, c.G, c.B);
    }
    ledManager.ledShow();
    hue++;
  }
}

/** Displays successive hues on the strip at the slower Christmas effect interval. */
void EffectsManager::christmas() {
  unsigned long curMill = millis();
  if (curMill - preMill >= 300) {
    preMill = curMill;
    for (uint16_t i = 0; i < ledManager.dynamicLedNum; i++) {
      const auto c = LedColor::rainbow(hue / 255.0f);
      ledManager.setPixelColor(i, c.R, c.G, c.B);
      hue++;
    }
    ledManager.ledShow();
  }
}

/** Lights one random pixel, then dims the current editable colors before displaying the frame. */
void EffectsManager::twinkleRandom() {
  unsigned long curMill = millis();
  if (curMill - preMill >= 200) {
    preMill = curMill;
    int pixelIndex = random(ledManager.dynamicLedNum);
    ledManager.setPixelColor(pixelIndex, random(256), random(256), random(256));
    for (uint16_t i = 0; i < ledManager.dynamicLedNum; i++) {
      const auto c = ledManager.getPixelColor(i);
      ledManager.setPixelColor(i, c.R / 1.05, c.G / 1.05, c.B / 1.05);
    }
    ledManager.ledShow();
  }
}

byte * WheelByte(byte WheelPos) {
  static byte c[3];
  if(WheelPos < 85) {
    c[0]=WheelPos * 3;
    c[1]=255 - WheelPos * 3;
    c[2]=0;
  } else if(WheelPos < 170) {
    WheelPos -= 85;
    c[0]=255 - WheelPos * 3;
    c[1]=0;
    c[2]=WheelPos * 3;
  } else {
    WheelPos -= 170;
    c[0]=0;
    c[1]=WheelPos * 3;
    c[2]=255 - WheelPos * 3;
  }
  return c;
}

LedColor::Rgb EffectsManager::Wheel(uint8_t WheelPos) {
  constexpr uint8_t sector = 85;
  const uint8_t position = WheelPos == 0 ? 0 : UINT8_MAX - WheelPos;
  const uint8_t rising = (position % sector) * 3;
  const uint8_t falling = UINT8_MAX - rising;
  if (position < sector) return {falling, 0, rising};
  if (position < 2 * sector) return {0, rising, falling};
  return {rising, falling, 0};
}

void EffectsManager::colorWipe(byte rw, byte gw, byte bw) {
  if (iWipe < ledManager.dynamicLedNum) {
    if (millis() - lastAnim >= 15) {
      lastAnim = millis();
      ledManager.setPixelColor(iWipe, rw, gw, bw);
      ledManager.ledShow();
      iWipe++;
    }
  } else {
    color = Wheel(random(0, 255));
    iWipe = 0;
  }
}

/**
 * Theater chase rainbow effect

 */
void EffectsManager::theaterChaseRainbow() {
  colorWipe(color.R, color.G, color.B);
}

/**
 * Mixed Rainbow effect

 */
void EffectsManager::mixedRainbow() {
  unsigned long curMill = millis();
  if (curMill - preMill >= 500) {
    preMill = curMill;
    byte *c;
    if (mixed == 3) {
      jMixed++;
    }
    if (jMixed < 256) {     // cycle all 256 colors in the wheel
      if (mixed < 3) {
        if (millis() - lastAnim >= 20) {
          lastAnim = millis();
          for (int z = 0; z < ledManager.dynamicLedNum; z = z + 3) {
            c = WheelByte((z + jMixed) % 255);
            ledManager.setPixelColor(z + mixed, *c, *(c + 1), *(c + 2));    //turn every third pixel on
          }
          ledManager.ledShow();
          for (int k = 0; k < ledManager.dynamicLedNum; k = k + 3) {
            ledManager.setPixelColor(k + mixed, 0, 0, 0);        //turn every third pixel off
          }
          mixed++;
        }
      } else {
        mixed = 0;
      }
    } else {
      jMixed = 0;
    }
  }
}

void EffectsManager::setAll(byte red, byte green, byte blue) {
  for (int i = 0; i < ledManager.dynamicLedNum; i++) {
    ledManager.setPixelColor(i, red, green, blue);
  }
  ledManager.ledShow();
}

void EffectsManager::FadeInOut(byte red, byte green, byte blue) {
  float r, g, b;
  if (stepFadeIn && kFade == 255) {
    stepFadeIn = false;
  }
  if (!stepFadeIn && kFade <= 0) {
    stepFadeIn = true;
    color = Wheel(random(0, 255));
  }
  if (kFade < 256 && stepFadeIn) {
    r = (kFade / 256.0) * red;
    g = (kFade / 256.0) * green;
    b = (kFade / 256.0) * blue;
    setAll(r, g, b);
    kFade = kFade + 1;
  } else if (kFade >= 0 && !stepFadeIn) {
    r = (kFade / 256.0) * red;
    g = (kFade / 256.0) * green;
    b = (kFade / 256.0) * blue;
    setAll(r, g, b);
    kFade = kFade - 2;
  }
}

/**
 * BPM effect
 */
void EffectsManager::bpm() {

  FadeInOut(color.R, color.G, color.B);
}

/**
 * Rainbow effect
 */
void EffectsManager::rainbow(boolean slowdown) {
  unsigned long curMill = millis();
  int raindelay = slowdown ? 100 : 0;
  if (curMill - preMill >= raindelay) {
    preMill = curMill;
    if (jT < 256 * 5) { // 5 cycles of all colors on wheel
      if (millis() - lastAnim >= 2) {
        lastAnim = millis();
        for (iT = 0; iT < ledManager.dynamicLedNum; iT++) {
          cT = WheelByte(((iT * 256 / ledManager.dynamicLedNum) + jT) & 255);
          ledManager.setPixelColor(iT, *cT, *(cT + 1), *(cT + 2));
        }
        ledManager.ledShow();
        jT++;
      }
    } else {
      jT = 0;
    }
  }
}

/**
 * Displays one uniform hue per frame and wraps after ten turns of the color wheel.
 */
void EffectsManager::solidRainbow() {
  if (xSolidRainbow <= 9) { //9 cycles of rainbow color
    if (ySolidRainbow < 360) {
      if (millis() - lastAnim >= 100) {
        lastAnim = millis();
        const auto rgb = LedColor::rainbow(ySolidRainbow / 360.0f, 0.25f);
        for (int i = 0; i < ledManager.dynamicLedNum; i++) {
          ledManager.setPixelColor(i, rgb.R, rgb.G, rgb.B);
        }
        ledManager.ledShow();
        ySolidRainbow++;
        // count one full cycle only when the hue wraps around
        if (ySolidRainbow >= 360) {
          ySolidRainbow = 0;
          xSolidRainbow++;
        }
      }
    }
  } else {
    xSolidRainbow = 0;
  }
}
