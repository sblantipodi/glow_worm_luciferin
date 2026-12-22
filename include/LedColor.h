/*
  LedColor.h - Glow Worm Luciferin for Firefly Luciferin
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

#pragma once

#include <stdint.h>

/** Color operations shared by effects and strip outputs. No driver state is stored here. */
namespace LedColor {
  struct Rgb {
    uint8_t R, G, B;
  };

  struct Rgbw {
    uint8_t R, G, B, W;
  };

  static_assert(sizeof(Rgb) == 3, "RGB pixels must occupy three bytes");
  static_assert(sizeof(Rgbw) == 4, "RGBW pixels must occupy four bytes");

  /**
   * Converts the fully saturated HSL colors used by the rainbow effects.
   * @param hue position in one turn, from 0 to 1 inclusive
   * @param lightness HSL lightness from 0 to 0.5
   * @return RGB channels truncated to eight bits
   */
  Rgb rainbow(float hue, float lightness = 0.5f);

  /**
   * Interpolates the solid color transition.
   * @param start initial RGB color
   * @param end target RGB color
   * @param progress fraction of the transition from 0 to 1 inclusive
   * @return interpolated channels truncated to eight bits
   */
  Rgb blend(Rgb start, Rgb end, float progress);

  /**
   * Applies the RGB channel order selected in settings.
   * @param order saved order ID
   * @param r red channel
   * @param g green channel
   * @param b blue channel
   * @return ordered bytes, defaulting to RGB for unknown IDs
   */
  Rgb orderRgb(uint8_t order, uint8_t r, uint8_t g, uint8_t b);

  /**
   * Applies the RGBW channel order selected in settings.
   * @param order saved order ID
   * @param r red channel
   * @param g green channel
   * @param b blue channel
   * @param w white channel
   * @return ordered bytes, defaulting to RGBW for unknown IDs
   */
  Rgbw orderRgbw(uint8_t order, uint8_t r, uint8_t g, uint8_t b, uint8_t w);

  /**
   * Removes the stored white contribution when effects read an RGBW pixel.
   * @param color four bytes in buffer order
   * @return the first three channels minus the fourth, clamped at zero
   */
  Rgb toRgb(Rgbw color);

  /**
   * Writes exactly three bytes without reordering channels.
   * @param pixel writable RGB pixel in the editable buffer
   * @param color ordered channel values
   */
  inline void write(uint8_t *pixel, Rgb color) {
    pixel[0] = color.R;
    pixel[1] = color.G;
    pixel[2] = color.B;
  }

  /**
   * Writes exactly four bytes without reordering channels.
   * @param pixel writable RGBW pixel in the editable buffer
   * @param color ordered channel values
   */
  inline void write(uint8_t *pixel, Rgbw color) {
    pixel[0] = color.R;
    pixel[1] = color.G;
    pixel[2] = color.B;
    pixel[3] = color.W;
  }

  /**
   * Reads a stored RGB pixel for effects.
   * @param pixel address of three readable bytes
   * @return RGB values in buffer order
   */
  inline Rgb readRgb(const uint8_t *pixel) {
    return {pixel[0], pixel[1], pixel[2]};
  }

  /**
   * Reads a stored RGBW pixel for effects.
   * @param pixel address of four readable bytes
   * @return RGBW values in buffer order
   */
  inline Rgbw readRgbw(const uint8_t *pixel) {
    return {pixel[0], pixel[1], pixel[2], pixel[3]};
  }
}
