/*
  UdpFrameReceiver.h - Glow Worm Luciferin for Firefly Luciferin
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
#include <memory>

// Keep these wire limits in sync with Firefly's Constants.java.
constexpr uint8_t UDP_CHUNK_SIZE = 140;
constexpr uint16_t UDP_MAX_BUFFER_SIZE = UDP_CHUNK_SIZE * 10 + 51;
constexpr uint8_t RLE_GRP_MAP_SIZE = 250;
constexpr uint8_t UDP_MAX_PACKETS_PER_LOOP = 12;

struct RleEntry {
    uint8_t count;
    uint8_t size;
};

class UdpFrameReceiver {
public:
    struct Pixel {
        uint8_t r, g, b;
    };

    struct Stats {
        uint32_t packets = 0;
        uint32_t received = 0;
        uint32_t shown = 0;
        uint32_t dropped = 0;
        uint32_t incomplete = 0;
        uint32_t rejectedPackets = 0;
        uint32_t limitHits = 0;
    } stats;

    // The strip retains one complete frame. Only this receiver touches the
    // assembly buffer, which may still be incomplete when a batch ends.
    template<class Read, class Prepare, class Show>
    void drain(Read read, Prepare prepare, Show show) {
        uint8_t completed = 0;
        bool pending = false;
        for (uint8_t i = 0; i < UDP_MAX_PACKETS_PER_LOOP; ++i) {
            uint16_t port;
            uint32_t now;
            const char *packet = read(port, now);
            if (!packet) break;
            if (i + 1 == UDP_MAX_PACKETS_PER_LOOP) ++stats.limitHits;
            ++stats.packets;
            // A rejected packet must not displace either ready frame or
            // break an in-progress frame from the current socket.
            if (now - lastAccepted >= 250) reset();
            Packet decoded{};
            if (!decode(packet, port, decoded, pending)) {
                ++stats.rejectedPackets;
                continue;
            }
            if (pending) {
                prepare(*this);
                pending = false;
            }
            if (!append(decoded, port)) {
                ++stats.rejectedPackets;
                continue;
            }
            lastAccepted = now;
            if (state == State::Complete) {
                ++completed;
                ++stats.received;
                pending = true;
            }
        }
        if (!completed) return;
        // Preserve a pair arriving together. With a backlog, prefer the last
        // complete frame even when the packet budget ends mid-frame.
        const bool pair = completed == 2 && pending;
        if (pair) show();
        if (pending) prepare(*this);
        show();
        stats.shown += pair ? 2 : 1;
        stats.dropped += completed - (pair ? 2 : 1);
    }

    void reset();
    const Pixel *pixels() const { return buffer.get(); }
    uint16_t ledCount() const { return physical; }
    uint8_t brightness() const { return level; }

private:
    enum class State { Idle, Map, Chunks, Complete };
    State state = State::Idle;
    uint32_t lastAccepted = 0;
    uint16_t sourcePort = 0;
    uint8_t sequence = 0, nextChunk = 0, level = 0;
    uint16_t physical = 0, leaders = 0, written = 0;
    RleEntry groups[RLE_GRP_MAP_SIZE];
    uint8_t group = 0, remaining = 0;
    std::unique_ptr<Pixel[]> buffer;
    uint16_t capacity = 0;

    struct Packet {
        const char *map;
        const char *colors;
        uint32_t count, id, brightness, chunks, chunk;
        uint16_t leaders;
    };

    bool assembling() const { return state == State::Map || state == State::Chunks; }
    bool decode(const char *packet, uint16_t port, Packet &out, bool pending);
    bool append(const Packet &packet, uint16_t port);
    bool readColors(const Packet &packet, bool write);
};
