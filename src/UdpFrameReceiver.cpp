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
// Read a bounded decimal field and advance past its delimiter if present.
// A NUL delimiter requires the field to end the datagram.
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

// Validate the map against the physical LED count and count its RGB leaders.
// A null groups pointer leaves the active map untouched during validation.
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

/**
 * Abandons an unfinished frame once, retaining its sequence watermark and
 * source history. Late chunks and a replay of the same map stay ineligible.
 * @param now local read or poll time in milliseconds, modulo 2^32
 */
void UdpFrameReceiver::expireAssembly(uint32_t now) {
    if (!assembling() || now - frameStart < maxFrameAgeMs) return;
    state = State::Expired;
    ++stats.incomplete;
    ++stats.expired;
}

void UdpFrameReceiver::reset() {
    if (assembling()) ++stats.incomplete;
    state = State::Idle;
    // Allow port reuse after inactivity. Keep the last owner so a reconnect
    // after a quiet period can still retire the socket it replaces.
    if (sourceCount > 1) sourceCount = 1;
}

// Skip the current port. The remaining entries hold the most recently displaced ports.
bool UdpFrameReceiver::retiredSource(uint16_t port) const {
    for (uint8_t i = 1; i < sourceCount; ++i) {
        if (sourcePorts[i] == port) return true;
    }
    return false;
}

// Move an accepted new source to the front, evicting the oldest port when full.
void UdpFrameReceiver::rememberSource(uint16_t port) {
    if (sourceCount < sourceHistorySize) ++sourceCount;
    for (uint8_t i = sourceCount - 1; i > 0; --i) sourcePorts[i] = sourcePorts[i - 1];
    sourcePorts[0] = port;
}

/**
 * Validates a frame start or an unseen chunk of the active frame. A start
 * that could overwrite live pixels must also pass a color check up front.
 * @param p NUL-terminated datagram
 * @param port sender's UDP port
 * @param out zero-initialized header with pointers into the datagram on success
 * @param pending whether a complete frame still needs its pixels for display
 * @return true if the packet is eligible for assembly
 */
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
        if (state != State::Idle && port == sourcePorts[0] && (delta == 0 || delta >= 128)) return false;
        out.map = p;
        // Keep an active map intact until the replacement is fully validated.
        if (!readMap(p, out.count, out.leaders, assembling() ? nullptr : groups)) return false;
        if (separate) return p == mapEnd;
    } else {
        // Only a validated map can start or replace an assembly. Chunks
        // arriving before it cannot be placed safely and are never queued.
        if (!assembling() || port != sourcePorts[0] || out.id != sequence ||
            out.count != physical || seenChunks[out.chunk]) return false;
        out.leaders = leaders;
    }
    if (out.chunks != (out.leaders + UDP_CHUNK_SIZE - 1u) / UDP_CHUNK_SIZE) return false;
    out.colors = p;
    // Only overlapping frames need a dry run. The usual path parses colors once.
    if (out.map && (pending || assembling())) return readColors(out, false);
    return true;
}

/**
 * Starts a new assembly on a map and records each successfully expanded
 * chunk exactly once. A missing chunk never delays a newer valid start.
 * @param packet header validated by decode
 * @return true if the map or colors were accepted
 */
bool UdpFrameReceiver::append(const Packet &packet) {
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
        seenChunks.reset();
        receivedChunks = 0;
        cursorChunk = 0;
        group = 0;
        written = 0;
        remaining = groups[0].count;
    }
    if (packet.colors && !readColors(packet, true)) return false;
    sequence = packet.id;
    if (!packet.colors) {
        state = State::Map;
    } else {
        if (!packet.chunk) level = packet.brightness;
        // Only count distinct, fully decoded chunks. The last one by index
        // may have arrived while earlier portions of the strip were missing.
        seenChunks[packet.chunk] = true;
        ++receivedChunks;
        state = receivedChunks == packet.chunks ? State::Complete : State::Chunks;
    }
    return true;
}

/**
 * Validates one chunk and optionally expands its colors into the frame buffer.
 * Ordered chunks reuse the RLE cursor. For a gap or a late arrival, locate
 * the first leader by skipping whole runs in the validated map. A failed
 * decode leaves the chunk eligible for a full retry until the original deadline.
 * @param packet validated header with the exact leader and chunk counts
 * @param write false for a dry run before replacing another frame
 * @return true if the datagram contains exactly the expected colors
 */
bool UdpFrameReceiver::readColors(const Packet &packet, bool write) {
    const char *p = packet.colors;
    const uint16_t first = packet.chunk * UDP_CHUNK_SIZE;
    const uint16_t left = packet.leaders - first;
    const uint16_t expected = left < UDP_CHUNK_SIZE ? left : UDP_CHUNK_SIZE;
    // Commit the cursor only after all colors arrive. A retry can safely
    // overwrite a truncated chunk, without disturbing any earlier chunks.
    uint16_t index = written;
    uint8_t entry = group, runs = remaining;
    if (write && packet.chunk != cursorChunk) {
        uint16_t skip = first;
        index = 0;
        entry = 0;
        // first < leaders, so the target lies within the validated map.
        while (skip >= groups[entry].count) {
            index += groups[entry].count * groups[entry].size;
            skip -= groups[entry].count;
            ++entry;
        }
        index += skip * groups[entry].size;
        runs = groups[entry].count - skip;
    }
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
        cursorChunk = packet.chunk + 1;
        written = index;
        group = entry;
        remaining = runs;
    }
    return true;
}
