/*
  UDP regression tests, no board required.
  g++ -std=c++11 -Iinclude src/UdpFrameReceiver.cpp test/udp_frames.cpp -o udp_frames
*/
#include "UdpFrameReceiver.h"
#include <algorithm>
#include <cassert>
#include <string>
#include <vector>

using std::string;
using std::to_string;
using Packets = std::vector<string>;

static Packets frame(unsigned id, unsigned count, bool separate = false, unsigned repeat = 1) {
    const string seq = to_string(id);
    const string leds = to_string(count * repeat);
    string map = to_string((count + 254) / 255);
    for (unsigned i = 0; i < count; i += 255)
        map += "," + to_string(std::min(255u, count - i)) + "x" + to_string(repeat);
    Packets result;
    if (separate) result.push_back("DPsoftwareGRP," + leds + "," + map + "," + seq);
    unsigned chunks = (count + 139) / 140;
    for (unsigned i = 0; i < chunks; ++i) {
        string p = "DPsoftware," + leds + ",192," + to_string(chunks) + "," + to_string(i)
                   + "," + seq + (separate ? ",0" : ",1");
        if (i == 0 && !separate) p += "," + map;
        for (unsigned j = i * 140; j < std::min(count, (i + 1) * 140); ++j)
            p += "," + to_string(int((id << 16) + j) - 16777216);
        assert(p.size() < UDP_MAX_BUFFER_SIZE);
        result.push_back(p);
    }
    return result;
}

struct Strip {
    UdpFrameReceiver receiver;
    uint32_t now = 0;
    uint32_t preparationMs = 0, showMs = 0, transferUs = 0;
    bool ready = true;
    uint16_t port = 1234;
    Packets queue;
    std::vector<unsigned> prepared;
    std::vector<std::vector<unsigned>> shown;

    void push(const Packets &packets) { queue.insert(queue.end(), packets.begin(), packets.end()); }

    void run(const std::vector<uint16_t> &sources = {}) {
        assert(sources.empty() || sources.size() == queue.size());
        size_t i = 0;
        receiver.drain([&](uint16_t &p) -> const char * {
            if (i == queue.size()) return nullptr;
            p = sources.empty() ? port : sources[i];
            return queue[i++].c_str();
        }, [&](const UdpFrameReceiver &f) {
            now += preparationMs;
            prepared.clear();
            assert(f.brightness() == 192);
            for (uint16_t j = 0; j < f.ledCount(); ++j) {
                auto rgb = f.pixels()[j];
                prepared.push_back((rgb.r << 16) | (rgb.g << 8) | rgb.b);
            }
        }, [&]() {
            shown.push_back(prepared);
            now += showMs;
        }, [&]() { return now; }, [&](uint16_t leds, uint32_t budgetUs) {
            return ready && leds == prepared.size() && transferUs <= budgetUs;
        });
        queue.erase(queue.begin(), queue.begin() + i);
        auto s = receiver.stats;
        assert(s.shown == shown.size() && s.received == s.shown + s.dropped);
    }

    void check(unsigned id, unsigned count, unsigned repeat = 1) {
        assert(!shown.empty() && shown.back().size() == count);
        for (unsigned i = 0; i < count; ++i) assert(shown.back()[i] == (id << 16) + i / repeat);
    }
};

// The map must arrive first. All subsequent color chunks may be permuted,
// even across calls to drain. The last chunk by index can arrive first.
static void checkChunkOrder(unsigned leaders, unsigned repeat, bool separate) {
    auto parts = frame(17, leaders, separate, repeat);
    std::sort(parts.begin() + 1, parts.end());
    do {
        Strip s;
        s.push({parts.front(), parts[1]});
        s.run();
        assert(s.shown.empty());
        s.push({parts[1]}); // A duplicate cannot stand in for a missing chunk.
        s.push({parts.begin() + 2, parts.end() - 1});
        s.run();
        assert(s.shown.empty() && s.receiver.stats.rejectedPackets == 1);
        s.push({parts.back()});
        s.run();
        s.check(17, leaders * repeat, repeat);
        assert(s.shown.size() == 1 && s.receiver.stats.incomplete == 0);
    } while (std::next_permutation(parts.begin() + 1, parts.end()));
}

