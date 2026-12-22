/*
  LedColor.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "LedColor.h"

namespace LedColor {
namespace {
constexpr float thirdTurn = 1.0f / 3.0f;
constexpr float sixthTurn = 1.0f / 6.0f;

/**
 * Evaluates one channel of a fully saturated HSL color, wrapping the phase once.
 * @param phase hue adjusted by the channel offset in turns
 * @param peak maximum channel level from 0 to 1
 * @return channel intensity truncated after scaling to the LED range
 */
uint8_t rainbowChannel(float phase, float peak) {
  if (phase < 0.0f) phase += 1.0f;
  if (phase > 1.0f) phase -= 1.0f;

  float intensity = peak;
  if (phase < sixthTurn) {
    intensity *= 6.0f * phase;
  } else if (phase >= 0.5f) {
    if (phase >= 2.0f * thirdTurn) return 0;
    intensity *= (2.0f * thirdTurn - phase) * 6.0f;
  }
  return static_cast<uint8_t>(intensity * UINT8_MAX);
}
}

Rgb rainbow(float hue, float lightness) {
  // At full saturation and lightness up to 0.5, the minimum channel is zero.
  const float peak = 2.0f * lightness;
  return {rainbowChannel(hue + thirdTurn, peak), rainbowChannel(hue, peak), rainbowChannel(hue - thirdTurn, peak)};
}

Rgb blend(Rgb start, Rgb end, float progress) {
  return {
    static_cast<uint8_t>(start.R + (end.R - start.R) * progress),
    static_cast<uint8_t>(start.G + (end.G - start.G) * progress),
    static_cast<uint8_t>(start.B + (end.B - start.B) * progress)
  };
}

Rgb toRgb(Rgbw color) {
  return {
    static_cast<uint8_t>(color.R > color.W ? color.R - color.W : 0),
    static_cast<uint8_t>(color.G > color.W ? color.G - color.W : 0),
    static_cast<uint8_t>(color.B > color.W ? color.B - color.W : 0)
  };
}

Rgb orderRgb(uint8_t order, uint8_t r, uint8_t g, uint8_t b) {
  switch (order) {
    case 1: return {g, r, b};
    case 2: return {r, g, b};
    case 3: return {b, g, r};
    case 4: return {b, r, g};
    case 5: return {r, b, g};
    case 6: return {g, b, r};
    default: return {r, g, b};
  }
}

Rgbw orderRgbw(uint8_t order, uint8_t r, uint8_t g, uint8_t b, uint8_t w) {
  switch (order) {
    case 1: return {g, r, b, w};
    case 2: return {r, g, b, w};
    case 3: return {b, g, r, w};
    case 4: return {b, r, g, w};
    case 5: return {r, b, g, w};
    case 6: return {g, b, r, w};
    case 7: return {g, r, w, b};
    case 8: return {g, w, b, r};
    case 9: return {w, r, b, g};
    case 10: return {r, g, w, b};
    case 11: return {r, w, b, g};
    case 12: return {w, g, b, r};
    case 13: return {b, g, w, r};
    case 14: return {b, w, r, g};
    case 15: return {w, g, r, b};
    case 16: return {b, r, w, g};
    case 17: return {b, w, g, r};
    case 18: return {w, r, g, b};
    case 19: return {r, b, w, g};
    case 20: return {r, w, g, b};
    case 21: return {w, b, g, r};
    case 22: return {g, b, w, r};
    case 23: return {g, w, r, b};
    case 24: return {w, b, r, g};
    default: return {r, g, b, w};
  }
}

} // namespace LedColor
