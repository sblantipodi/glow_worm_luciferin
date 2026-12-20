/*
  NetManagerUdp.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "NetManager.h"

#if defined(ARDUINO_ARCH_ESP32) && defined(TARGET_GLOWWORMLUCIFERINFULL)
#include <algorithm>
#include <lwip/sockets.h>

/**
 * Replaces the previous socket with a UDP listener bound to all interfaces.
 * @param port local UDP port
 * @return false if socket creation, address reuse or binding fails
 */
bool LuciferinUDP::begin(uint16_t port) {
  stop();
  fd = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0) return false;

  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_port = htons(port);
  local.sin_addr.s_addr = htonl(INADDR_ANY);
  const int enabled = 1;
  lwip_setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &enabled, sizeof(enabled));
  if (lwip_setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled)) < 0 ||
      lwip_bind(fd, reinterpret_cast<const sockaddr *>(&local), sizeof(local)) < 0) {
    stop();
    return false;
  }
  return true;
}

/** Closes the UDP socket if open and clears its descriptor. */
void LuciferinUDP::stop() {
  if (fd >= 0) {
    lwip_close(fd);
    fd = -1;
  }
}

/**
 * Reads a datagram without blocking and records its source address and port.
 * @param buffer destination for the datagram
 * @param capacity available bytes in the destination
 * @return bytes copied, or -1 if the socket is closed, empty or reports an error
 */
int LuciferinUDP::readPacket(char *buffer, size_t capacity) {
  if (fd < 0) return -1;
  sockaddr_in source{};
  socklen_t size = sizeof(source);
  const int count = lwip_recvfrom(fd, buffer, capacity, MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&source), &size);
  if (count < 0) return -1;
  sender = IPAddress(source.sin_addr.s_addr);
  senderPort = ntohs(source.sin_port);
  return std::min(count, static_cast<int>(capacity));
}

/**
 * Sends text in UDP datagrams, stopping on a closed socket or the first send error.
 * @param destination remote IP address
 * @param port remote UDP port
 * @param text null-terminated payload
 */
void LuciferinUDP::sendText(IPAddress destination, uint16_t port, const char *text) {
  if (fd < 0) return;
  sockaddr_in remote{};
  remote.sin_family = AF_INET;
  remote.sin_port = htons(port);
  remote.sin_addr.s_addr = static_cast<uint32_t>(destination);
  // Preserve NetworkUDP's datagram boundaries for long status messages.
  size_t remaining = strlen(text);
  do {
    const size_t len = std::min(remaining, size_t{1460});
    if (lwip_sendto(fd, text, len, MSG_DONTWAIT, reinterpret_cast<const sockaddr *>(&remote), sizeof(remote)) < 0) return;
    text += len;
    remaining -= len;
  } while (remaining);
}
#endif

static constexpr const char *PING = "PING";
static constexpr const char *DN = "DN";
static constexpr const char *DNStatic = "DNStatic";

UdpFrameReceiver NetManager::udpFrames;

/**
 * Resizes the strip if needed and copies a complete GlowStream frame into it.
 * Applies the frame brightness when LDR control is inactive and blanks the
 * strip during sensor readings if the configured LDR mode requires it.
 * @param frame receiver holding the physical RGB pixels for this callback
 */
static void prepareUdpFrame(const UdpFrameReceiver &frame) {
  if (ledManager.dynamicLedNum != frame.ledCount()) {
    LedManager::setNumLed(frame.ledCount());
    ledManager.initLeds();
  }
  const bool ldr = Globals::isLdrEnabled();
  if (!ldr) brightness = frame.brightness();
  const bool blank = ldr && ldrInterval != 0 && ldrReading && ldrTurnOff;
  const auto *pixels = frame.pixels();
  for (uint16_t i = 0; i < frame.ledCount(); ++i) {
    if (blank) ledManager.setPixelColor(i, 0, 0, 0);
    else ledManager.setPixelColor(i, pixels[i].r, pixels[i].g, pixels[i].b);
  }
}

// DotStar uses synchronous software clocking. Its cost depends on the board.
static uint32_t dotStarShowUs = 0;
static uint16_t dotStarLedCount = 0;

/**
 * Checks whether displaying the older of two fresh frames can fit the remaining
 * time budget. Uses the longest active parallel segment, the single strip
 * wire time or the measured DotStar transfer time.
 * @param ledCount physical LED count of the newer frame
 * @param budgetUs time left for the older transfer in microseconds
 * @return true if the strip is ready and no resize or long transfer is required
 */
