/*
  Host regression test for USB frame latency.
  g++ -std=c++11 -Iinclude src/UsbFrameReceiver.cpp test/host/usb_frame_latency.cpp -o usb_frame_latency
*/
#include "UsbFrameReceiver.h"
#include <algorithm>
#include <cassert>
#include <vector>

using Bytes = std::vector<uint8_t>;
using Input = UsbFrameReceiver::Input;

static Bytes makeFrame(unsigned leds, bool compressed) {
  Bytes bytes(26, 0);
  const uint8_t prefix[] = {'D', 'P', 's', 'o', 'f', 't'};
  std::copy(prefix, prefix + sizeof(prefix), bytes.begin());
  bytes[6] = leds >> 8;
  bytes[7] = static_cast<uint8_t>(leds);
  bytes[25] = 0x55;
  for (size_t i = 6; i < 25; ++i) bytes[25] ^= bytes[i];
  bytes.push_back(compressed ? 1 : 0);
  if (compressed) {
    // All test strips have 300..500 LEDs. Send two RGB colors with repeated pixels.
    bytes.insert(bytes.end(), {2, 1, 255, 1, static_cast<uint8_t>(leds - 255)});
  }
  bytes.resize(bytes.size() + 3u * (compressed ? 2 : leds), 0x2a);
  return bytes;
}

// Firefly represents an ungrouped strip with size-one groups split at 255.
static Bytes ungroupedFrame(unsigned leds) {
  Bytes wire = makeFrame(leds, true);
  wire[28] = 255;
  wire[29] = 1;
  wire[30] = static_cast<uint8_t>(leds - 255);
  wire[31] = 1;
  wire.resize(32 + 3u * leds, 0x2a);
  return wire;
}

static void checkRecovery(const Bytes &broken, size_t cut, const Bytes &good, size_t chunk) {
  UsbFrameReceiver receiver;
  UsbFrameReceiver::Frame frame;
  assert(receiver.append(broken.data(), cut));
  assert(!receiver.next(frame));
  for (size_t offset = 0; offset < good.size(); offset += chunk) {
    const size_t count = std::min(chunk, good.size() - offset);
    assert(receiver.append(good.data() + offset, count));
    const bool ready = receiver.next(frame);
    if (offset + count < good.size()) {
      // When the next header straddles the advertised boundary, a complete
      // payload must still be delivered without waiting for another read.
      if (ready) {
        assert(broken.size() - cut < 32);
        receiver.consume();
      }
      continue;
    }
    assert(ready);
    assert(std::equal(good.begin(), good.end(), frame.config - 6));
    receiver.consume();
    assert(!receiver.next(frame));
  }
}

static void checkTruncatedFrames() {
  for (unsigned leds : {300u, 500u}) {
    const Bytes large = ungroupedFrame(leds);
    const Bytes small = makeFrame(leds, true);
    Bytes grouped = small;
    grouped[27] = 1;
    grouped[28] = static_cast<uint8_t>(leds / 5);
    grouped[29] = 5;
    grouped.resize(30 + 3u * (leds / 5), 0x31);
    for (size_t chunk : {1, 7, 64, 128, 4096}) {
      // No idle timeout, even when many short frames would fit inside the missing payload.
      checkRecovery(large, 220, small, chunk);
      checkRecovery(large, 220, grouped, chunk);
      checkRecovery(large, 220, makeFrame(leds, false), chunk);
      checkRecovery(large, 220, large, chunk);
      checkRecovery(grouped, 90, small, chunk);
      for (size_t missing = 1; missing <= 64; ++missing) {
        checkRecovery(large, large.size() - missing, small, chunk);
      }
    }
    // Truncation in a long RLE table must not hold subsequent frames either.
    Bytes map = large;
    map[27] = 250;
    checkRecovery(map, 40, small, 7);

    // The restart falls across a 128-byte read. Keep every complete frame
    // for the settings handler, including the first one after the gap.
    for (size_t missing = 1; missing <= 64; ++missing) {
      Bytes stream(large.begin(), large.end() - missing);
      stream.insert(stream.end(), small.begin(), small.end());
      stream.insert(stream.end(), grouped.begin(), grouped.end());
      UsbFrameReceiver receiver;
      UsbFrameReceiver::Frame frame;
      unsigned frames = 0;
      for (size_t offset = 0; offset < stream.size(); offset += 128) {
        const size_t count = std::min<size_t>(128, stream.size() - offset);
        assert(receiver.append(stream.data() + offset, count));
        const Input input = offset + count == stream.size() ? Input::EndOfBatch : Input::MoreQueued;
        while (receiver.next(frame, input)) {
          const Bytes &expected = frames == 0 ? small : grouped;
          assert(frame.mapSize == expected[27]);
          assert(std::equal(expected.begin(), expected.end(), frame.config - 6));
          ++frames;
          receiver.consume();
        }
      }
      assert(frames == 2);
    }
  }
}