static void checkReorderedDeadline(bool separate) {
    auto parts = frame(255, 500, separate);
    const unsigned missing = separate ? 2 : 1;
    Strip s;
    s.now = UINT32_MAX - 10;
    s.push({parts.front(), parts.back()});
    s.run();
    s.now += UdpFrameReceiver::maxFrameAgeMs - 1;
    s.push({parts.begin() + 1, parts.begin() + missing});
    s.push({parts[missing + 1]});
    s.run();
    ++s.now;
    s.push({parts[missing]});
    s.run();
    assert(s.shown.empty() && s.receiver.stats.expired == 1 && s.receiver.stats.rejectedPackets == 1);
    s.push(frame(0, 500, separate));
    s.run();
    s.check(0, 500);

    // A newer start supersedes the incomplete frame immediately. Its pending
    // display must survive late packets belonging to the previous sequence.
    Strip latest;
    latest.push({parts.front(), parts.back()});
    latest.push(frame(0, 500, separate));
    latest.push({parts.begin() + 1, parts.end() - 1});
    latest.run();
    latest.check(0, 500);
    assert(latest.shown.size() == 1 && latest.receiver.stats.incomplete == 1);
}

// Do not queue unplaceable colors or postpone a complete display for a newer gap.
static void checkMissingMap(bool separate) {
    Strip s;
    auto parts = frame(2, 500, separate);
    s.push(frame(1, 500, separate));
    s.push({parts.back()});
    s.push({parts.begin(), parts.end() - 1});
    s.run();
    s.check(1, 500);
    assert(s.shown.size() == 1 && s.receiver.stats.rejectedPackets == 1);
    s.push({parts.back()});
    s.run();
    s.check(2, 500);
    assert(s.shown.size() == 2);
}

// A rejected packet cannot corrupt a different chunk or lock out a valid retry.
static void checkReorderedRetry() {
    Strip s;
    auto parts = frame(42, 500);
    string truncated = parts[2].substr(0, parts[2].rfind(','));
    string conflicting = parts[3];
    conflicting.replace(conflicting.rfind(',') + 1, string::npos, "-1");
    s.push({parts[0], parts[3], truncated, conflicting, parts[1], parts[2]});
    s.run();
    s.check(42, 500);
    assert(s.receiver.stats.rejectedPackets == 2 && s.receiver.stats.incomplete == 0);
}

// Seek both to the middle of a run (leader 140) and to its end (leader 280).
// The brightness must still come from chunk zero, which arrives last.
static void checkMixedGroups() {
    Strip s;
    auto parts = frame(23, 320, true);
    parts[0] = "DPsoftwareGRP,500,3,100x2,180x1,40x3,23";
    for (unsigned i = 1; i < parts.size(); ++i) {
        parts[i].replace(11, 7, i == 1 ? "500,192" : "500,123");
    }
    s.push({parts[0], parts[3], parts[2], parts[1]});
    s.run();
    assert(s.shown.size() == 1 && s.shown.front().size() == 500);
    for (unsigned i = 0; i < 500; ++i) {
        const unsigned leader = i < 200 ? i / 2 : i < 380 ? i - 100 : 280 + (i - 380) / 3;
        assert(s.shown.front()[i] == (23u << 16) + leader);
    }
}

// Exercise the highest legal chunk index and all bitmap boundaries.
static void checkMaximumChunks() {
    Strip s;
    const unsigned leaders = 255u * UDP_CHUNK_SIZE;
    auto parts = frame(29, leaders, true);
    std::reverse(parts.begin() + 1, parts.end());
    s.push(parts);
    do s.run(); while (!s.queue.empty());
    s.check(29, leaders);
    assert(s.shown.size() == 1 && s.receiver.stats.rejectedPackets == 0);
}