static bool canShowUdpPair(uint16_t ledCount, uint32_t budgetUs) {
  if (ledCount != ledManager.dynamicLedNum) return false;
  uint32_t transferUs;
  if (colorMode == 5) {
    if (dotStarLedCount != ledCount || !dotStarShowUs) return false;
    transferUs = dotStarShowUs;
  } else {
    transferUs = ledManager.transferTimeUs();
  }
  return transferUs <= budgetUs && ledManager.canShow();
}

/**
 * Updates stream liveness and FPS on successful submission and measures
 * synchronous DotStar transfers for future pair decisions.
 * @return true when the active driver accepted the prepared frame
 */
static bool showUdpFrame() {
  const bool dotStar = colorMode == 5;
  const uint32_t startUs = dotStar ? micros() : 0;
  if (!ledManager.ledShow()) return false;
  if (dotStar) {
    dotStarShowUs = micros() - startUs;
    dotStarLedCount = ledManager.dynamicLedNum;
  }
  lastStream = lastUdpMsgReceived = millis();
  ++framerateCounter;
  return true;
}

/**
 * Drains GlowStream datagrams before processing text discovery messages.
 * Preserves the exact UDP length even when a color contains zero bytes.
 * Oversized or inactive stream packets are rejected. Only complete, fresh
 * frames reach the strip, with resize and preparation included in their age.
 */
void NetManager::getUDPStream() {
  yield();
  if (!servingWebPages) {
    if (effect != Effect::GlowWormWifi) udpFrames.reset();
    udpFrames.drain([this](uint16_t &port, size_t &length) -> const char * {
      // Read one byte beyond the maximum valid datagram to detect truncation.
      const int len = UDP.readPacket(packet, sizeof(packet));
      if (len < 0) return nullptr;
      yield();
      port = UDP.remotePort();
      length = effect == Effect::GlowWormWifi ? size_t(len) : 0;
      return packet;
    }, prepareUdpFrame, showUdpFrame, []() -> uint32_t { return millis(); }, canShowUdpPair);

    // If packet received...
    int lenBroadcast = broadcastUDP.readPacket(packet, UDP_BR_MAX_BUFFER_SIZE - 1);
    if (lenBroadcast < 0) {
      lenBroadcast = 0;
    }
    packet[lenBroadcast] = '\0';
    const char *dn = strstr(packet, DN);
    const char *dnStatic = strstr(packet, DNStatic);
    if (dn || dnStatic) {
      const char *prefix = dnStatic ? DNStatic : DN;
      const char *dname = packet + strlen(prefix);
      if (!remoteIpForUdp.toString().equals(broadcastUDP.remoteIP().toString())
        && ((strcmp(dname, deviceName.c_str()) == 0) || (strcmp(dname, microcontrollerIP.c_str()) == 0))) {
        remoteIpForUdp = broadcastUDP.remoteIP();
        Serial.println(F("-> Setting IP to use <-"));
        Serial.println(remoteIpForUdp.toString());
      }
    }
    else {
#if defined(ESP8266)
      if (!netManager.remoteIpForUdpBroadcast.isSet() || netManager.remoteIpForUdpBroadcast.toString().equals(
        remoteIpForUdp.toString())) {
#elif defined(ARDUINO_ARCH_ESP32)
      if (netManager.remoteIpForUdpBroadcast.toString().equals(F("0.0.0.0")) || netManager.remoteIpForUdpBroadcast.
        toString().equals(remoteIpForUdp.toString())) {
#endif
        if (strstr(packet, PING)) {
          const char *broadCastAddress = packet + strlen(PING);
          if (!remoteIpForUdpBroadcast.toString().equals(broadCastAddress)) {
            remoteIpForUdpBroadcast.fromString(broadCastAddress);
            Serial.println(F("-> Setting Broadcast IP to use <-"));
            Serial.println(remoteIpForUdpBroadcast.toString());
          }
        }
      }
    }
  }
}

#ifdef TARGET_GLOWWORMLUCIFERINFULL

/**
 * Drops partial frames and pauses the stream socket while serving web pages.
 */
void NetManager::stopUDP() {
  udpFrames.reset();
  netManager.UDP.stop();
  netManager.servingWebPages = true;
  delay(10);
}

/**
 * Resumes UDP processing and attempts to reopen the stream socket.
 */
void NetManager::startUDP() {
  delay(10);
  netManager.servingWebPages = false;
  netManager.UDP.begin(UDP_PORT);
}

#endif