static void checkEmbeddedPrefixes() {
  const Bytes small = makeFrame(500, true);
  for (unsigned corrupt : {25, 26, 27, 28, 29, 31}) {
    Bytes large = ungroupedFrame(500);
    std::copy(small.begin(), small.end(), large.begin() + 220);
    large[220 + corrupt] = corrupt == 26 ? 2 : (corrupt == 31 ? 244 : 0);
    UsbFrameReceiver receiver;
    UsbFrameReceiver::Frame frame;
    assert(receiver.append(large.data(), 220 + small.size()));
    assert(!receiver.next(frame));
    assert(receiver.append(large.data() + 220 + small.size(), large.size() - 220 - small.size()));
    assert(receiver.next(frame));
    assert(std::equal(large.begin(), large.end(), frame.config - 6));
    receiver.consume();
    assert(!receiver.next(frame));
  }

  // RGB may even match a checksummed raw header. A speculative strip resize
  // must not steal the next frame when it starts at the expected boundary.
  Bytes large = ungroupedFrame(500);
  const Bytes raw = makeFrame(300, false);
  std::copy_n(raw.begin(), 27, large.begin() + 897);
  UsbFrameReceiver receiver;
  UsbFrameReceiver::Frame frame;
  for (int i = 0; i < 2; ++i) {
    for (size_t offset = 0; offset < large.size(); offset += 64) {
      const size_t count = std::min<size_t>(64, large.size() - offset);
      assert(receiver.append(large.data() + offset, count));
      assert(receiver.next(frame) == (offset + count == large.size()));
    }
    assert(std::equal(large.begin(), large.end(), frame.config - 6));
    receiver.consume();
  }
  assert(!receiver.next(frame, Input::IdleTimeout));
}

// A 75 ms inactivity timeout alone cannot detect slow, continuous delivery.
static void checkFrameAge(unsigned leds, uint32_t first) {
  const Bytes large = ungroupedFrame(leds);
  const Bytes small = makeFrame(leds, true);
  UsbFrameReceiver receiver;
  UsbFrameReceiver::Frame frame;
  for (size_t i = 0; i < large.size(); i += 128) {
    const uint32_t now = first + uint32_t(i / 128) * 20;
    const size_t count = std::min<size_t>(128, large.size() - i);
    assert(receiver.append(large.data() + i, count, now));
    assert(!receiver.idle(now));
    assert(receiver.next(frame) == (i + count == large.size()));
  }
  const auto timing = frame.timing;
  assert(timing.wireBytes == large.size() && timing.firstByteMs == first);
  assert(timing.fresh(first + 39, 1500000));
  assert(!timing.fresh(first + 40, 1500000));
  assert(!timing.fresh(first + 40, 0)); // Native USB does not use a nominal baud rate.
  assert(!timing.fresh(first + 220, 115200));
  // A full-size 500-LED frame needs about 133 ms at 115200 baud.
  const uint32_t uartMs = (large.size() * 10000u + 115199u) / 115200u;
  assert(timing.fresh(first + uartMs, 115200));
  assert(timing.fresh(first + uartMs + 19, 115200));
  assert(!timing.fresh(first + uartMs + 20, 115200));
  receiver.consume();
  assert(receiver.append(small.data(), small.size(), first + 300));
  assert(receiver.next(frame));
  assert(frame.timing.wireBytes == small.size());
  assert(frame.timing.fresh(first + 339, 115200));
  assert(!frame.timing.fresh(first + 340, 115200)); // Charge only the two transmitted colors.
  receiver.consume();
}

