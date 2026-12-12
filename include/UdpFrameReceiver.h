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
#include <bitset>
#include <memory>

// Keep these wire limits in sync with Firefly's Constants.java.
constexpr uint8_t UDP_CHUNK_SIZE = 140;
constexpr uint16_t UDP_MAX_BUFFER_SIZE = UDP_CHUNK_SIZE * 10 + 51;
constexpr uint8_t RLE_GRP_MAP_SIZE = 250;
constexpr uint8_t UDP_MAX_PACKETS_PER_LOOP = 12;

/** Consecutive groups of the same size, with one transmitted RGB color per group. */
struct RleEntry {
    uint8_t count;
    uint8_t size;
};

/**
 * Reassembles one Firefly UDP frame at a time. A separate map or inline
 * chunk zero starts the frame. Later chunks can arrive in any order and
 * expand directly into their own pixels. Sequence numbers are compared
 * within the current source port.
 */
class UdpFrameReceiver {
public:
    /** Maximum local age, about two 500-pixel RGBW transfers. No waiting is introduced. */
    static constexpr uint32_t maxFrameAgeMs = 40;
    /** One 100 Hz period for the older frame of a pair, including its strip transfer. */
    static constexpr uint32_t pairBudgetMs = 10;

    struct Pixel {
        uint8_t r, g, b;
    };

    struct Stats {
        uint32_t packets = 0;         ///< Datagram reads passed to the receiver.
        uint32_t received = 0;        ///< Complete frames assembled.
        uint32_t shown = 0;           ///< Frames passed to the display callback.
        uint32_t dropped = 0;         ///< Complete frames skipped before display.
        uint32_t incomplete = 0;      ///< Unfinished frames superseded, expired or reset.
        uint32_t expired = 0;         ///< Deadline misses already counted in incomplete or dropped.
        uint32_t rejectedPackets = 0; ///< Datagrams rejected during validation or assembly.
        uint32_t limitHits = 0;       ///< Batches that reached the packet budget.
    } stats;

