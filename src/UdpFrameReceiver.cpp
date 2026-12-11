/*
  UdpFrameReceiver.cpp - Glow Worm Luciferin for Firefly Luciferin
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
#include "UdpFrameReceiver.h"
#include <new>
#include <string.h>

namespace {
// Reject missing fields, narrowing overflows and partial tokens.
bool number(const char *&p, uint32_t limit, char delimiter, uint32_t &value) {
    if (*p < '0' || *p > '9') return false;
    value = 0;
    do {
        // All supported limits are at most 2^31, including -2147483648.
        if (value > INT32_MAX / 10u) return false;
        value = value * 10 + (*p++ - '0');
        if (value > limit) return false;
    } while (*p >= '0' && *p <= '9');
    if (*p != delimiter) return false;
    if (delimiter) ++p;
    return true;
}

bool readMap(const char *&p, uint32_t count, uint16_t &leaders, RleEntry *groups) {
    uint32_t entries, runs, size;
    if (!number(p, RLE_GRP_MAP_SIZE, ',', entries) || !entries) return false;
    uint32_t total = 0;
    leaders = 0;
    for (uint32_t i = 0; i < entries; ++i) {
        if (!number(p, 255, 'x', runs) || !runs ||
            !number(p, 255, ',', size) || !size) return false;
        total += runs * size;
        if (total > count) return false;
        if (groups) groups[i] = {uint8_t(runs), uint8_t(size)};
        leaders += runs;
    }
    return total == count;
}
}

void UdpFrameReceiver::reset() {
    if (assembling()) ++stats.incomplete;
    state = State::Idle;
}

bool UdpFrameReceiver::decode(const char *p, uint16_t port, Packet &out, bool pending) {
    const bool separate = strncmp(p, "DPsoftwareGRP,", 14) == 0;
    if (!separate && strncmp(p, "DPsoftware,", 11) != 0) return false;
    p += separate ? 14 : 11;
    if (!number(p, UINT16_MAX, ',', out.count) || !out.count) return false;

    uint32_t inlineMap = 0;
    const char *mapEnd = nullptr;
    if (separate) {
        const char *tail = strrchr(p, ',');
        if (!tail) return false;
        mapEnd = tail + 1;
        const char *id = mapEnd;
        if (!number(id, 255, '\0', out.id)) return false;
    } else if (!number(p, 255, ',', out.brightness) ||
               !number(p, 255, ',', out.chunks) || !out.chunks ||
               !number(p, 255, ',', out.chunk) || out.chunk >= out.chunks ||
               !number(p, 255, ',', out.id) ||
               !number(p, 1, ',', inlineMap)) return false;

    if (separate || (out.chunk == 0 && inlineMap)) {
        // Half-range comparison handles 255 -> 0. A new Firefly socket can
        // restart numbering, but only a valid frame start may switch ports.
        const uint8_t delta = out.id - sequence;
        if (state != State::Idle && port == sourcePort && (delta == 0 || delta >= 128)) return false;
        out.map = p;
        // Keep an active map intact until the replacement is fully validated.
        if (!readMap(p, out.count, out.leaders, assembling() ? nullptr : groups)) return false;
        if (separate) return p == mapEnd;
    } else {
        if (state != (out.chunk == 0 ? State::Map : State::Chunks) ||
            port != sourcePort || out.id != sequence || out.count != physical ||
            out.chunk != nextChunk) return false;
        out.leaders = leaders;
    }
    if (out.chunks != (out.leaders + UDP_CHUNK_SIZE - 1u) / UDP_CHUNK_SIZE) return false;
    out.colors = p;
    // Only overlapping frames need a dry run. The usual path parses colors once.
    if (out.map && (pending || assembling())) return readColors(out, false);
    return true;
}

bool UdpFrameReceiver::append(const Packet &packet, uint16_t port) {
    if (packet.colors && packet.count > capacity) {
        // Grow on strip length changes, never as compression fluctuates.
        Pixel *larger = new (std::nothrow) Pixel[packet.count];
        if (!larger) return false;
        buffer.reset(larger);
        capacity = packet.count;
    }
    if (packet.map) {
        if (assembling()) {
            const char *map = packet.map;
            // A validated start supersedes an unfinished frame. Re-read its
            // map only in this case to avoid a second 500-byte table.
            if (!readMap(map, packet.count, leaders, groups)) return false;
            ++stats.incomplete;
        }
        physical = packet.count;
        leaders = packet.leaders;
        group = 0;
        written = 0;
        remaining = groups[0].count;
    }
    if (packet.colors && !readColors(packet, true)) return false;
    sequence = packet.id;
    sourcePort = port;
    if (!packet.colors) {
        nextChunk = 0;
        state = State::Map;
    } else {
        if (!packet.chunk) level = packet.brightness;
        nextChunk = packet.chunk + 1;
        state = nextChunk == packet.chunks ? State::Complete : State::Chunks;
    }
    return true;
}

bool UdpFrameReceiver::readColors(const Packet &packet, bool write) {
    const char *p = packet.colors;
    const uint16_t left = packet.leaders - packet.chunk * UDP_CHUNK_SIZE;
    const uint16_t expected = left < UDP_CHUNK_SIZE ? left : UDP_CHUNK_SIZE;
    // Commit the cursor only after all colors arrive. A retry can safely
    // overwrite a truncated chunk, without disturbing any earlier chunks.
    uint16_t index = written;
    uint8_t entry = group, runs = remaining;
    for (uint16_t i = 0; i < expected; ++i) {
        const bool negative = *p == '-';
        if (negative) ++p;
        uint32_t value;
        if (!number(p, negative ? 0x80000000u : 0x7fffffffu, i + 1 == expected ? '\0' : ',', value)) return false;
        if (!write) continue;
        if (negative) value = 0u - value;
        const Pixel pixel = {uint8_t(value >> 16), uint8_t(value >> 8), uint8_t(value)};
        // Positive counts and sizes, and the exact total, were checked by readMap.
        if (!runs) runs = groups[++entry].count;
        --runs;
        for (uint8_t j = 0; j < groups[entry].size; ++j) {
            buffer[index++] = pixel;
        }
    }
    if (write) {
        if (packet.chunk + 1 == packet.chunks && index != physical) return false;
        written = index;
        group = entry;
        remaining = runs;
    }
    return true;
}
