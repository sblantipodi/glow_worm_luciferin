/*
  Led color regression tests. Run on the host from the project root with
  c++ -std=c++17 -Iinclude src/LedColor.cpp test/led_color.cpp -o led_color_test
*/

#include "LedColor.h"
#include <cassert>
#include <cstring>

namespace {
// FNV-1a fingerprints of the RGB streams produced by the CORE3 fork at 711f64c.
constexpr uint32_t offsetBasis = 2166136261u;
constexpr uint32_t prime = 16777619u;
constexpr uint32_t rainbowReference = 0xb4d146b1u;
constexpr uint32_t solidReference = 0x9b7e3ad6u;
constexpr uint32_t transitionReference = 0x5046f5c8u;

/**
 * Includes each channel in display order, so changes in rounding affect the result.
 * @param hash fingerprint of the preceding pixels
 * @param color next RGB color
 * @return fingerprint including the new color
 */
uint32_t append(uint32_t hash, LedColor::Rgb color) {
  hash = (hash ^ color.R) * prime;
  hash = (hash ^ color.G) * prime;
  return (hash ^ color.B) * prime;
}

/** Checks both HSL lightness levels and rising and falling channels across a full transition. */
void checkEffects() {
  uint32_t rainbow = offsetBasis;
  uint32_t solid = offsetBasis;
  uint32_t transition = offsetBasis;
  for (int i = 0; i < 256; ++i) {
    rainbow = append(rainbow, LedColor::rainbow(i / 255.0f));
  }
  for (int i = 0; i < 360; ++i) {
    solid = append(solid, LedColor::rainbow(i / 360.0f, 0.25f));
  }
  for (int i = 0; i < 100; ++i) {
    transition = append(transition, LedColor::blend({255, 0, 83}, {0, 255, 42}, i / 99.0f));
  }
  assert(rainbow == rainbowReference);
  assert(solid == solidReference);
  assert(transition == transitionReference);
}

/** Verifies the saved color order IDs, byte layout, readback and adjacent pixel boundaries. */
void checkPixels() {
  constexpr char orders[][5] = {
    "RGBW", // fallback
    "GRBW", "RGBW", "BGRW", "BRGW", "RBGW", "GBRW",
    "GRWB", "GWBR", "WRBG", "RGWB", "RWBG", "WGBR",
    "BGWR", "BWRG", "WGRB", "BRWG", "BWGR", "WRGB",
    "RBWG", "RWGB", "WBGR", "GBWR", "GWRB", "WBRG"
  };
  constexpr uint8_t guard = 0xa5;
  for (uint8_t order = 0; order <= 24; ++order) {
    uint8_t buffer[] = {guard, 0, 0, 0, guard, guard};
    uint8_t *pixel = buffer + 1;
    if (order <= 6) {
      LedColor::write(pixel, LedColor::orderRgb(order, 'R', 'G', 'B'));
      assert(std::memcmp(pixel, orders[order], 3) == 0);
      assert(buffer[0] == guard && buffer[4] == guard);
      const auto rgb = LedColor::readRgb(pixel);
      assert(rgb.R == pixel[0] && rgb.G == pixel[1] && rgb.B == pixel[2]);
    }
    LedColor::write(pixel, LedColor::orderRgbw(order, 'R', 'G', 'B', 'W'));
    assert(std::memcmp(pixel, orders[order], 4) == 0);
    assert(buffer[0] == guard && buffer[5] == guard);
    const auto rgbw = LedColor::readRgbw(pixel);
    assert(rgbw.R == pixel[0] && rgbw.G == pixel[1] && rgbw.B == pixel[2] && rgbw.W == pixel[3]);
  }
  const auto rgb = LedColor::toRgb({0, 128, 255, 128});
  assert(rgb.R == 0 && rgb.G == 0 && rgb.B == 127);
}
}

/**
 * Runs the host regression checks with assertions enabled.
 * @return zero on success, aborts on a mismatch
 */
int main() {
  checkEffects();
  checkPixels();
  return 0;
}