static void checkRecoveredFrameAge() {
  const Bytes large = ungroupedFrame(500);
  const Bytes small = makeFrame(500, true);
  for (size_t split : {1u, 6u, 25u, 31u, 35u}) {
    UsbFrameReceiver receiver;
    UsbFrameReceiver::Frame frame;
    assert(receiver.append(large.data(), 220, 0));
    assert(!receiver.next(frame));
    assert(receiver.append(small.data(), split, 60));
    assert(!receiver.next(frame));
    assert(receiver.append(small.data() + split, small.size() - split, 80));
    assert(receiver.next(frame));
    assert(frame.timing.firstByteMs == 60);
    assert(frame.timing.fresh(99, 1500000) && !frame.timing.fresh(100, 1500000));
    receiver.consume();
    assert(!receiver.next(frame));
  }

  // A single read can complete an expired frame and contain the next fresh one.
  UsbFrameReceiver receiver;
  UsbFrameReceiver::Frame frame;
  assert(receiver.append(large.data(), large.size() - 10, 100));
  assert(!receiver.next(frame));
  Bytes tail(large.end() - 10, large.end());
  tail.insert(tail.end(), small.begin(), small.end());
  assert(receiver.append(tail.data(), tail.size(), 160));
  assert(receiver.next(frame) && !frame.timing.fresh(160, 1500000));
  receiver.consume();
  assert(receiver.next(frame) && frame.timing.firstByteMs == 160);
  receiver.consume();
  assert(!receiver.idle(400));
  assert(receiver.append(large.data(), 20, 500));
  assert(!receiver.idle(574) && receiver.idle(575));
  assert(!receiver.next(frame, Input::IdleTimeout));

  // Leaving USB mode must also forget the age of an unfinished frame.
  assert(receiver.append(large.data(), 220, 600));
  assert(!receiver.next(frame));
  receiver.reset();
  assert(receiver.append(small.data(), 6, 3600));
  assert(!receiver.next(frame));
  assert(receiver.append(small.data() + 6, small.size() - 6, 3601));
  assert(receiver.next(frame) && frame.timing.firstByteMs == 3600);
  assert(frame.timing.fresh(3601, 1500000));
  receiver.consume();
}

int main() {
  for (unsigned leds : {300u, 500u}) {
    checkFrameAge(leds, 0);
    checkFrameAge(leds, UINT32_MAX - 25);
  }
  checkRecoveredFrameAge();
  checkTruncatedFrames();
  checkEmbeddedPrefixes();
  const uint8_t prefix[] = {'D', 'P', 's', 'o', 'f', 't'};
  for (unsigned leds = 300; leds <= 500; ++leds) {
    for (bool compressed : {false, true}) {
      for (size_t suffix = 1; suffix <= sizeof(prefix); ++suffix) {
        Bytes wire = makeFrame(leds, compressed);
        std::copy(prefix, prefix + suffix, wire.end() - suffix);
        UsbFrameReceiver receiver;
        UsbFrameReceiver::Frame frame;
        // The last RGB byte arrives by itself. It must complete the frame on this pass.
        assert(receiver.append(wire.data(), wire.size() - 1));
        assert(!receiver.next(frame));
        assert(receiver.append(&wire.back(), 1));
        assert(receiver.next(frame));
        assert(frame.ledCount == leds);
        const size_t colors = compressed ? 2 : leds;
        assert(std::equal(wire.end() - 3 * colors, wire.end(), frame.rgb));
        receiver.consume();
        assert(!receiver.next(frame));
        // A genuine RGB suffix cannot consume the next frame's real prefix.
        assert(receiver.append(wire.data(), wire.size()));
        assert(receiver.next(frame));
        assert(std::equal(wire.end() - 3 * colors, wire.end(), frame.rgb));
        receiver.consume();
        assert(!receiver.next(frame, Input::IdleTimeout));
      }
    }
  }

  // With missing bytes, either the rest of the prefix is already queued or
  // it arrives on a later pass. In both cases the following good frame survives.
  const Bytes good = makeFrame(500, false);
  for (size_t missing = 1; missing < sizeof(prefix); ++missing) {
    for (Input input : {Input::MoreQueued, Input::EndOfBatch}) {
      UsbFrameReceiver receiver;
      UsbFrameReceiver::Frame frame;
      assert(receiver.append(good.data(), good.size() - missing));
      assert(receiver.append(good.data(), missing));
      if (input == Input::MoreQueued) {
        assert(!receiver.next(frame, input));
      } else {
        assert(receiver.next(frame, input));
        receiver.consume();
      }
      assert(receiver.append(good.data() + missing, good.size() - missing));
      assert(receiver.next(frame));
      assert(std::equal(good.end() - 1500, good.end(), frame.rgb));
      receiver.consume();
      assert(!receiver.next(frame));
    }
  }
}
