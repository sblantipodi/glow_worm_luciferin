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

static_assert(sizeof(UdpFrameReceiver::Pixel) == 3, "GlowStream requires packed RGB triples");

/**
 * Abandons an unfinished frame once, retaining its sequence and socket
 * history so a later copy of the same frame cannot restart the deadline.
 * @param now local read or poll time in milliseconds, modulo 2^32
 */
void UdpFrameReceiver::expireAssembly(uint32_t now) {
    if (state != State::Assembling || now - frameStart < maxFrameAgeMs) return;
    state = State::Expired;
    ++stats.incomplete;
    ++stats.expired;
}

/**
 * Discards any partial frame and allows sequence and port reuse after inactivity.
 * Retains the current owner, pixel storage and cumulative counters.
 */
void UdpFrameReceiver::reset() {
    if (state == State::Assembling) ++stats.incomplete;
    state = State::Idle;
    if (sourceCount > 1) sourceCount = 1;
}

/**
 * Checks the recently displaced senders, skipping the current owner.
 * @param port candidate UDP source port
 * @return true if this source must wait for inactivity before taking over
 */
bool UdpFrameReceiver::retiredSource(uint16_t port) const {
    for (uint8_t i = 1; i < sourceCount; ++i) {
        if (sourcePorts[i] == port) return true;
    }
    return false;
}

/**
 * Promotes a new sender to current owner, evicting the oldest port when full.
 * @param port source port of an accepted first datagram from this sender
 */
void UdpFrameReceiver::rememberSource(uint16_t port) {
    if (sourceCount < sourceHistorySize) ++sourceCount;
    for (uint8_t i = sourceCount - 1; i > 0; --i) sourcePorts[i] = sourcePorts[i - 1];
    sourcePorts[0] = port;
}

/**
 * Checks source ownership and sequence before allowing a write to the pixel buffer.
 * A new socket may restart numbering with chunk zero. The active socket can
 * start a frame at any index with a forward sequence step of 1..127 modulo 256.
 * @param chunk structurally valid GlowStream datagram
 * @param port sender's UDP port
 * @return true for an eligible new frame or a matching, unseen continuation
 */
bool UdpFrameReceiver::accepts(const UdpRgb24::Chunk &chunk, uint16_t port) const {
    if (sourceCount && port != sourcePorts[0]) return chunk.index == 0 && !retiredSource(port);
    if (state == State::Idle) return true;
    const uint8_t delta = chunk.sequence - sequence;
    if (delta) return delta < 128;
    return state == State::Assembling && chunk.ledCount == physical &&
           chunk.brightness == level && !seenChunks[chunk.index];
}

/**
 * Copies a validated GlowStream chunk into its final position. A new frame replaces
 * any partial frame and starts the deadline. Later chunks never extend it.
 * @param chunk datagram validated by UdpRgb24::decode and accepts
 * @param switching true when a new source port takes ownership
 * @param now local read time in milliseconds, modulo 2^32
 * @return true after copying, false if growing the frame buffer failed,
 *         leaving the previous assembly intact
 */
bool UdpFrameReceiver::append(const UdpRgb24::Chunk &chunk, bool switching, uint32_t now) {
    if (switching || state == State::Idle || chunk.sequence != sequence) {
        if (chunk.ledCount > capacity) {
            Pixel *larger = new (std::nothrow) Pixel[chunk.ledCount];
            if (!larger) return false;
            buffer.reset(larger);
            capacity = chunk.ledCount;
        }
        if (state == State::Assembling) ++stats.incomplete;
        sequence = chunk.sequence;
        physical = chunk.ledCount;
        level = chunk.brightness;
        frameStart = now;
        emptyBeforeFrameMs = lastEmptyMs;
        seenChunks.reset();
        receivedChunks = 0;
    }
    memcpy(buffer.get() + chunk.firstLed, chunk.rgb, chunk.pixelCount * sizeof(Pixel));
    seenChunks[chunk.index] = true;
    ++receivedChunks;
    state = receivedChunks == chunk.chunkCount ? State::Complete : State::Assembling;
    return true;
}
