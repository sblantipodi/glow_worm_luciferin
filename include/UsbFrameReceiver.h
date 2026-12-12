/*
  UsbFrameReceiver.h - Glow Worm Luciferin for Firefly Luciferin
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
 * Reassembles legacy DPsoft frames from a byte stream and recovers alignment
 * after invalid headers or incomplete frames. The checksum covers the settings
 * header. The RGB payload is delimited by the advertised LED count and RLE map.
 */
class UsbFrameReceiver {
public:
  /** Local arrival and wire length survive consumption of the frame buffer. */
  struct Timing {
    uint32_t firstByteMs;
    size_t wireBytes;

    /**
     * Checks the age of the colors independently of the parser's idle timeout.
     * @param nowMs current wrapping millisecond clock
     * @param baud actual 8N1 UART rate, or zero for native USB CDC
     * @return true while the frame is still eligible for display
     */
    bool fresh(uint32_t nowMs, uint32_t baud) const;
  };

  /** Read-only view of a complete frame in the receive buffer. */
  struct Frame {
    const uint8_t *config; ///< Settings bytes after the DPsoft prefix, including the checksum.
    uint16_t ledCount;     ///< Number of physical LEDs after expanding groups.
    const uint8_t *map;    ///< Run count and group size pairs, or nullptr for raw RGB.
    uint8_t mapSize;       ///< Number of pairs in the map.
    const uint8_t *rgb;    ///< RGB triples in strip order, one per leader or raw LED.
    Timing timing;         ///< Copy before consuming the frame if display is deferred.
  };

  /** Ordinary local age limit. Slow UARTs also get the time needed on the wire. */
  static constexpr uint32_t maxFrameAgeMs = 40;
  /** Idle interval after which an incomplete candidate can be abandoned. */
  static constexpr uint32_t idleTimeoutMs = 75;

  ~UsbFrameReceiver();
  UsbFrameReceiver() = default;
  UsbFrameReceiver(const UsbFrameReceiver &) = delete;
  UsbFrameReceiver &operator=(const UsbFrameReceiver &) = delete;

  /**
   * Copies the latest bytes into the receive buffer, retaining any unread data.
   * @param bytes input bytes
   * @param count number of input bytes
   * @param nowMs local read time in milliseconds, or zero for untimed parsing
   * @return true if the input was buffered, or false if allocation failed
   */
  bool append(const uint8_t *bytes, size_t count, uint32_t nowMs = 0);

  /** Checks the gap since the last read, independent of the current frame's age. */
  bool idle(uint32_t nowMs) const { return start != end && nowMs - lastReadMs >= idleTimeoutMs; }

  enum class Input {
    MoreQueued,  ///< More bytes will be read in this pass. Allow in-batch lookahead.
    EndOfBatch,  ///< Emit a complete frame now and retain any unfinished input.
    IdleTimeout  ///< Emit complete frames and skip incomplete candidates to resynchronize.
  };

  /**
   * Scans for the next complete frame under the given input policy. A new
   * validated header and map can supersede a truncated frame without waiting
   * for an idle timeout. A prefix alone never invalidates a complete frame.
   * @param frame output view, valid until the next call that modifies the receiver
   * @param input whether more bytes are queued or an idle timeout has elapsed
   * @return true if a frame is available and the caller can process and consume it
   */
  bool next(Frame &frame, Input input = Input::EndOfBatch);

  /**
   * Consumes the frame returned by the last successful next() call. A possible
   * prefix at the end of the frame is kept for the next alignment check.
   */
  void consume();

  /** Clears buffered input and parser state while retaining allocated storage. */
  void reset();

private:
  void discard(size_t count);
  bool resynchronize(const uint8_t *bytes, size_t available);

  uint8_t *data = nullptr;
  size_t capacity = 0;
  size_t start = 0;
  size_t end = 0;
  size_t frameSize = 0;
  size_t rgbOffset = 0;
  // Overlap retained after delivery. A real prefix immediately after it wins.
  size_t retainedBytes = 0;
  // First possible restart relative to start, preserved across buffer compaction.
  size_t scanOffset = 0;
  uint32_t firstByteMs = 0, lastReadMs = 0;
  // A replacement prefix may straddle reads while the old frame is incomplete.
  size_t candidateOffset = 0;
  uint32_t candidateMs = 0;
};