// The socket can change between any two datagrams, including within a single drain.
static void checkReconnect(unsigned count, bool separate) {
    Strip s;
    const uint16_t oldPort = 4000, newPort = 4001;
    s.port = oldPort;
    s.push(frame(60, count, separate));
    s.run();
    s.check(60, count);

    auto fresh = frame(1, count, separate);
    auto late = frame(59, count, separate);
    s.now += 300; // The handover can also follow a gap between captures.
    s.port = newPort;
    s.push({fresh.front()});
    s.run();

    s.port = oldPort;
    s.push(late);
    s.run();
    assert(s.shown.size() == 1 && s.receiver.stats.rejectedPackets == late.size());
    s.port = newPort;
    s.push({fresh.begin() + 1, fresh.end()});
    s.run();
    s.check(1, count);
    assert(s.shown.size() == 2 && s.receiver.stats.incomplete == 0);

    s.port = oldPort;
    s.push(late); // An old frame cannot undo an already displayed new one either.
    s.run();
    s.check(1, count);
    assert(s.shown.size() == 2);
}

static void checkHandoverInBatch(bool separate) {
    for (bool finishNew : {false, true}) {
        Strip s;
        auto old = frame(80, 500, separate);
        auto fresh = frame(1, 500, separate);
        s.push(old);
        s.push({fresh.front()});
        if (finishNew) s.push({fresh.begin() + 1, fresh.end()});
        std::vector<uint16_t> sources(s.queue.size(), 4001);
        std::fill_n(sources.begin(), old.size(), 4000);
        s.run(sources);
        assert(s.receiver.stats.dropped == 1);
        if (!finishNew) {
            assert(s.shown.empty());
            s.port = 4001;
            s.push({fresh.begin() + 1, fresh.end()});
            s.run();
        }
        assert(s.shown.size() == 1);
        s.check(1, 500);
    }

    // A malformed start from another port must leave the ready frame displayable.
    Strip s;
    s.push(frame(10, 118));
    s.push({"DPsoftware,118,192,1,0,1,1,1,118x1,-1"});
    s.run({4000, 4001});
    s.check(10, 118);
    assert(s.receiver.stats.dropped == 0 && s.receiver.stats.rejectedPackets == 1);
}

static void checkPortReuse() {
    Strip s;
    s.now = UINT32_MAX - 100;
    for (uint16_t port = 4000; port <= 4004; ++port) {
        s.port = port;
        s.push(frame(1, 300));
        s.run();
    }
    assert(s.shown.size() == 5);
    for (uint16_t port = 4000; port < 4004; ++port) {
        s.now += 50;
        s.port = port;
        s.push(frame(90, 300));
        s.run();
    }
    assert(s.shown.size() == 5);
    s.port = 4004;
    s.push(frame(2, 300));
    s.run();
    s.check(2, 300);
    s.port = 4000;
    s.now += 249;
    s.push(frame(1, 300));
    s.run();
    assert(s.shown.size() == 6);
    ++s.now;
    s.push(frame(1, 300));
    s.run();
    s.check(1, 300);
    assert(s.shown.size() == 7);
}

// A map starts an absolute deadline. Neither the next chunk nor a duplicate
// may renew it. Test across the wrapping millis() clock as well.
static void checkDeadline(bool separate, unsigned count, uint32_t start) {
    const uint32_t timeout = UdpFrameReceiver::maxFrameAgeMs;
    for (uint32_t gap : {timeout - 1, timeout, 200u}) {
        Strip s;
        s.now = start;
        auto parts = frame(255, count, separate);
        s.push({parts.front()});
        s.run();
        s.now += timeout / 2;
        s.push({parts.begin() + 1, parts.end() - 1});
        s.run();
        s.now = start + gap;
        s.push({parts.back()});
        s.run();
        if (gap < timeout) {
            s.check(255, count);
            assert(s.receiver.stats.expired == 0);
        } else {
            assert(s.shown.empty() && s.receiver.stats.rejectedPackets == 1);
            s.push(parts); // Replay cannot replace the expired sequence.
            s.push(frame(254, count, separate));
            s.run();
            assert(s.shown.empty() && s.receiver.stats.incomplete == 1 && s.receiver.stats.expired == 1);
        }
        s.push(frame(0, count, separate));
        s.run();
        s.check(0, count);
    }
}

