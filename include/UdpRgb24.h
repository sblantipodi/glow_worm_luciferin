/*
  UdpRgb24.h - Glow Worm Luciferin for Firefly Luciferin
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

#include <stddef.h>
#include <stdint.h>

/**
 * GlowStream v1 over UDP. Keep the wire format in sync with UdpRgb24.java.
 * Bytes 0..3 are 'D', 'P', 'S', 0x01. Bytes 4..5 hold the frame sequence
 * and brightness. Bytes 6..7 hold the physical LED count in network order.
 * Bytes 8..9 hold the chunk count and zero-based chunk index. The remaining
 * bytes are RGB triples in strip order, without padding or a terminator.
 */
namespace UdpRgb24 {
constexpr size_t headerSize = 10;
constexpr uint16_t ledsPerChunk = 480;
constexpr size_t maxPacketSize = headerSize + 3u * ledsPerChunk;

/** Validated view of a single datagram. The caller owns the RGB storage. */
struct Chunk {
    uint8_t sequence;    ///< Shared by all chunks of a frame, wraps from 255 to 0.
    uint8_t brightness;  ///< Global brightness before any local sensor override.
    uint16_t ledCount;   ///< Total physical LED count of this frame.
    uint8_t chunkCount;  ///< Number of datagrams required for a complete frame.
    uint8_t index;       ///< Zero-based position within the frame.
    uint16_t firstLed;   ///< Zero-based destination offset in physical LEDs.
    uint16_t pixelCount; ///< Number of RGB triples in this datagram.
    const uint8_t *rgb;  ///< First red byte, valid until the input buffer is reused.
};

/**
 * Checks the header and exact payload length without allocating or copying pixels.
 * Only the last chunk may contain fewer than 480 LEDs.
 * @param data start of the UDP datagram, or nullptr if unavailable
 * @param length number of bytes received, including the header
 * @param out receives a view into data on success and stays unchanged on failure
 * @return true for a complete v1 datagram with consistent counts and index,
 *         false for missing, unsupported, malformed, truncated or padded data
 */
inline bool decode(const uint8_t *data, size_t length, Chunk &out) {
    if (!data || length < headerSize || length > maxPacketSize) return false;
    if (data[0] != 'D' || data[1] != 'P' || data[2] != 'S' || data[3] != 1) return false;

    const uint16_t total = (uint16_t(data[6]) << 8) | data[7];
    const uint8_t chunks = data[8], index = data[9];
    if (!total || chunks != (total + ledsPerChunk - 1u) / ledsPerChunk || index >= chunks) return false;

    const uint16_t first = index * ledsPerChunk;
    const uint16_t pixels = index + 1 == chunks ? total - first : ledsPerChunk;
    if (length != headerSize + 3u * pixels) return false;
    out = {data[4], data[5], total, chunks, index, first, pixels, data + headerSize};
    return true;
}
} // namespace UdpRgb24
