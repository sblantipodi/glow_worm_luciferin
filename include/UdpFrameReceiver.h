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

#include <stddef.h>
#include <stdint.h>
#include <bitset>
#include <memory>
#include "UdpRgb24.h"

// Read one extra byte so truncated oversized datagrams cannot look like full chunks.
constexpr size_t UDP_MAX_BUFFER_SIZE = UdpRgb24::maxPacketSize + 1;
// UsbFrameReceiver.cpp still imports this limit for the serial protocol only.
constexpr uint8_t RLE_GRP_MAP_SIZE = 250;
constexpr uint8_t UDP_MAX_PACKETS_PER_LOOP = 12;

/**
 * Reassembles one GlowStream frame at a time in a reusable pixel buffer.
 * Chunks may arrive in any order from the active source. Only chunk zero
 * can transfer ownership to another UDP port.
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
        uint32_t shown = 0;           ///< Frames accepted by the display callback.
        uint32_t dropped = 0;         ///< Complete frames skipped or rejected by the display callback.
        uint32_t incomplete = 0;      ///< Unfinished frames superseded, expired or reset.
        uint32_t expired = 0;         ///< Deadline misses already counted in incomplete or dropped.
        uint32_t rejectedPackets = 0; ///< Datagrams rejected during validation or assembly.
        uint32_t limitHits = 0;       ///< Batches that reached the packet budget.
    } stats;

    /**
     * Processes a bounded batch without waiting for missing chunks. Age starts
     * with the first accepted chunk, regardless of its index.
     * Firefly sends no capture timestamp, so time spent upstream is unknown.
     * A complete frame can be prepared before the next packet reuses its
     * buffer. Only consecutive frames can be shown as a pair, and only if the
     * older transfer fits the remaining pair budget. After a long gap in socket
     * polling, prefer the latest complete frame. Regular empty polls still
     * allow pairs even when the sender has been quiet for a long time.
     *
     * @param read sets the source port and exact datagram length, returning bytes valid
     *             until the next read, or nullptr for an empty socket. Invalid packets
     *             can be reported with zero length and are counted as rejected.
     * @param prepare copies a complete decoded frame from this receiver to the strip buffer
     * @param show submits the prepared strip buffer and returns true on success.
     *             Failed submissions count as dropped frames.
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
            size_t length = 0;
            const char *packet = read(port, length);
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
            UdpRgb24::Chunk chunk;
            if (!UdpRgb24::decode(reinterpret_cast<const uint8_t *>(packet), length, chunk) ||
                    !accepts(chunk, port)) {
                ++stats.rejectedPackets;
                continue;
            }
            if (pending && !switching) {
                if (now - latestStart < maxFrameAgeMs) prepare(*this);
                pending = false;
            }
            if (!append(chunk, switching, now)) {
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
            lastAccepted = now;
            if (state == State::Complete) {
                if (!completed) {
                    firstSequence = sequence;
                    emptyBeforeFirstMs = emptyBeforeFrameMs;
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
        // Use the last empty read before the first frame, even across batches.
        // This is only an upper bound on queue time, never grounds to expire a lone frame.
        if (completed == 2 && pending && !atLimit && now - emptyBeforeFirstMs < maxFrameAgeMs
                && uint8_t(sequence - firstSequence) == 1) {
            const uint32_t age = now - previousStart;
            if (age < pairBudgetMs && canShowPair(physical, (pairBudgetMs - age) * 1000u)) {
                if (show()) {
                    ++stats.shown;
                    --completed;
                }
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
            if (show()) {
                ++stats.shown;
                --completed;
            }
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

    /** @return borrowed RGB triples in strip order, valid during the prepare callback */
    const Pixel *pixels() const { return buffer.get(); }
    /** @return number of physical pixels in the current frame, including repeated colors */
    uint16_t ledCount() const { return physical; }
    /** @return brightness shared by all chunks of the current frame before any local override */
    uint8_t brightness() const { return level; }

private:
    enum class State { Idle, Assembling, Complete, Expired };
    State state = State::Idle;
    uint32_t lastAccepted = 0;
    uint32_t frameStart = 0;
    // Socket history survives sequence resets. Reaching the batch limit does not imply an empty socket.
    uint32_t lastEmptyMs = 0, emptyBeforeFrameMs = 0;
    // Current Firefly socket followed by the four most recently displaced ports.
    static constexpr uint8_t sourceHistorySize = 5;
    uint16_t sourcePorts[sourceHistorySize]{};
    uint8_t sourceCount = 0;
    uint8_t sequence = 0, level = 0;
    // The 16-bit physical count bounds the largest valid GlowStream chunk index.
    static constexpr size_t maxChunks = (UINT16_MAX + UdpRgb24::ledsPerChunk - 1u) / UdpRgb24::ledsPerChunk;
    std::bitset<maxChunks> seenChunks;
    uint8_t receivedChunks = 0;
    uint16_t physical = 0;
    std::unique_ptr<Pixel[]> buffer;
    uint16_t capacity = 0;

    void expireAssembly(uint32_t now);
    bool accepts(const UdpRgb24::Chunk &chunk, uint16_t port) const;
    bool append(const UdpRgb24::Chunk &chunk, bool switching, uint32_t now);
    bool retiredSource(uint16_t port) const;
    void rememberSource(uint16_t port);
};