static void checkIdleExpiry() {
    Strip s;
    s.port = 4000;
    s.push(frame(1, 100, false, 5));
    s.run();
    ++s.port;
    auto parts = frame(1, 500, true);
    s.push({parts.front()});
    s.run();
    s.now += UdpFrameReceiver::maxFrameAgeMs;
    s.run(); // No later datagram is needed to expire the unfinished map.
    s.run();
    assert(s.receiver.stats.incomplete == 1 && s.receiver.stats.expired == 1);
    --s.port;
    s.push(frame(2, 100, false, 5));
    s.run();
    assert(s.shown.size() == 1); // The former source remains retired.
    ++s.port;
    s.push(frame(2, 500, true));
    s.run();
    assert(s.shown.size() == 2);
    s.check(2, 500);
}

static void checkPairBudget() {
    // Both frames fit in a single datagram each. Their physical transfer
    // time is unchanged by grouping the strip in sets of five.
    for (bool ready : {false, true}) {
        for (unsigned leds : {100, 300, 500}) {
            Strip s;
            s.ready = ready;
            s.transferUs = 30 * leds + 300;
            s.push(frame(20, leds / 5, false, 5));
            s.push(frame(21, leds / 5, false, 5));
            s.run();
            s.check(21, leds, 5);
            const bool both = ready && leds <= 300;
            assert(s.shown.size() == (both ? 2 : 1));
            assert(s.receiver.stats.dropped == (both ? 0u : 1u));
            assert(s.receiver.stats.expired == 0);
            s.push(frame(22, leds / 5, false, 5));
            s.run();
            s.check(22, leds, 5); // No global FPS cap or pair budget on ordinary frames.
        }
    }
    Strip delayed;
    delayed.now = UINT32_MAX - 2;
    delayed.run(); // Isolate transfer time from a gap in socket polling.
    delayed.transferUs = 9300;
    auto first = frame(1, 300, true);
    delayed.push({first.front()});
    delayed.run();
    delayed.now += 3;
    delayed.push({first.begin() + 1, first.end()});
    delayed.push(frame(2, 300, true));
    delayed.run();
    assert(delayed.shown.size() == 1);
    delayed.check(2, 300);

    Strip limited;
    for (unsigned i = 0; i < UDP_MAX_PACKETS_PER_LOOP - 2u; ++i) limited.push({"bad"});
    limited.push(frame(1, 118));
    limited.push(frame(2, 118));
    limited.run();
    assert(limited.shown.size() == 1 && limited.receiver.stats.limitHits == 1);
    limited.check(2, 118);

    Strip gap;
    gap.push(frame(1, 118));
    gap.push(frame(12, 118));
    gap.run();
    assert(gap.shown.size() == 1);
    gap.check(12, 118);

    Strip wrap;
    wrap.push(frame(255, 118));
    wrap.push(frame(0, 118));
    wrap.run();
    assert(wrap.shown.size() == 2);
    wrap.check(0, 118);
}

// A stalled loop can make queued frames appear equally fresh at read time.
// One empty poll is enough to restore normal pair handling after the stall.
static void checkSocketPause() {
    const uint32_t limit = UdpFrameReceiver::maxFrameAgeMs;
    for (uint32_t gap : {limit - 1, limit, 55u, 300u}) {
        Strip s;
        s.transferUs = 9300;
        s.now = UINT32_MAX - 20;
        s.run();
        s.push(frame(255, 60, false, 5));
        s.now += gap;
        s.push(frame(0, 60, false, 5));
        s.run();
        s.check(0, 300, 5);
        assert(s.shown.size() == (gap < limit ? 2u : 1u));
        assert(s.receiver.stats.expired == 0);

        const auto shown = s.shown.size();
        ++s.now;
        s.push(frame(1, 60, false, 5));
        s.push(frame(2, 60, false, 5));
        s.run();
        assert(s.shown.size() == shown + 2);
        s.check(2, 300, 5);
    }

    Strip split;
    auto parts = frame(3, 300, true);
    split.now += 55;
    split.push({parts.front()});
    split.run();
    split.push({parts.begin() + 1, parts.end()});
    split.push(frame(4, 300, true));
    split.run();
    assert(split.shown.size() == 1 && split.receiver.stats.dropped == 1);
    split.check(4, 300);

    Strip quiet;
    quiet.now += 55;
    quiet.push(frame(5, 500));
    quiet.run();
    quiet.check(5, 500); // A polling gap alone cannot prove that a single frame is stale.
    quiet.now += 55;
    quiet.run(); // The sender was quiet, but the socket was checked.
    ++quiet.now;
    quiet.push(frame(6, 300));
    quiet.push(frame(7, 300));
    quiet.run();
    assert(quiet.shown.size() == 3 && quiet.receiver.stats.dropped == 0);
    quiet.check(7, 300);
}