    /**
     * Processes a bounded batch without waiting for missing chunks. Age starts
     * when the receiver reads a valid map, either separate or in chunk zero.
     * Firefly sends no capture timestamp, so time spent upstream is unknown.
     * A complete frame can be prepared before the next packet reuses its
     * buffer. Only consecutive frames can be shown as a pair, and only if the
     * older transfer fits the remaining pair budget. After a long gap in socket
     * polling, prefer the latest complete frame. Regular empty polls still
     * allow pairs even when the sender has been quiet for a long time.
     *
     * @param read sets the source port and returns a NUL-terminated datagram or nullptr
     * @param prepare copies a complete decoded frame from this receiver to the strip buffer
     * @param show displays the prepared strip buffer
     * @param nowMs supplies a wrapping 32-bit millisecond clock, including after preparation
     * @param canShowPair checks strip readiness and transfer time given the physical LED
     *                    count and remaining budget in microseconds for the older frame
     */
    template<class Read, class Prepare, class Show, class Clock, class CanShowPair>
    void drain(Read read, Prepare prepare, Show show, Clock nowMs, CanShowPair canShowPair) {
        uint8_t completed = 0, firstSequence = 0;
        bool pending = false;
        bool atLimit = false;
        uint32_t previousStart = 0, latestStart = 0;
        uint32_t emptyBeforeFirstMs = 0;
        for (uint8_t i = 0; i < UDP_MAX_PACKETS_PER_LOOP; ++i) {
            uint16_t port;
            const char *packet = read(port);
            if (!packet) {
                lastEmptyMs = nowMs();
                expireAssembly(lastEmptyMs);
                break;
            }
            const uint32_t now = nowMs();
            atLimit = i + 1 == UDP_MAX_PACKETS_PER_LOOP;
            if (atLimit) ++stats.limitHits;
            ++stats.packets;
            // Expiring an assembly must not reset the socket's sequence history.
            expireAssembly(now);
            if (now - lastAccepted >= 250) reset();
            const bool switching = sourceCount != 0 && port != sourcePorts[0];
            if (switching && retiredSource(port)) {
                ++stats.rejectedPackets;
                continue;
            }
            Packet decoded{};
            if (!decode(packet, port, decoded, pending)) {
                ++stats.rejectedPackets;
                continue;
            }
            if (pending && !switching) {
                if (now - latestStart < maxFrameAgeMs) prepare(*this);
                pending = false;
            }
            if (!append(decoded)) {
                ++stats.rejectedPackets;
                continue;
            }
            // Commit the handover only after a valid start was accepted. A
            // completed frame from the previous socket must not be shown later in this batch.
            if (switching || sourceCount == 0) rememberSource(port);
            if (switching) {
                stats.dropped += completed;
                completed = 0;
                pending = false;
            }
            if (decoded.map) {
                frameStart = now;
                emptyBeforeMapMs = lastEmptyMs;
            }
            lastAccepted = now;
            if (state == State::Complete) {
                if (!completed) {
                    firstSequence = sequence;
                    emptyBeforeFirstMs = emptyBeforeMapMs;
                }
                ++completed;
                ++stats.received;
                previousStart = latestStart;
                latestStart = frameStart;
                pending = true;
            }
        }
        if (!completed) return;
        uint32_t now = nowMs();
        // Two consecutive frames can have waited in the socket during a stall.
        // Use the last empty read before the first map, even across batches.
        // This is only an upper bound on queue time, never grounds to expire a lone frame.
        if (completed == 2 && pending && !atLimit && now - emptyBeforeFirstMs < maxFrameAgeMs
                && uint8_t(sequence - firstSequence) == 1) {
            const uint32_t age = now - previousStart;
            if (age < pairBudgetMs && canShowPair(physical, (pairBudgetMs - age) * 1000u)) {
                show();
                ++stats.shown;
                --completed;
                now = nowMs();
            }
        }
        // A strip resize, an earlier show or another packet may have consumed
        // the deadline. The latest complete frame can precede a partial one.
        if (pending && now - latestStart < maxFrameAgeMs) {
            prepare(*this);
            now = nowMs();
        }
        if (now - latestStart < maxFrameAgeMs) {
            show();
            ++stats.shown;
            --completed;
        } else {
            ++stats.expired;
        }
        stats.dropped += completed;
    }

    /**
     * Clears the assembly and sequence state, retaining the current source port.
     * Previous ports become eligible again. Frame storage and counters are retained.
     */
    void reset();

    /** Expanded physical pixels of a complete frame, valid during the prepare callback. */
    const Pixel *pixels() const { return buffer.get(); }
    uint16_t ledCount() const { return physical; }
    uint8_t brightness() const { return level; }

private:
    enum class State { Idle, Map, Chunks, Complete, Expired };
    State state = State::Idle;
    uint32_t lastAccepted = 0;
    uint32_t frameStart = 0;
    // Socket history survives sequence resets. Reaching the batch limit does not imply an empty socket.
    uint32_t lastEmptyMs = 0, emptyBeforeMapMs = 0;
    // Current Firefly socket followed by the four most recently displaced ports.
    static constexpr uint8_t sourceHistorySize = 5;
    uint16_t sourcePorts[sourceHistorySize]{};
    uint8_t sourceCount = 0;
    uint8_t sequence = 0, level = 0;
    // At most 255 chunks per frame. Never queue datagrams or wait for a gap.
    std::bitset<UINT8_MAX> seenChunks;
    uint8_t receivedChunks = 0;
    // Cached RLE position at the start of cursorChunk for the ordered path.
    uint8_t cursorChunk = 0;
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
    void expireAssembly(uint32_t now);
    // Parse the datagram and check that its map or chunk matches the active assembly.
    bool decode(const char *packet, uint16_t port, Packet &out, bool pending);
    bool retiredSource(uint16_t port) const;
    void rememberSource(uint16_t port);

    // Advance assembly after accepting a map or a complete chunk.
    bool append(const Packet &packet);
    // With write disabled, validate a prospective chunk without touching the pixels or cursor.
    bool readColors(const Packet &packet, bool write);
};