// Check age again after an expensive preparation, even if a newer frame is
// already being assembled using the receiver's pixel storage.
static void checkDisplayDeadline() {
    for (bool partial : {false, true}) {
        Strip s;
        s.preparationMs = UdpFrameReceiver::maxFrameAgeMs;
        s.push(frame(1, 500));
        auto next = frame(2, 500);
        if (partial) s.push({next.front()});
        s.run();
        assert(s.shown.empty() && s.receiver.stats.dropped == 1);
        assert(s.receiver.stats.expired == (partial ? 2u : 1u));
        s.preparationMs = 0;
        s.push(frame(3, 500));
        s.run();
        s.check(3, 500);
    }
    Strip slow;
    slow.showMs = UdpFrameReceiver::maxFrameAgeMs;
    slow.push(frame(1, 118));
    slow.push(frame(2, 118));
    slow.run();
    slow.check(1, 118);
    assert(slow.receiver.stats.expired == 1 && slow.receiver.stats.dropped == 1);
}

int main() {
    checkReorderedRetry();
    checkMixedGroups();
    checkMaximumChunks();
    for (bool separate : {false, true}) {
        checkChunkOrder(300, 1, separate);
        checkChunkOrder(500, 1, separate);
        checkChunkOrder(300, 2, separate);
        checkReorderedDeadline(separate);
        checkMissingMap(separate);
    }
    checkIdleExpiry();
    checkPairBudget();
    checkSocketPause();
    checkDisplayDeadline();
    for (bool separate : {false, true}) {
        for (unsigned count : {300, 500}) {
            checkDeadline(separate, count, 0);
            checkDeadline(separate, count, UINT32_MAX - 15);
        }
        for (unsigned count = 300; count <= 500; ++count) checkReconnect(count, separate);
        checkHandoverInBatch(separate);
    }
    checkPortReuse();
    for (unsigned n : {118, 300}) {
        for (unsigned batch : {1, 2}) {
            Strip s;
            for (unsigned i = 1; i <= 300; ++i) {
                s.push(frame(i & 255, n, n > 140));
                if (i % batch == 0) {
                    s.run();
                    s.check(i & 255, n);
                }
            }
            assert(s.shown.size() == 300 && s.receiver.stats.dropped == 0);
        }
    }
    for (unsigned n : {118, 140, 141, 280, 300, 512, 600, 1000, 2000}) {
        Strip s;
        s.push(frame(200, n, true));
        do s.run(); while (!s.queue.empty());
        s.check(200, n);
        assert(s.shown.size() == 1);
    }
    for (bool separate : {false, true}) {
        Strip s;
        s.push(frame(254, 300, separate));
        s.push(frame(255, 300, separate));
        s.run();
        assert(s.shown.size() == 2 && s.shown.front()[0] == (254u << 16));
        s.check(255, 300);
        s.push(frame(0, 300, separate, 2));
        s.push(frame(255, 300, separate));
        s.run();
        s.check(0, 600, 2);
        assert(s.shown.size() == 3);

        // The newer frame cannot overwrite a single pixel of the previous one.
        s.push(frame(1, 300, separate));
        auto partial = frame(2, 300, separate);
        s.push({partial.begin(), partial.end() - 1});
        s.run();
        s.check(1, 300);
        s.push({partial.back()});
        s.run();
        s.check(2, 300);

        // A gap, duplicate or late continuation never poisons the next frame.
        auto broken = frame(3, 300, separate);
        broken.erase(broken.end() - 2);
        s.push(broken);
        auto valid = frame(4, 300, separate);
        valid.insert(valid.end() - 1, broken.back());
        s.push(valid);
        s.push({valid.back()});
        s.run();
        s.check(4, 300);
        assert(s.receiver.stats.incomplete == 1);
    }
    Strip duplicate;
    duplicate.push(frame(1, 118));
    duplicate.push(frame(2, 118));
    duplicate.push(frame(2, 118));
    duplicate.run();
    assert(duplicate.shown.size() == 2 && duplicate.receiver.stats.rejectedPackets == 1);

    // Rejected starts must not erase the sequence watermark.
    Strip stale;
    stale.push(frame(20, 118));
    stale.push({"DPsoftware,118,192,1,0,21,1,1,110x1,-1",
                "DPsoftware,118,192,1,0,21,1,1,118x1,-1"});
    stale.push(frame(19, 118));
    stale.run();
    stale.check(20, 118);
    assert(stale.shown.size() == 1 && stale.receiver.stats.rejectedPackets == 3);

    Strip retry;
    auto parts = frame(8, 300, true);
    retry.push({parts[0], parts[1]});
    retry.run();
    ++retry.port;
    retry.push({parts.back()});
    retry.run();
    --retry.port;
    retry.push({"DPsoftwareGRP,300,2,4x1,105x1,9",
                "DPsoftware,300,192,3,0,9,1,2,255x1,45x1,-1",
                parts[2].substr(0, parts[2].rfind(',')), parts[2], parts[3]});
    retry.run();
    retry.check(8, 300);
    assert(retry.receiver.stats.incomplete == 0 && retry.receiver.stats.rejectedPackets == 4);

    Strip argb;
    argb.push({"DPsoftware,1,192,1,0,1,1,1,1x1,2147483648",
               "DPsoftware,1,192,1,0,1,1,1,1x1,-2147483649",
               "DPsoftware,2,192,1,0,1,1,1,2x1,-2147483648,2147483647"});
    argb.run();
    assert(argb.shown.size() == 1 && argb.receiver.stats.rejectedPackets == 2);
    assert(argb.shown[0][0] == 0 && argb.shown[0][1] == 0xffffff);

    Strip burst;
    for (unsigned i = 1; i <= 12; ++i) burst.push(frame(i, 118));
    burst.run();
    burst.check(12, 118);
    assert(burst.receiver.stats.limitHits == 1 && burst.receiver.stats.dropped == 11);
    Strip longBurst;
    for (unsigned i = 1; i <= 3; ++i) longBurst.push(frame(i, 300, true));
    longBurst.run();
    longBurst.check(3, 300);
    assert(longBurst.receiver.stats.limitHits == 1 && longBurst.receiver.stats.dropped == 2);

    Strip limit;
    limit.push(frame(1, 600, true));
    limit.push(frame(2, 1000, true));
    limit.run();
    limit.check(1, 600);
    assert(limit.queue.size() == 3);
    limit.run();
    limit.check(2, 1000);

    Strip split;
    split.push(frame(1, 300, true));
    auto next = frame(2, 300, true);
    split.push({next.front()});
    split.run();
    split.check(1, 300);
    split.push({next.begin() + 1, next.end()});
    split.run();
    split.check(2, 300);
    split.push({"DPsoftware,300,192,1,0,3,1,1,1x1,-1", "DPsoftwareGRP,300,256,255x1,4",
                "DPsoftware,1,192,1,0,4,1,1,1x1", "DPsoftware,1,192,1,0,5,1,1,1x1,-1,-2",
                "DPsoftware,2,192,1,0,6,1,1,2x1,-1", "DPsoftware,300,192,3,0,7,0,-1"});
    split.run();
    assert(split.shown.size() == 2 && split.receiver.stats.rejectedPackets == 6);

    Strip restart;
    restart.now = UINT32_MAX - 100;
    restart.push(frame(50, 118));
    restart.run();
    restart.now += 20;
    restart.push(frame(49, 118));
    restart.run();
    restart.check(50, 118);
    restart.port++;
    restart.push(frame(1, 118));
    restart.run();
    restart.check(1, 118);
    restart.now += 300;
    restart.push(frame(1, 118));
    restart.run();
    assert(restart.shown.size() == 3);
}
