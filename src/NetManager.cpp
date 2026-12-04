/*
  NetManager.cpp - Glow Worm Luciferin for Firefly Luciferin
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
#include "MatterManager.h"
#include <cmath>
#include <stdarg.h>
#include <stdio.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <esp_system.h>
#include <esp_timer.h>
#endif
#if defined(ARDUINO_ARCH_ESP32) && defined(TARGET_GLOWWORMLUCIFERINFULL)
#include <algorithm>
#include <esp_mac.h>
#include <lwip/sockets.h>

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

void LuciferinUDP::stop() {
  if (fd >= 0) {
    lwip_close(fd);
    fd = -1;
  }
}

int LuciferinUDP::readPacket(char *buffer, size_t capacity) {
  if (fd < 0) return -1;
  sockaddr_in source{};
  socklen_t size = sizeof(source);
  const int count = lwip_recvfrom(fd, buffer, capacity, MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&source), &size);
  if (count < 0) return -1;
  sender = IPAddress(source.sin_addr.s_addr);
  return std::min(count, static_cast<int>(capacity));
}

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

[[maybe_unused]] boolean NetManager::firmwareUpgrade = false;
size_t NetManager::updateSize = 0;

#ifndef NET_MANAGER_JSON_BUFFERS_ON_STACK
static char jsonStatus[512];
static char jsonUdp[512];
static char jsonPrefs[512];
#endif

// ffeffect is written from the network (setLeds/processJson); clamping it makes the
// /prefs fixed buffer overflow-proof (same treatment as deviceName / DEVICE_NAME_MAX_LEN)
static constexpr size_t FFEFFECT_MAX_LEN = 64;

/**
 * Append formatted data to a fixed JSON buffer
 * @param buf destination buffer
 * @param size buffer size
 * @param len current payload length (updated on success)
 * @param fmt printf-style format
 * @return false if the buffer would overflow (caller must fall back to a dynamic build)
 */
static bool jsonAppend(char *buf, size_t size, size_t &len, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(buf + len, size - len, fmt, ap);
  va_end(ap);
  if (n < 0 || (size_t) n >= size - len) {
    return false;
  }
  len += (size_t) n;
  return true;
}

/**
 * Highest framerate between the UDP and the serial counters
 * @return max framerate
 */
static float maxFramerate() {
  return framerate > framerateSerial ? framerate : framerateSerial;
}


/**
 * Compute the subnet broadcast so this device can announce itself before receiving Firefly's discovery PING.
 */
static IPAddress localDiscoveryBroadcast() {
#if defined(ARDUINO_ARCH_ESP32)
  IPAddress localIp = ethConnected ? ETH.localIP() : WiFi.localIP();
  IPAddress subnet = ethConnected ? ETH.subnetMask() : WiFi.subnetMask();
#else
  IPAddress localIp = WiFi.localIP();
  IPAddress subnet = WiFi.subnetMask();
#endif
  if (localIp[0] == 0 || subnet[0] == 0) {
    return IPAddress();
  }
  return IPAddress(localIp[0] | ~subnet[0], localIp[1] | ~subnet[1],
                   localIp[2] | ~subnet[2], localIp[3] | ~subnet[3]);
}

bool udpFrameReady = false;
RleEntry rle[RLE_GRP_MAP_SIZE];
uint8_t numRleEntries = 0;
bool rleTableValid = false;
uint16_t cachedRleTotalPhys = 0;
uint8_t cachedRleFrameNum = 0;
bool currentFrameValid = false;
uint8_t lastProcessedChunkNum = 0;
uint8_t lastChunkFrame = 0;
// cumulative tables for O(1)/O(log) RLE lookups: rebuilt by rleBuildCumTables() at every site that writes rle[]
uint16_t rleCumCount[RLE_GRP_MAP_SIZE + 1];
uint16_t rleCumPhys[RLE_GRP_MAP_SIZE + 1];

/**
 * Parse UDP packet
 */
void NetManager::getUDPStream() {
  yield();
  if (!servingWebPages) {
    uint8_t packetsProcessed = 0;
    bool packetLimitReached = false;

    // Drain the UDP queue before showing LEDs. If the sender is faster than ledShow(),
    // older frames can pile up here; consuming them first lets us keep the latest frame.
    int len;
    while ((len = UDP.readPacket(packet, sizeof(packet) - 1)) >= 0) {
      //Serial.printf("UDP packet size: %d - > Free heap: %d, Max block: %d\n", len, ESP.getFreeHeap(), ESP.getMaxFreeBlockSize());
      if (effect == Effect::GlowWormWifi && len > 20) {
        packet[len] = '\0';
        fromUDPStreamToStrip(packet);
      }
      packetsProcessed++;
      if (packetsProcessed >= UDP_MAX_PACKETS_PER_LOOP) {
        packetLimitReached = true;
        break;
      }
      yield();
    }

    // Show only after the queue has been drained. If the packet cap was reached,
    // we are still behind, so drop this ready frame and continue catching up next loop.
    if (udpFrameReady && !packetLimitReached) {
      framerateCounter++;
      ledManager.ledShow();
      udpFrameReady = false;
    } else if (packetLimitReached) {
      udpFrameReady = false;
    }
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

/**
 * Parse a "DPsoftwareGRP,<numLedsPhysical>,<numRleEntries>,<count1>x<size1>,...,<frameNum>" packet
 * and cache the RLE table for use by fromUDPStreamToStrip().
 * @param saveptr strtok_r state, already positioned after "DPsoftwareGRP"
 */
void NetManager::parseRleGroupMap(char* saveptr) {
  char delimiters[] = ",";
  char* ptrAtoi;

  char* ptr = strtok_r(nullptr, delimiters, &saveptr);
  if (!ptr) { rleTableValid = false; return; }
  uint16_t numLedsPhysical = strtoul(ptr, &ptrAtoi, 10);

  ptr = strtok_r(nullptr, delimiters, &saveptr);
  if (!ptr) { rleTableValid = false; return; }
  uint8_t entries = strtoul(ptr, &ptrAtoi, 10);
  if (entries > RLE_GRP_MAP_SIZE) {
    rleTableValid = false;
    Serial.println(F("RLE group map too big"));
    return;
  }

  for (uint8_t idx = 0; idx < entries; idx++) {
    ptr = strtok_r(nullptr, delimiters, &saveptr);
    if (!ptr) { rleTableValid = false; return; }
    char* xPtr = strchr(ptr, 'x');
    if (!xPtr) { rleTableValid = false; return; }
    *xPtr = '\0';
    rle[idx].count = strtoul(ptr, &ptrAtoi, 10);
    rle[idx].size = strtoul(xPtr + 1, &ptrAtoi, 10);
  }
  // rebuild cumulative tables; totalPhys comes from them
  rleBuildCumTables(rle, entries, rleCumCount, rleCumPhys);
  uint16_t totalPhys = rleTotalPhys(rleCumPhys, entries);

  if (totalPhys != numLedsPhysical) {
    rleTableValid = false;
    Serial.println(F("RLE group map total physical size mismatch"));
    return;
  }

  ptr = strtok_r(nullptr, delimiters, &saveptr); // frameNum
  if (!ptr) { rleTableValid = false; return; }
  cachedRleFrameNum = strtoul(ptr, &ptrAtoi, 10);

  numRleEntries = entries;
  cachedRleTotalPhys = totalPhys;
  rleTableValid = true;
}

/**
 * Get data from the stream and send to the strip
 * @param payload stream data
 */
void NetManager::fromUDPStreamToStrip(char (&payload)[UDP_MAX_BUFFER_SIZE]) {
  uint32_t myLeds;
  char delimiters[] = ",";
  char* ptr;
  char* saveptr;
  char* ptrAtoi;

  ptr = strtok_r(payload, delimiters, &saveptr);
  if (!ptr) return;

  if (strcmp(ptr, "DPsoftwareGRP") == 0) {
    // A group map belongs to a new frame sequence; do not show a pending older frame.
    udpFrameReady = false;
    parseRleGroupMap(saveptr);
    return;
  }
  if (strcmp(ptr, "DPsoftware") != 0) return;

  lastUdpMsgReceived = millis();

  // Header
  ptr = strtok_r(nullptr, delimiters, &saveptr);
  uint16_t numLedFromLuciferin = strtoul(ptr, &ptrAtoi, 10);

  ptr = strtok_r(nullptr, delimiters, &saveptr);
  uint8_t audioBrightness = strtoul(ptr, &ptrAtoi, 10);
  if (brightness != audioBrightness && !Globals::isLdrEnabled()) {
    brightness = audioBrightness;
  }

  ptr = strtok_r(nullptr, delimiters, &saveptr);
  uint8_t chunkTot = strtoul(ptr, &ptrAtoi, 10);

  ptr = strtok_r(nullptr, delimiters, &saveptr);
  uint8_t chunkNum = strtoul(ptr, &ptrAtoi, 10);

  ptr = strtok_r(nullptr, delimiters, &saveptr);
  uint8_t incomingFrameNum = strtoul(ptr, &ptrAtoi, 10);

  ptr = strtok_r(nullptr, delimiters, &saveptr);
  bool rleInline = (strcmp(ptr, "1") == 0);

  ptr = strtok_r(nullptr, delimiters, &saveptr); // numRleEntries (se inline) oppure primo colore

  if (chunkNum == 0) {
    // A new frame starts here. Any previous complete-but-not-shown frame is now stale.
    udpFrameReady = false;
    if (rleInline) {
      numRleEntries = strtoul(ptr, &ptrAtoi, 10);
      if (numRleEntries > RLE_GRP_MAP_SIZE) {
        currentFrameValid = false;
        Serial.println(F("RLE group map too big"));
        return;
      }
      ptr = strtok_r(nullptr, delimiters, &saveptr);

      uint8_t idx = 0;
      while (idx < numRleEntries && ptr != nullptr) {
        char* xPtr = strchr(ptr, 'x');
        if (!xPtr) break;
        *xPtr = '\0';
        rle[idx].count = strtoul(ptr, &ptrAtoi, 10);
        rle[idx].size = strtoul(xPtr + 1, &ptrAtoi, 10);
        idx++;
        ptr = strtok_r(nullptr, delimiters, &saveptr);
      }
      if (idx != numRleEntries) {
        currentFrameValid = false;
        Serial.println(F("RLE group map too short"));
        return;
      }
      // rebuild cumulative tables; totalPhys comes from them
      rleBuildCumTables(rle, numRleEntries, rleCumCount, rleCumPhys);
      uint16_t totalPhys = rleTotalPhys(rleCumPhys, numRleEntries);
      if (totalPhys != numLedFromLuciferin) {
        currentFrameValid = false;
        Serial.println(F("RLE group map total physical size mismatch"));
        return;
      }
      rleTableValid = true;
      cachedRleTotalPhys = totalPhys;
      cachedRleFrameNum = incomingFrameNum;
    } else {
      // RLE map received on a separate packet (DPsoftwareGRP)
      if (!rleTableValid
          || cachedRleTotalPhys != numLedFromLuciferin
          || cachedRleFrameNum != incomingFrameNum) {
        currentFrameValid = false;
        Serial.println(F("RLE group map not valid"));
        return;
      }
      // ptr punta già al primo colore
    }

    currentFrameValid = true;
    lastChunkFrame = incomingFrameNum;
    lastProcessedChunkNum = 0;
  }
  else {
    if (!currentFrameValid
        || incomingFrameNum != lastChunkFrame
        || chunkNum != lastProcessedChunkNum + 1) {
      currentFrameValid = false;
      udpFrameReady = false;
      Serial.println(F("Frame out of order"));
      return;
    }
    lastProcessedChunkNum = chunkNum;
  }

  // No led fallback
  if (numLedFromLuciferin == 0) {
    effect = Effect::solid;
    currentFrameValid = false;
    Serial.println(F("No LEDs in frame"));
    return;
  }

  // Update LED number
  if (ledManager.dynamicLedNum != numLedFromLuciferin) {
    LedManager::setNumLed(numLedFromLuciferin);
    ledManager.initLeds();
  }

  // Calculate offset for this chunk
  uint16_t colorIndex = UDP_CHUNK_SIZE * chunkNum;
  if (colorIndex >= numLedFromLuciferin) return;

  uint16_t physIndex = rleComputePhysOffset(rle, rleCumCount, rleCumPhys, numRleEntries, colorIndex);

  // Set the colors
  while (ptr != nullptr) {
    myLeds = strtoul(ptr, &ptrAtoi, 10);

    uint8_t r = (myLeds >> 16) & 0xFF;
    uint8_t g = (myLeds >> 8) & 0xFF;
    uint8_t b = (myLeds >> 0) & 0xFF;

    uint8_t groupSize = rleGetGroupSize(rle, rleCumCount, numRleEntries, colorIndex);

    for (uint8_t rep = 0; rep < groupSize; rep++) {
      if (physIndex >= ledManager.dynamicLedNum) {
        break;
      }
      if (ldrInterval != 0 && Globals::isLdrEnabled() && ldrReading && ldrTurnOff) {
        ledManager.setPixelColor(physIndex, 0, 0, 0);
      }
      else {
        ledManager.setPixelColor(physIndex, r, g, b);
      }
      physIndex++;
    }

    colorIndex++;
    ptr = strtok_r(nullptr, delimiters, &saveptr);
  }

  // Show after the last chunk has been received
  if (effect != Effect::solid && chunkNum == chunkTot - 1) {
    lastStream = millis();
    // Defer ledShow() to getUDPStream(), after queued packets have been drained.
    // This keeps latency low when Firefly sends more FPS than the strip can display.
    udpFrameReady = true;
    currentFrameValid = false;
  }
}

#ifdef TARGET_GLOWWORMLUCIFERINFULL

#if defined(ARDUINO_ARCH_ESP32)
namespace {
constexpr char wifiDisabledKey[] = "wifiDisabled";
bool ethernetOnly = false;

bool isEthernetDeviceSupported(int device) {
#if CONFIG_IDF_TARGET_ESP32
  if (device >= 1 && device <= 9) return true;
#endif
  return device >= spiStartIdx && device <= spiStartIdx + 2;
}

void maintainEthernetConnection() {
  static unsigned long lastWatchdogReset = 0;
  const unsigned long now = millis();
  if (now - lastWatchdogReset >= DELAY_500) {
    lastWatchdogReset = now;
    esp_task_wdt_reset();
  }

  static IPAddress lastIp(0, 0, 0, 0);
  const IPAddress ip = ETH.connected() && ETH.hasIP() ? ETH.localIP() : IPAddress(0, 0, 0, 0);
  ethConnected = static_cast<uint32_t>(ip) != 0;
  if (ip != lastIp) {
    microcontrollerIP = ip.toString();
    lastIp = ip;
  }

  static bool servicesStarted = false;
  if (!servicesStarted) {
    if (!ethConnected) return;
    BootstrapManager::initMqttOta(NetManager::callback);
    servicesStarted = true;
  }
  ArduinoOTA.handle();
  if (!mqttIP.isEmpty()) {
    static QueueManager queue;
    queue.queueLoop(NetManager::manageDisconnections, NetManager::manageQueueSubscription,
                    NetManager::manageHardwareButton);
  }
}
} // namespace

void NetManager::loadNetworkPreferences() {
  const JsonDocument settings = BootstrapManager::readLittleFS(F("setup.json"));
  const int device = settings[F("ethd")].as<int>();
  ethernetOnly = settings[wifiDisabledKey] == true && isEthernetDeviceSupported(device);
  if (!ethernetOnly || !WifiManager::isWifiConfigured()) return;

  // Use the saved network configuration even if the build has default Wi-Fi credentials.
  ethd = device;
  if (ethd == spiStartIdx) {
    mosi = settings[F("mosi")].as<int8_t>();
    miso = settings[F("miso")].as<int8_t>();
    sclk = settings[F("sclk")].as<int8_t>();
    cs = settings[F("cs")].as<int8_t>();
  }
  deviceName = Helpers::getValue(settings[F("deviceName")]).substring(0, DEVICE_NAME_MAX_LEN);
  microcontrollerIP = Helpers::getValue(settings[F("microcontrollerIP")]);
  qsid = Helpers::getValue(settings[F("qsid")]);
  qpass = Helpers::getValue(settings[F("qpass")]);
  mqttIP = Helpers::getValue(settings[F("mqttIP")]);
  mqttPort = Helpers::getValue(settings[F("mqttPort")]);
  mqttuser = Helpers::getValue(settings[F("mqttuser")]);
  mqttpass = Helpers::getValue(settings[F("mqttpass")]);
  additionalParam = Helpers::getValue(settings[F("additionalParam")]);
  const String savedOtaPassword = Helpers::getValue(settings[F("OTApass")]);
  if (!savedOtaPassword.isEmpty()) OTApass = savedOtaPassword;
}

bool NetManager::wifiDisabled() {
  return ethernetOnly;
}

void NetManager::startEthernetOnly() {
  WiFi.mode(WIFI_OFF);

  // Preserve the device identifier used by Firefly even with the Wi-Fi radio off.
  uint8_t mac[6];
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
    char address[18];
    snprintf(address, sizeof(address), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    MAC = address;
  }

  Network.onEvent([](arduino_event_id_t) { ETH.setHostname(deviceName.c_str()); }, ARDUINO_EVENT_ETH_START);
  EthManager::connectToEthernet(ethd, mosi, miso, sclk, cs);
  IPAddress ip;
  dhcpInUse = !ip.fromString(microcontrollerIP) || ip.type() != IPv4 || static_cast<uint32_t>(ip) == 0;
  if (!dhcpInUse) {
    IPAddress gateway, subnet, dns;
    gateway.fromString(IP_GATEWAY);
    subnet.fromString(IP_SUBNET);
    dns.fromString(IP_DNS);
    ETH.config(ip, gateway, subnet, dns);
  }

  isConfigFileOk = true;
  esp_task_wdt_config_t watchdog = {.timeout_ms = 3000, .trigger_panic = true};
  esp_task_wdt_init(&watchdog);
  esp_task_wdt_add(nullptr);
#if CONFIG_IDF_TARGET_ESP32C3 || CONFIG_IDF_TARGET_ESP32C6 || CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32S2 || CONFIG_IDF_TARGET_ESP32S3
  Serial.setTxTimeoutMs(0);
#endif
}
#endif

/**
 * MANAGE WIFI AND MQTT DISCONNECTION
 */
void NetManager::manageDisconnections() {
  Serial.print(F("managing disconnections..."));
  bool wifiReconnecting = wifiReconnectAttemp > 10;
  bool mqttReconnecting = mqttReconnectAttemp > 10;
  static int lastWifiReconnectAttempt = 0;
  static int lastMqttReconnectAttempt = 0;

  // Start a new timer only when a new reconnect cycle begins.
  if ((wifiReconnecting && lastWifiReconnectAttempt <= 10)
    || (mqttReconnecting && lastMqttReconnectAttempt <= 10)
    || (wifiReconnecting && wifiReconnectAttemp < lastWifiReconnectAttempt)
    || (mqttReconnecting && mqttReconnectAttemp < lastMqttReconnectAttempt)) {
    disconnectionTime = millis();
  }

  if (apState == 0 && (wifiReconnecting || mqttReconnecting) && millis() - disconnectionTime > secondsBeforeReset) {
    disconnectionTime = millis();
    ledManager.stateOn = true;
    effect = Effect::solid;
    apState = 10;
    String ap = bootstrapManager.readValueFromFile(AP_FILENAME, AP_PARAM);
    if ((ap.isEmpty() || ap == ERROR) || (!ap.isEmpty() && ap != ERROR && ap.toInt() != 10)) {
      JsonDocument asDoc;
      asDoc[AP_PARAM] = 10;
      BootstrapManager::writeToLittleFS(asDoc, AP_FILENAME);
    }
    LedManager::manageBuiltInLed(255, 0, 0);
    LedManager::setColorLoop(255, 0, 0);
  }
  if ((wifiReconnecting || mqttReconnecting) && millis() - disconnectionTime > secondsBeforeReset * 3) {
    LedManager::setColorLoop(0, 0, 0);
  }

  lastWifiReconnectAttempt = wifiReconnectAttemp;
  lastMqttReconnectAttempt = mqttReconnectAttemp;
}

/**
 * MQTT SUBSCRIPTIONS
 */
void NetManager::manageQueueSubscription() {
  // Note: Add another topic subscription can cause performance issues on ESP8266
  // Double check it with 60FPS, 100 LEDs, with MQTT enabled.
  BootstrapManager::subscribe(netManager.lightSetTopic.c_str(), 1);
  BootstrapManager::subscribe(netManager.cmndReboot.c_str());
  BootstrapManager::subscribe(netManager.updateStateTopic.c_str());
  BootstrapManager::subscribe(netManager.firmwareConfigTopic.c_str());
  BootstrapManager::subscribe(netManager.effectToGw.c_str());
  // TODO remove subscription to topic that doesn't need MQTT, some topics can be managed via HTTP only
  BootstrapManager::subscribe(netManager.streamTopic.c_str(), 0);
  BootstrapManager::subscribe(netManager.unsubscribeTopic.c_str());
  BootstrapManager::publish(netManager.helloTopic.c_str(), Helpers::string2char(F("HELLO")), true);
  apFileRead = false;
}

/**
 * Unsubscribe from the default MQTT topic
 */
void NetManager::swapTopicUnsubscribe() {
  // No firmwareConfigTopic unsubscribe because that topic needs MAC, no need to swap topic
  BootstrapManager::unsubscribe(netManager.lightSetTopic.c_str());
  BootstrapManager::unsubscribe(netManager.effectToGw.c_str());
  BootstrapManager::unsubscribe(netManager.streamTopic.c_str());
  BootstrapManager::unsubscribe(netManager.cmndReboot.c_str());
  BootstrapManager::unsubscribe(netManager.updateStateTopic.c_str());
  BootstrapManager::unsubscribe(netManager.unsubscribeTopic.c_str());
}

/**
 * Swap MQTT topi with the custom one
 * @param customtopic custom MQTT topic to use, received by Firefly Luciferin
 */
void NetManager::swapTopicReplace(const String& customtopic) {
  // No firmwareConfigTopic unsubscribe because that topic needs MAC, no need to swap topic
  netManager.lightStateTopic.replace(netManager.BASE_TOPIC, customtopic);
  netManager.effectToGw.replace(netManager.BASE_TOPIC, customtopic);
  netManager.effectToFw.replace(netManager.BASE_TOPIC, customtopic);
  netManager.updateStateTopic.replace(netManager.BASE_TOPIC, customtopic);
  netManager.updateResultStateTopic.replace(netManager.BASE_TOPIC, customtopic);
  netManager.lightSetTopic.replace(netManager.BASE_TOPIC, customtopic);
  netManager.baseStreamTopic.replace(netManager.BASE_TOPIC, customtopic);
  netManager.streamTopic.replace(netManager.BASE_TOPIC, customtopic);
  netManager.unsubscribeTopic.replace(netManager.BASE_TOPIC, customtopic);
  netManager.cmndReboot.replace(netManager.BASE_TOPIC, customtopic);
  netManager.helloTopic.replace(netManager.BASE_TOPIC, customtopic);
}

/**
 * Subscribe to custom MQTT topic
 */
void NetManager::swapTopicSubscribe() {
  // No firmwareConfigTopic unsubscribe because that topic needs MAC, no need to swap topic
  BootstrapManager::subscribe(netManager.lightSetTopic.c_str(), 1);
  BootstrapManager::subscribe(netManager.effectToGw.c_str());
  BootstrapManager::subscribe(netManager.streamTopic.c_str(), 0);
  BootstrapManager::subscribe(netManager.cmndReboot.c_str());
  BootstrapManager::subscribe(netManager.updateStateTopic.c_str());
  BootstrapManager::subscribe(netManager.unsubscribeTopic.c_str());
}

/**
 * List on HTTP GET
 */
void NetManager::listenOnHttpGet() {
  server.on(F("/"), []() {
    stopUDP();
    server.send_P(200, PSTR("text/html"), settingsPage, sizeof(settingsPage) - 1);
    startUDP();
  });
  server.on(F("/prefs"), [this]() {
    // All fields are bounded (ffeffect clamped to FFEFFECT_MAX_LEN at every write site),
    // so the fixed buffer cannot overflow: same style as the GlowWorm branch of sendStatus
#ifdef NET_MANAGER_JSON_BUFFERS_ON_STACK
    char jsonPrefs[512]{};
#endif
    size_t len = 0;
    jsonAppend(jsonPrefs, sizeof(jsonPrefs), len,
               "{\"VERSION\":\"%s\",\"cp\":\"%d,%d,%d\",\"toggle\":\"%s\",\"effect\":\"%s\","
               "\"ffeffect\":\"%s\",\"whiteTemp\":\"%d\",\"brightness\":\"%d\",\"wifi\":\"%d\"",
               VERSION, (int) ledManager.red, (int) ledManager.green, (int) ledManager.blue,
               ledManager.stateOn ? "1" : "0", Globals::effectToString(effect),
               ffeffect.c_str(), (int) whiteTempInUse, (int) brightness,
               (int) BootstrapManager::getWifiQuality());
    if (ethConnected) {
      jsonAppend(jsonPrefs, sizeof(jsonPrefs), len, ",\"eth\":\"1\"");
    }
    jsonAppend(jsonPrefs, sizeof(jsonPrefs), len, ",\"framerate\":\"%.2f\",\"autosave\":\"%s\"",
               maxFramerate(), autoSave ? "1" : "0");
    if (Globals::isLdrEnabled()) {
      jsonAppend(jsonPrefs, sizeof(jsonPrefs), len, ",\"ldr\":\"%d\"", (int) Globals::ldrPercent());
    }
#if defined(ARDUINO_ARCH_ESP32)
    // /prefs and the boot log report the numeric ESP-IDF esp_reset_reason_t value.
    // Availability depends on the chip.
    //  0 ESP_RST_UNKNOWN    Reset cause could not be determined
    //  1 ESP_RST_POWERON    Power-on reset
    //  2 ESP_RST_EXT        Reset through an external pin
    //  3 ESP_RST_SW         Software restart via esp_restart()
    //  4 ESP_RST_PANIC      Reset after an exception or panic
    //  5 ESP_RST_INT_WDT    Interrupt watchdog timeout
    //  6 ESP_RST_TASK_WDT   Task watchdog timeout
    //  7 ESP_RST_WDT        Another watchdog triggered
    //  8 ESP_RST_DEEPSLEEP  Wake from deep sleep
    //  9 ESP_RST_BROWNOUT   Supply voltage dropped below the brownout threshold
    // 10 ESP_RST_SDIO       Reset over SDIO
    // 11 ESP_RST_USB        Reset by the USB peripheral
    // 12 ESP_RST_JTAG       Reset via JTAG
    // 13 ESP_RST_EFUSE      Reset due to an eFuse error
    // 14 ESP_RST_PWR_GLITCH Power supply glitch detected
    // 15 ESP_RST_CPU_LOCKUP CPU lockup due to a double exception
    jsonAppend(jsonPrefs, sizeof(jsonPrefs), len,
               ",\"resetReason\":%d,\"uptimeSeconds\":%lu",
               static_cast<int>(esp_reset_reason()), static_cast<unsigned long>(esp_timer_get_time() / 1000000));
    const auto mqttWriteTimeouts = espClient.writeTimeouts();
    if (mqttWriteTimeouts > 0) {
      jsonAppend(jsonPrefs, sizeof(jsonPrefs), len, ",\"mqttWriteTimeouts\":%lu",
                 static_cast<unsigned long>(mqttWriteTimeouts));
    }
    // Internal chip temperature in Celsius; keep /prefs available if the sensor fails.
    const float chipTemp = temperatureRead();
    if (std::isfinite(chipTemp)) {
      jsonAppend(jsonPrefs, sizeof(jsonPrefs), len, ",\"temp\":\"%.2f\"", chipTemp);
    } else {
      jsonAppend(jsonPrefs, sizeof(jsonPrefs), len, ",\"temp\":null");
    }
#endif
    if (!mqttConnected && mqttIP.length() > 0) {
      jsonAppend(jsonPrefs, sizeof(jsonPrefs), len, ",\"mqttError\":\"1\"");
    }
    jsonAppend(jsonPrefs, sizeof(jsonPrefs), len, "}");
    server.send(200, F("application/json"), String(jsonPrefs));
  });
  server.on(F("/getLdr"), [this]() {
#ifdef NET_MANAGER_JSON_BUFFERS_ON_STACK
    char jsonPrefs[512]{};
#endif
    size_t len = 0;
    bool ok = jsonAppend(jsonPrefs, sizeof(jsonPrefs), len,
                         "{\"ldrEnabled\":\"%s\",\"ldrInterval\":\"%d\",\"ldrTurnOff\":\"%s\","
                         "\"ldrMin\":\"%d\",\"relayPin\":\"%d\",\"relInv\":\"%s\",\"sbPin\":\"%d\","
                         "\"ldrPin\":\"%d\",\"ledBuiltin\":\"%d\",\"ldrMax\":\"%d\"",
                         ldrEnabled ? "1" : "0", (int) ldrInterval,
                         ldrTurnOff ? "1" : "0", (int) ldrMin, (int) relayPin,
                         relInv ? "1" : "0", (int) sbPin, (int) ldrPin, (int) ledBuiltin,
                         ldrEnabled ? Globals::ldrPercent() : 0);
    if (ok && !mqttConnected && mqttIP.length() > 0) {
      ok = jsonAppend(jsonPrefs, sizeof(jsonPrefs), len, ",\"mqttError\":\"1\"");
    }
    if (ok) {
      ok = jsonAppend(jsonPrefs, sizeof(jsonPrefs), len, "}");
    }
    if (ok) {
      server.send(200, F("application/json"), String(jsonPrefs));
    } else {
      server.send(500, F("application/json"), String("{\"error\":\"buffer overflow\"}"));
    }
  });
  server.on(F("/setldr"), []() {
    stopUDP();
    server.send_P(200, PSTR("text/html"), setLdrPage, sizeof(setLdrPage) - 1);
    startUDP();
  });
  server.on(F("/setAutoSave"), []() {
    stopUDP();
    autoSave = server.arg(F("autosave")).toInt();
    JsonDocument asDoc;
    asDoc[F("autosave")] = autoSave;
    BootstrapManager::writeToLittleFS(asDoc, AUTO_SAVE_FILENAME);
    delay(20);
    server.send(200, F("text/html"), F("Stored"));
    startUDP();
  });
  server.on(F("/ldr"), []() {
    httpCallback(processLDR);
  });
  server.on(("/" + netManager.lightSetTopic).c_str(), []() {
    httpCallback(nullptr);
    setLeds();
    setColor();
  });
  server.on(F("/set"), []() {
    httpCallback(nullptr);
    setLeds();
    setColor();
  });
  server.on(("/" + netManager.cmndReboot).c_str(), []() {
    httpCallback(processGlowWormLuciferinRebootCmnd);
  });
  server.on(("/" + netManager.updateStateTopic).c_str(), []() {
    httpCallback(processUpdate);
  });
  server.on(("/" + netManager.unsubscribeTopic).c_str(), []() {
    httpCallback(processUnSubscribeStream);
  });
  server.on(("/" + netManager.firmwareConfigTopic).c_str(), []() {
    httpCallback(processFirmwareConfig);
  });
  server.on(F("/setip"), [this]() {
    httpCallback(processSetIp);
  });
#ifdef GLOW_WORM_MATTER
  MatterManager::registerHttpHandlers();
#endif
  server.onNotFound([]() {
    server.send(404, F("text/plain"), ("Glow Worm Luciferin: Uri not found ") + server.uri());
  });
  manageAPSetting(false);

  server.begin();
}

/**
 * Manage AP Settings
 */
void NetManager::manageAPSetting(bool isSettingRoot) {
  if (isSettingRoot) {
    server.on(F("/"), []() {
      server.send_P(200, PSTR("text/html"), setSettingsPageOffline, sizeof(setSettingsPageOffline) - 1);
    });
  }
  else {
    server.on(F("/setsettings"), []() {
      stopUDP();
      server.send_P(200, PSTR("text/html"), setSettingsPage, sizeof(setSettingsPage) - 1);
      startUDP();
    });
  }
  server.on(F("/getsettings"), []() {
    stopUDP();
    String prefsData;
    prefsData.reserve(200);
    prefsData = F("{\"deviceName\":\"");
    prefsData += deviceName;
    prefsData += F("\",\"dhcp\":\"");
    prefsData += dhcpInUse;
    prefsData += F("\",\"ip\":\"");
    prefsData += microcontrollerIP;
    prefsData += F("\",\"dhcp\":\"");
    prefsData += dhcpInUse;
    prefsData += F("\",\"ethd\":\"");
    prefsData += ethd;
    prefsData += F("\"");
#if defined(ARDUINO_ARCH_ESP32)
    prefsData += wifiDisabled() ? F(",\"wifiDisabled\":true") : F(",\"wifiDisabled\":false");
#if CONFIG_IDF_TARGET_ESP32
    prefsData += F(",\"ethRmii\":true");
#else
    prefsData += F(",\"ethRmii\":false");
#endif
#endif
    prefsData += F(",\"mqttuser\":\"");
    prefsData += mqttuser;
    prefsData += F("\",\"mqttIp\":\"");
    prefsData += mqttIP;
    prefsData += F("\",\"mqttpass\":\"");
    prefsData += mqttpass;
    prefsData += F("\",\"mqttPort\":\"");
    prefsData += mqttPort;
    prefsData += F("\",\"mqttTopic\":\"");
    prefsData += netManager.topicInUse;
    prefsData += F("\",\"lednum\":\"");
    prefsData += ledManager.dynamicLedNum;
    prefsData += F("\",\"gpio\":\"");
    prefsData += gpioInUse;
    prefsData += F("\",\"gpioClock\":\"");
    prefsData += gpioClockInUse;
    prefsData += F("\",\"colorMode\":\"");
    prefsData += colorMode;
    prefsData += F("\",\"colorOrder\":\"");
    prefsData += colorOrder;
    prefsData += F("\",\"br\":\"");
    prefsData += baudRateInUse;
    prefsData += F("\",\"ssid\":\"");
    prefsData += qsid.c_str();
    if (!mqttConnected && mqttIP.length() > 0) {
      prefsData += F("\",\"mqttError\":\"");
      prefsData += !mqttConnected;
    }
#if defined(ARDUINO_ARCH_ESP32)
    if (ethd >= spiStartIdx) {
      if (ethd == spiStartIdx) {
        prefsData += F("\",\"mosi\":\"");
        prefsData += mosi;
        prefsData += F("\",\"miso\":\"");
        prefsData += miso;
        prefsData += F("\",\"sclk\":\"");
        prefsData += sclk;
        prefsData += F("\",\"cs\":\"");
        prefsData += cs;
      }
    }
#endif
#ifdef GLOW_WORM_MATTER
    prefsData += F("\",\"matter\":true}");
#else
    prefsData += F("\"}");
#endif
    server.send(200, F("application/json"), prefsData);
    startUDP();
  });
  server.on(F("/setting"), []() {
    stopUDP();
    bootstrapManager.jsonDoc.clear();
    String payload = server.arg(F("payload"));
    bootstrapManager.parseHttpMsg(payload, payload.length());
    if (!processFirmwareConfigWithReboot()) startUDP();
  });
}

/**
 * Set color
 */
void NetManager::setColor() {
  if (ledManager.stateOn) {
    LedManager::setColor(map(ledManager.red, 0, 255, 0, brightness), map(ledManager.green, 0, 255, 0, brightness),
                         map(ledManager.blue, 0, 255, 0, brightness));
  }
  else {
    LedManager::setColor(0, 0, 0);
  }
}

/**
 * Set LEDs state, used by HTTP and MQTT requests
 */
void NetManager::setLeds() {
  setLeds(bootstrapManager.jsonDoc);
}

void NetManager::setLeds(JsonDocument &command) {
  String requestedEffect = command[F("effect")];
  ffeffect = command[F("effect")].as<String>().substring(0, FFEFFECT_MAX_LEN);
  if (requestedEffect == F("GlowWormWifi") || requestedEffect.indexOf("Music") > -1 || requestedEffect.indexOf("Bias") > -1) {
    command[F("effect")].set(F("GlowWormWifi"));
    requestedEffect = "GlowWormWifi";
  }
  processJson(command);
  if (mqttIP.length() > 0) {
    if (requestedEffect == F("GlowWormWifi")) {
      BootstrapManager::publish(netManager.effectToFw.c_str(), ffeffect.c_str(), false);
    }
    else {
      if (ledManager.stateOn) {
        BootstrapManager::publish(netManager.effectToFw.c_str(), ffeffect.c_str(), false);
      }
      else {
        BootstrapManager::publish(netManager.effectToFw.c_str(), OFF_CMD.c_str(), false);
      }
      framerate = framerateCounter = 0;
    }
  }
  else {
#if defined(ESP8266)
    if (netManager.remoteIpForUdp.isSet()) {
#elif defined(ARDUINO_ARCH_ESP32)
    if (!netManager.remoteIpForUdp.toString().equals(F("0.0.0.0"))) {
#endif
      if (requestedEffect == F("GlowWorm") || requestedEffect == F("GlowWormWifi")) {
        netManager.broadcastUDP.sendText(netManager.remoteIpForUdp, UDP_BROADCAST_PORT, ffeffect.c_str());
      }
      else {
        netManager.broadcastUDP.sendText(netManager.remoteIpForUdp, UDP_BROADCAST_PORT, F("{\"state\":\"ON\",\"startStopInstances\":\"STOP\"}"));
        framerate = framerateCounter = 0;
      }
    }
  }
}

/**
 * Stop UDP broadcast while serving pages
 */
void NetManager::stopUDP() {
  netManager.UDP.stop();
  netManager.servingWebPages = true;
  delay(10);
}

/*
 * Start UDP broadcast while serving pages
 */
void NetManager::startUDP() {
  delay(10);
  netManager.servingWebPages = false;
  netManager.UDP.begin(UDP_PORT);
}

/**
 * MANAGE HARDWARE BUTTON
 */
void NetManager::manageHardwareButton() {
  // no hardware button at the moment
}

/**
 * START CALLBACK
 * @param topic MQTT topic
 * @param payload MQTT payload
 * @param length MQTT message length
 */
void NetManager::callback(char* topic, byte* payload, unsigned int length) {
  if (netManager.streamTopic.equals(topic)) {
    if (effect == Effect::GlowWormWifi) {
      fromMqttStreamToStrip(reinterpret_cast<char*>(payload));
    }
  }
  else {
    bootstrapManager.jsonDoc.clear();
    bootstrapManager.parseQueueMsg(topic, payload, length);
    if (netManager.cmndReboot.equals(topic)) {
      processGlowWormLuciferinRebootCmnd();
    }
    else if (netManager.lightSetTopic.equals(topic)) {
      processJson();
    }
    else if (netManager.effectToGw.equals(topic)) {
      setLeds();
    }
    else if (netManager.updateStateTopic.equals(topic)) {
      processMqttUpdate();
    }
    else if (netManager.firmwareConfigTopic.equals(topic)) {
      processFirmwareConfig();
    }
    else if (netManager.unsubscribeTopic.equals(topic)) {
      processUnSubscribeStream();
    }
    if (ledManager.stateOn) {
      LedManager::setColor(map(ledManager.red, 0, 255, 0, brightness), map(ledManager.green, 0, 255, 0, brightness),
                           map(ledManager.blue, 0, 255, 0, brightness));
    }
    else {
      LedManager::setColor(0, 0, 0);
    }
  }
}

/**
 * Execute callback from HTTP payload
 * @param callback to execute using HTTP payload
 */
void NetManager::httpCallback(bool (*callback)()) {
  bootstrapManager.jsonDoc.clear();
  String payload = server.arg(F("payload"));
  bootstrapManager.parseHttpMsg(payload, payload.length());
  if (callback != nullptr) {
    callback();
    netManager.setColor();
  }
  server.send(200, F("text/plain"), F("OK"));
}

/**
 * Get data from the stream and send to the strip
 * @param payload stream data
 */
void NetManager::fromMqttStreamToStrip(char* payload) {
  uint32_t myLeds;
  char delimiters[] = ",";
  char* ptr;
  char* saveptr;
  char* ptrAtoi;

  uint16_t index = 0;
  ptr = strtok_r(payload, delimiters, &saveptr);
  if (ptr == nullptr) {
    return;
  }
  uint16_t numLedFromLuciferin = strtoul(ptr, &ptrAtoi, 10);
  ptr = strtok_r(nullptr, delimiters, &saveptr);
  if (ptr == nullptr) {
    return;
  }
  uint8_t audioBrightness = strtoul(ptr, &ptrAtoi, 10);
  ptr = strtok_r(nullptr, delimiters, &saveptr);
  if (brightness != audioBrightness && !Globals::isLdrEnabled()) {
    brightness = audioBrightness;
  }
  if (numLedFromLuciferin == 0) {
    effect = Effect::solid;
  }
  else {
    if (ledManager.dynamicLedNum != numLedFromLuciferin) {
      LedManager::setNumLed(numLedFromLuciferin);
      ledManager.initLeds();
    }
    // Bound the writes to the declared LED count; setPixelColor also guards its index
    while (ptr != nullptr && index < numLedFromLuciferin) {
      myLeds = strtoul(ptr, &ptrAtoi, 10);
      if (ldrInterval != 0 && Globals::isLdrEnabled() && ldrReading && ldrTurnOff) {
        ledManager.setPixelColor(index, 0, 0, 0);
      }
      else {
        ledManager.setPixelColor(index, (myLeds >> 16 & 0xFF), (myLeds >> 8 & 0xFF), (myLeds >> 0 & 0xFF));
      }
      index++;
      ptr = strtok_r(nullptr, delimiters, &saveptr);
    }
  }
  if (effect != Effect::solid) {
    framerateCounter++;
    lastStream = millis();
    ledManager.ledShow();
  }
}

/**
 * Process Firmware Configuration sent from Firefly Luciferin, this config requires reboot
 * @param json StaticJsonDocument
 * @return true if message is correctly processed
 */
bool NetManager::processFirmwareConfigWithReboot() {
  String deviceName = bootstrapManager.jsonDoc[F("deviceName")];
  String microcontrollerIP = bootstrapManager.jsonDoc[F("microcontrollerIP")];
  String mqttCheckbox = bootstrapManager.jsonDoc[F("mqttCheckbox")];
  String setSsid = bootstrapManager.jsonDoc[F("ssid")];
  String setEthd = bootstrapManager.jsonDoc[F("ethd")];

#if defined(ESP8266)
  setEthd = -1;
#endif
  String wifipwd = bootstrapManager.jsonDoc[F("wifipwd")];
  String mqttIP = bootstrapManager.jsonDoc[F("mqttIP")];
  String mqttPort = bootstrapManager.jsonDoc[F("mqttPort")];
  String mqttTopic = bootstrapManager.jsonDoc[F("mqttTopic")];
  String mqttuser = bootstrapManager.jsonDoc[F("mqttuser")];
  String mqttpass = bootstrapManager.jsonDoc[F("mqttpass")];
  String additionalParam = bootstrapManager.jsonDoc[F("additionalParam")];
  String gpioClockParam = bootstrapManager.jsonDoc[F("gpioClock")];
  String colorModeParam = bootstrapManager.jsonDoc[F("colorMode")];
  String colorOrderParam = bootstrapManager.jsonDoc[F("colorOrder")];
  String lednum = bootstrapManager.jsonDoc[F("lednum")];
  String br = bootstrapManager.jsonDoc[F("br")];
  JsonDocument doc;
  if (deviceName.length() > 0 &&
    ((mqttCheckbox == "false") || (mqttIP.length() > 0 && mqttPort.length() > 0 && mqttTopic.length() > 0))) {
    if (microcontrollerIP.length() == 0) {
      microcontrollerIP = "DHCP";
    }
    doc[F("ethd")] = bootstrapManager.jsonDoc[F("ethd")].isNull() ? String(ethd) : setEthd;

#if defined(ARDUINO_ARCH_ESP32)
    const int device = doc[F("ethd")].as<int>();
    if (device > 0 && !isEthernetDeviceSupported(device)) {
      server.sendHeader(F("Access-Control-Allow-Origin"), "*");
      server.send(400, F("text/plain"), F("Error: unsupported Ethernet device."));
      return false;
    }
    const JsonVariantConst disableWifi = bootstrapManager.jsonDoc[wifiDisabledKey];
    doc[wifiDisabledKey] = device > 0 && (disableWifi | wifiDisabled());
    if (device == spiStartIdx) {
      const auto &request = bootstrapManager.jsonDoc;
      doc[F("mosi")] = request[F("mosi")].isNull() ? mosi : request[F("mosi")].as<int>();
      doc[F("miso")] = request[F("miso")].isNull() ? miso : request[F("miso")].as<int>();
      doc[F("sclk")] = request[F("sclk")].isNull() ? sclk : request[F("sclk")].as<int>();
      doc[F("cs")] = request[F("cs")].isNull() ? cs : request[F("cs")].as<int>();
    }
#endif

    doc[F("deviceName")] = deviceName.substring(0, DEVICE_NAME_MAX_LEN);
    doc[F("microcontrollerIP")] = microcontrollerIP;
    doc[F("qsid")] = setSsid.isEmpty() ? qsid : setSsid;
    doc[F("qpass")] = wifipwd.isEmpty() ? qpass : wifipwd;
    doc[F("OTApass")] = OTApass;
    if (mqttCheckbox.equals("true")) {
      doc[F("mqttIP")] = mqttIP;
      doc[F("mqttPort")] = mqttPort;
      doc[F("mqttTopic")] = mqttTopic;
      doc[F("mqttuser")] = mqttuser;
      doc[F("mqttpass")] = mqttpass;
    }
    else {
      doc[F("mqttIP")] = "";
      doc[F("mqttPort")] = "";
      doc[F("mqttTopic")] = "";
      doc[F("mqttuser")] = "";
      doc[F("mqttpass")] = "";
    }
    doc[F("additionalParam")] = !bootstrapManager.jsonDoc[F("additionalParam")].isNull()
                                  ? additionalParam
                                  : String(gpioInUse);
  }
  else {
    server.sendHeader(F("Access-Control-Allow-Origin"), "*");
    server.send(404, F("text/plain"), F("Error: missing required fields."));
    return false;
  }

  // Keep the previous network configuration if the new one cannot be written.
  File jsonFile = LittleFS.open("/setup.tmp", FILE_WRITE);
  const bool written = jsonFile && !doc.overflowed() && serializeJson(doc, jsonFile) == measureJson(doc);
  jsonFile.close();
  server.sendHeader(F("Access-Control-Allow-Origin"), "*");
  if (!written || !LittleFS.rename("/setup.tmp", "/setup.json")) {
    LittleFS.remove("/setup.tmp");
    server.send(500, F("text/plain"), F("Error: could not save network settings."));
    return false;
  }
  server.send(200, F("text/plain"), F("Success: rebooting the microcontroller using your credentials."));
  delay(DELAY_200);
  if (!bootstrapManager.jsonDoc[F("lednum")].isNull()) {
    delay(DELAY_200);
    Serial.println(F("Saving lednum"));
    LedManager::setNumLed(lednum.toInt());
  }
  if (!bootstrapManager.jsonDoc[F("additionalParam")].isNull()) {
    delay(DELAY_200);
    Serial.println(F("Saving gpio"));
    Globals::setGpio(additionalParam.toInt());
  }
  if (!bootstrapManager.jsonDoc[F("gpioClock")].isNull()) {
    delay(DELAY_200);
    Serial.println(F("Saving gpio clock"));
    Globals::setGpioClock(gpioClockParam.toInt());
  }
  delay(DELAY_200);
  JsonDocument topicDoc;
  topicDoc[netManager.MQTT_PARAM] = mqttTopic;
  BootstrapManager::writeToLittleFS(topicDoc, netManager.TOPIC_FILENAME);
  if (!bootstrapManager.jsonDoc[F("colorMode")].isNull()) {
    delay(DELAY_200);
    ledManager.setColorMode(colorModeParam.toInt());
  }
  delay(DELAY_200);
  if (!bootstrapManager.jsonDoc[F("colorOrder")].isNull()) {
    ledManager.setColorOrder(colorOrderParam.toInt());
    delay(DELAY_200);
  }
  if (!bootstrapManager.jsonDoc[F("br")].isNull()) {
    Globals::setBaudRateInUse(br.toInt());
    Globals::setBaudRate(baudRateInUse);
  }
  delay(DELAY_200);
#if defined(ARDUINO_ARCH_ESP32)
  if (ethd > 0 && ethd != -1) {
    EthManager::deallocateEthernetPins(ethd);
  }
#endif
  if (!bootstrapManager.jsonDoc[F("of")].isNull()) {
    Helpers::restart();
  }
  else {
    Helpers::safeRestart();
  }
  return true;
}

/**
 * Process Firmware Configuration sent from Firefly Luciferin
 * @param json StaticJsonDocument
 * @return true if message is correctly processed
 */
bool NetManager::processFirmwareConfig() {
  if (bootstrapManager.jsonDoc["MAC"].is<JsonVariant>()) {
    String macToUpdate = bootstrapManager.jsonDoc["MAC"];
    Serial.println(macToUpdate);
    if (macToUpdate == MAC) {
      // GPIO
      if (bootstrapManager.jsonDoc[GPIO_PARAM].is<JsonVariant>()) {
        int gpioFromConfig = bootstrapManager.jsonDoc[GPIO_PARAM];
        if (gpioInUse != gpioFromConfig) {
          Globals::setGpio(gpioFromConfig);
          ledManager.reinitLEDTriggered = true;
        }
      }
      // GPIO CLOCK
      if (bootstrapManager.jsonDoc[GPIO_CLOCK_PARAM].is<JsonVariant>()) {
        int gpioClockFromConfig = bootstrapManager.jsonDoc[GPIO_CLOCK_PARAM];
        if (gpioClockInUse != gpioClockFromConfig) {
          Globals::setGpioClock(gpioClockFromConfig);
          ledManager.reinitLEDTriggered = true;
        }
      }
      // COLOR_MODE
      if (bootstrapManager.jsonDoc[ledManager.COLOR_MODE_PARAM].is<JsonVariant>()) {
        int colorModeParam = bootstrapManager.jsonDoc[ledManager.COLOR_MODE_PARAM];
        if (colorMode != colorModeParam) {
          colorMode = colorModeParam;
          ledManager.setColorMode(colorMode);
          ledManager.reinitLEDTriggered = true;
        }
      }
      // COLOR_ORDER
      if (bootstrapManager.jsonDoc[ledManager.COLOR_ORDER_PARAM].is<JsonVariant>()) {
        int colorOrderParam = (int)bootstrapManager.jsonDoc[ledManager.COLOR_ORDER_PARAM];
        if (colorOrder != colorOrderParam) {
          colorOrder = colorOrderParam;
          ledManager.setColorOrder(colorOrder);
          ledManager.reinitLEDTriggered = true;
        }
      }
      // LDR_PIN_PARAM
      if (bootstrapManager.jsonDoc[ledManager.LDR_PIN_PARAM].is<JsonVariant>()) {
        int ldrPinParam = (int)bootstrapManager.jsonDoc[ledManager.LDR_PIN_PARAM];
        if (ldrPin != ldrPinParam) {
          ldrPin = ldrPinParam;
          ledManager.setPins(relayPin, sbPin, ldrPin, relInv, ledBuiltin);
          ledManager.reinitLEDTriggered = true;
        }
      }
      // RELAY_PIN_PARAM
      if (bootstrapManager.jsonDoc[ledManager.RELAY_PIN_PARAM].is<JsonVariant>()) {
        int relayPinParam = (int)bootstrapManager.jsonDoc[ledManager.RELAY_PIN_PARAM];
        if (relayPin != relayPinParam) {
          relayPin = relayPinParam;
          ledManager.setPins(relayPin, sbPin, ldrPin, relInv, ledBuiltin);
          ledManager.reinitLEDTriggered = true;
        }
      }
      // INVERTED RELAY
      if (bootstrapManager.jsonDoc[ledManager.RELAY_INV_PARAM].is<JsonVariant>()) {
        bool relayInvParam = bootstrapManager.jsonDoc[ledManager.RELAY_INV_PARAM];
        if (relInv != relayInvParam) {
          relInv = relayInvParam;
          ledManager.setPins(relayPin, sbPin, ldrPin, relInv, ledBuiltin);
          ledManager.reinitLEDTriggered = true;
        }
      }
      // SB_PIN_PARAM
      if (bootstrapManager.jsonDoc[ledManager.SB_PIN_PARAM].is<JsonVariant>()) {
        int sbrPinParam = (int)bootstrapManager.jsonDoc[ledManager.SB_PIN_PARAM];
        if (sbPin != sbrPinParam) {
          sbPin = sbrPinParam;
          ledManager.setPins(relayPin, sbPin, ldrPin, relInv, ledBuiltin);
          ledManager.reinitLEDTriggered = true;
        }
      }
      // BUILTIN LED
      if (bootstrapManager.jsonDoc[ledManager.LED_BUILTIN_PARAM].is<JsonVariant>()) {
        int ledBiParam = (int)bootstrapManager.jsonDoc[ledManager.LED_BUILTIN_PARAM];
        if (ledBuiltin != ledBiParam) {
          ledBuiltin = ledBiParam;
          ledManager.setPins(relayPin, sbPin, ldrPin, relInv, ledBuiltin);
          ledManager.reinitLEDTriggered = true;
        }
      }
      // Reinit LEDs if a pin/mode change was requested
      if (ledManager.reinitLEDTriggered) {
        ledManager.reinitLEDTriggered = false;
        ledManager.initLeds();
      }
    }
  }
  return true;
}

/**
 * Unsubscribe from the stream topic, we will use a specific topic for this instance
 * @param json StaticJsonDocument
 * @return true if message is correctly processed
 */
bool NetManager::processUnSubscribeStream() {
  if (bootstrapManager.jsonDoc["instance"].is<JsonVariant>()) {
    String instance = bootstrapManager.jsonDoc["instance"];
    String manager = bootstrapManager.jsonDoc["manager"];
    if (manager.equals(deviceName)) {
      BootstrapManager::unsubscribe(netManager.streamTopic.c_str());
      netManager.streamTopic = netManager.baseStreamTopic + instance;
      effect = Effect::GlowWormWifi;
      Globals::turnOnRelay();
      ledManager.stateOn = true;
      BootstrapManager::subscribe(netManager.streamTopic.c_str(), 0);
    }
  }
  return true;
}

/**
 * Process JSON message
 * @param json StaticJsonDocument
 * @return true if message is correctly processed
 */
bool NetManager::processJson() {
  return processJson(bootstrapManager.jsonDoc);
}

bool NetManager::processJson(JsonDocument &command) {
  ledManager.lastLedUpdate = millis();
  boolean skipMacCheck = ((command["MAC"].is<JsonVariant>() && command["MAC"] == MAC)
    || command["allInstances"].is<JsonVariant>());
  if (!command["MAC"].is<JsonVariant>() || skipMacCheck) {
    if (command["state"].is<JsonVariant>()) {
      String state = command["state"];
      if (state == ON_CMD) {
        Globals::turnOnRelay();
        ledManager.stateOn = true;
      }
      else if (state == OFF_CMD) {
        ledManager.stateOn = false;
      }
    }
    if (command["color"].is<JsonVariant>()) {
      ledManager.red = command["color"]["r"];
      ledManager.green = command["color"]["g"];
      ledManager.blue = command["color"]["b"];
    }
    if (command["brightness"].is<JsonVariant>()) {
      brightness = command["brightness"];
    }
    if (skipMacCheck) {
      if (command["whitetemp"].is<JsonVariant>()) {
        uint8_t wt = command["whitetemp"];
        if (wt != 0 && whiteTempInUse != wt) {
          LedManager::setWhiteTemp(wt);
        }
      }
    }
    if (command["ffeffect"].is<JsonVariant>()) {
      ffeffect = command["ffeffect"].as<String>().substring(0, FFEFFECT_MAX_LEN);
    }
    boolean effectPresent = command["effect"].is<JsonVariant>();
    String requestedEffect;
    if (effectPresent) {
      boolean effectIsDifferent = (effect != Effect::GlowWorm && effect != Effect::GlowWormWifi);
      requestedEffect = command["effect"].as<String>();
      effect = Globals::stringToEffect(requestedEffect);
      if (effect == Effect::solid) {
        breakLoop = true;
      }
      if (skipMacCheck) {
        if (requestedEffect == "GlowWorm") {
          if (effectIsDifferent) {
            previousMillisLDR = 0;
          }
          effect = Effect::GlowWorm;
          ledManager.lastLedUpdate = millis();
        }
        else if (requestedEffect == "GlowWormWifi") {
          if (effectIsDifferent) {
            previousMillisLDR = 0;
          }
          effect = Effect::GlowWormWifi;
          lastStream = millis();
        }
      }
    }
    // If the update has no "effect", keep the running effect: an empty string would map to
    // "solid" and clobber the stored effect on every color-only update
    Effect reqEff = effectPresent ? Globals::stringToEffect(requestedEffect) : effect;
    String effectToSave = effectPresent ? requestedEffect : Globals::effectToString(effect);
    if ((autoSave && (ledManager.red != rStored || ledManager.green != gStored || ledManager.blue != bStored ||
      brightness != brightnessStored || reqEff != effectStored || ledManager.stateOn != toggleStored))) {
      Globals::saveColorBrightnessInfo(ledManager.red, ledManager.green, ledManager.blue, brightness, effectToSave,
                                       ledManager.stateOn);
    }
  }
  return true;
}

/**
 * Send microcontroller state
 * For debug: ESP.getFreeHeap() ESP.getHeapFragmentation() ESP.getMaxFreeBlockSize()
 */
void NetManager::sendStatus() {
  // Skip JSON framework for lighter processing during the stream
  if ((effect == Effect::GlowWorm || effect == Effect::GlowWormWifi)
      && (mqttIP.length() > 0 || (netManager.remoteIpForUdp.toString() != F("0.0.0.0")
                                  && netManager.remoteIpForUdpBroadcast.toString() != F("0.0.0.0")))) {
#ifdef NET_MANAGER_JSON_BUFFERS_ON_STACK
    char jsonStatus[512]{};
#endif
    size_t len = 0;
    jsonAppend(jsonStatus, sizeof(jsonStatus), len,
               "{\"deviceName\":\"%s\",\"color\": { \"r\": 255, \"g\": 190, \"b\": 140 },"
               "\"state\":\"%s\",\"brightness\":%d,\"MAC\":\"%s\",\"color_mode\":\"rgb\","
               "\"lednum\":\"%d\",\"framerate\":\"%.2f\",\"wifi\":\"%d\"",
               deviceName.c_str(), (ledManager.stateOn) ? ON_CMD.c_str() : OFF_CMD.c_str(),
               (int) brightness, MAC.c_str(), (int) ledManager.dynamicLedNum,
               maxFramerate(), (int) BootstrapManager::getWifiQuality());
    if (Globals::isLdrEnabled()) {
      jsonAppend(jsonStatus, sizeof(jsonStatus), len, ",\"ldr\":\"%d\"", (int) Globals::ldrPercent());
    }
    jsonAppend(jsonStatus, sizeof(jsonStatus), len, "}");
    if (mqttIP.length() > 0) {
      BootstrapManager::publish(netManager.lightStateTopic.c_str(), jsonStatus, false);
    }
    else {
#if defined(ESP8266)
      if (netManager.remoteIpForUdp.isSet()) {
#elif defined(ARDUINO_ARCH_ESP32)
      if (!netManager.remoteIpForUdp.toString().equals(F("0.0.0.0"))) {
#endif
        netManager.broadcastUDP.sendText(netManager.remoteIpForUdp, UDP_BROADCAST_PORT, jsonStatus);
      }
    }
  }
  else {
    bootstrapManager.jsonDoc.clear();
    JsonObject root = bootstrapManager.jsonDoc.to<JsonObject>();
    root[F("state")] = (ledManager.stateOn) ? ON_CMD : OFF_CMD;
    JsonObject color = root["color"].to<JsonObject>();
    color[F("r")] = ledManager.red;
    color[F("g")] = ledManager.green;
    color[F("b")] = ledManager.blue;
    color[F("colorMode")] = colorMode;
    color[F("colorOrder")] = colorOrder;
    root[F("color_mode")] = F("rgb");
    root[F("brightness")] = brightness;
    root[F("effect")] = Globals::effectToString(effect);
    root[F("deviceName")] = deviceName;
    root[F("IP")] = microcontrollerIP;
    root[F("dhcp")] = dhcpInUse;
    root[F("wifi")] = BootstrapManager::getWifiQuality();
    root[F("MAC")] = MAC;
    root[F("ver")] = VERSION;
    root[F("framerate")] = maxFramerate(); // (2.13)
    if (Globals::isLdrEnabled()) {
      root[F("ldr")] = Globals::ldrPercent();
    }
    root[F("relayPin")] = relayPin;
    root[F("relayInv")] = relInv;
    root[F("sbPin")] = sbPin;
    root[F("ldrPin")] = ldrPin;
    root[F("ledBuiltin")] = ledBuiltin;
    root[BAUDRATE_PARAM] = baudRateInUse;
    root[F("board")] = Globals::boardName();
#ifdef GLOW_WORM_MATTER
    root[F("matter")] = true;
#endif
    root[LED_NUM_PARAM] = String(ledManager.dynamicLedNum);
    root[F("gpio")] = gpioInUse;
    root[F("gpioClock")] = gpioClockInUse;
    root[F("mqttopic")] = netManager.topicInUse;
    root[F("whitetemp")] = whiteTempInUse;
    if (effect == Effect::solid && !ledManager.stateOn && apState == 0 && wifiReconnectAttemp == 0 &&
      mqttReconnectAttemp == 0) {
      LedManager::setColor(0, 0, 0);
    }
    // This topic should be retained, we don't want unknown values on battery voltage or wifi signal
    if (mqttIP.length() > 0) {
      BootstrapManager::publish(netManager.lightStateTopic.c_str(), root, true);
    }
    else {
#ifdef NET_MANAGER_JSON_BUFFERS_ON_STACK
      char jsonUdp[512];
#endif
      const char *payload = jsonUdp;
      String output;
      if (measureJson(root) + 1 > sizeof(jsonUdp)) {
        serializeJson(root, output);
        payload = output.c_str();
      }
      else {
        serializeJson(root, jsonUdp, sizeof(jsonUdp));
      }
      IPAddress destination = netManager.remoteIpForUdpBroadcast;
      if (destination.toString() == F("0.0.0.0")) {
        destination = localDiscoveryBroadcast();
      }
      if (destination.toString() != F("0.0.0.0")) {
        netManager.broadcastUDP.sendText(destination, UDP_BROADCAST_PORT, payload);
      }
    }
  }
  // Built in led triggered
  ledTriggered = true;
}

/**
* Handle web server for the upgrade process
* @return true if message is correctly processed
*/
bool NetManager::processMqttUpdate() {
  if (bootstrapManager.jsonDoc[F("update")].is<JsonVariant>()) {
    return processUpdate();
  }
  return true;
}

/**
 * Handle web server for the upgrade process
 * @return true if message is correctly processed
 */
bool NetManager::processUpdate() {
  Serial.println(F("Starting web server"));
  server.on(
    "/update",
    HTTP_POST,
    []() {
    },
    []() {
      HTTPUpload &upload = server.upload();
#if defined(ARDUINO_ARCH_ESP32)
      esp_task_wdt_reset();
#endif
      if (upload.status == UPLOAD_FILE_START) {
        String contentLength = server.header("Content-Length");
        updateSize = 480000; // unknown for ESP8266
#if defined(ARDUINO_ARCH_ESP32)
        updateSize = UPDATE_SIZE_UNKNOWN;
#endif
        updateSize = contentLength.length() > 0 ? contentLength.toInt() : updateSize;
        Serial.printf("Update start: %s\n", upload.filename.c_str());
        if (!Update.begin(updateSize)) {
          Update.printError(Serial);
          server.send(500, "text/plain", "Update begin failed");
        }
      } else if (upload.status == UPLOAD_FILE_WRITE) {
#if defined(ARDUINO_ARCH_ESP32)
        esp_task_wdt_reset();
#endif
        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
          Update.printError(Serial);
        }
      } else if (upload.status == UPLOAD_FILE_END) {
        server.sendHeader("Connection", "close");
        bool ok = Update.end(true);
        if (ok) {
          Serial.printf("Update success: %u bytes\n", upload.totalSize);
          server.send(200, "text/plain", "OK");
        } else {
          Update.printError(Serial);
          server.send(500, "text/plain", "KO");
        }
#if defined(ARDUINO_ARCH_ESP32)
        server.client().clear();
        esp_task_wdt_reset();
#endif
        if (ok) {
          if (mqttIP.length() > 0) {
            BootstrapManager::publish(
              netManager.updateResultStateTopic.c_str(),
              deviceName.c_str(),
              false
            );
          } else {
#if defined(ESP8266)
            if (netManager.remoteIpForUdp.isSet()) {
#elif defined(ARDUINO_ARCH_ESP32)
            if (!netManager.remoteIpForUdp.toString().equals(F("0.0.0.0"))) {
#endif
              netManager.broadcastUDP.sendText(netManager.remoteIpForUdp, UDP_BROADCAST_PORT, deviceName.c_str());
            }
          }
        }
        delay(DELAY_200);
        Helpers::safeRestart();
      }
    }
  );
  server.begin();
  Serial.println(F("Web server started"));
  firmwareUpgrade = true;
  return true;
}


/**
 * Reboot the microcontroller
 * @param json StaticJsonDocument
 * @return true if message is correctly processed
 */
bool NetManager::processGlowWormLuciferinRebootCmnd() {
  if (bootstrapManager.jsonDoc[VALUE] == OFF_CMD) {
    ledManager.stateOn = false;
    sendStatus();
    delay(DELAY_1500);
    Helpers::safeRestart();
  }
  return true;
}

/**
 * Process IP for static IP routing
 * @return true if message is correctly processed
 */
bool NetManager::processSetIp() {
  stopUDP();
  String ip = server.arg(F("payload"));
  netManager.remoteIpForUdpBroadcast.fromString(ip);
  netManager.remoteIpForUdp.fromString(ip);
  Serial.println(F("-> Setting IP to use via TCP <-"));
  Serial.println(netManager.remoteIpForUdpBroadcast.toString());
  delay(DELAY_500);
  startUDP();
  return true;
}

/**
 * Process LDR settings
 * @return true if message is correctly processed
 */
bool NetManager::processLDR() {
  if (bootstrapManager.jsonDoc[F("ldrEnabled")].is<JsonVariant>()) {
    stopUDP();
    String ldrEnabledMqtt = bootstrapManager.jsonDoc[F("ldrEnabled")];
    String ldrTurnOffMqtt = bootstrapManager.jsonDoc[F("ldrTurnOff")];
    String ldrIntervalMqtt = bootstrapManager.jsonDoc[F("ldrInterval")];
    String ldrMinMqtt = bootstrapManager.jsonDoc[F("ldrMin")];
    String ldrActionMqtt = bootstrapManager.jsonDoc[F("ldrAction")];
    String rPin = bootstrapManager.jsonDoc[F("relayPin")];
    String rInvStr = bootstrapManager.jsonDoc[F("relInv")];
    String sPin = bootstrapManager.jsonDoc[F("sbPin")];
    String lPin = bootstrapManager.jsonDoc[F("ldrPin")];
    String ledBi = bootstrapManager.jsonDoc[F("ledBuiltin")];
    relInv = rInvStr == "true";
    ldrEnabled = ldrEnabledMqtt == "true";
    ldrTurnOff = ldrTurnOffMqtt == "true";
    ldrInterval = ldrIntervalMqtt.toInt();
    ldrMin = ldrMinMqtt.toInt();
    if (ldrActionMqtt.toInt() == 2 && ldrPin != GPIO_DISABLED &&
        (lPin.isEmpty() || lPin.toInt() != GPIO_DISABLED)) {
      ldrDivider = ldrValue > 0 ? ldrValue : 1;
      ledManager.setLdr(ldrDivider);
      delay(DELAY_500);
    }
    else if (ldrActionMqtt.toInt() == 3) {
      ldrDivider = LDR_DIVIDER;
      ledManager.setLdr(-1);
      delay(DELAY_500);
    }
    ledManager.setLdr(ldrEnabledMqtt == "true", ldrTurnOffMqtt == "true",
                      ldrInterval, ldrMinMqtt.toInt());
    delay(DELAY_500);
    content = F("Success: rebooting the microcontroller using your credentials.");
    statusCode = 200;
    server.sendHeader(F("Access-Control-Allow-Origin"), "*");
    server.send(statusCode, F("text/plain"), content);
    delay(DELAY_500);
    if (!bootstrapManager.jsonDoc[F("relayPin")].isNull() && !bootstrapManager.jsonDoc[F("sbPin")].isNull() && !
      bootstrapManager.jsonDoc[F("ldrPin")].isNull()) {
      relayPin = rPin.toInt();
      sbPin = sPin.toInt();
      ldrPin = lPin.toInt();
      ledBuiltin = ledBi.toInt();
      ledManager.setPins(relayPin, sbPin, ldrPin, relInv, ledBuiltin);
    }
    delay(DELAY_500);
    startUDP();
  }
  return true;
}


/**
 * Execute the MQTT topic swap
 * @param customtopic new topic to use
 */
void NetManager::executeMqttSwap(const String& customtopic) {
  Serial.println("Swapping topic=" + customtopic);
  netManager.topicInUse = customtopic;
  swapTopicUnsubscribe();
  swapTopicReplace(customtopic);
  swapTopicSubscribe();
}

#endif

/**
 * Check connection and turn off the LED strip if no input received
 */
void NetManager::checkConnection() {
#ifdef TARGET_GLOWWORMLUCIFERINFULL
#if defined(ARDUINO_ARCH_ESP32)
  if (wifiDisabled()) {
    maintainEthernetConnection();
  } else
#endif
  {
    bootstrapManager.bootstrapLoop(manageDisconnections, manageQueueSubscription, manageHardwareButton);
  }
  server.handleClient();
  currentMillisCheckConn = millis();
  if (currentMillisCheckConn - prevMillisCheckConn1 > 1000) {
    prevMillisCheckConn1 = currentMillisCheckConn;
    // No updates since 7 seconds, turn off LEDs
    if ((!breakLoop && (effect == Effect::GlowWorm) && (currentMillisCheckConn > ledManager.lastLedUpdate + 10000)) ||
      (!breakLoop && (effect == Effect::GlowWormWifi) && (currentMillisCheckConn > lastStream + 10000))) {
      breakLoop = true;
      effect = Effect::solid;
      ledManager.stateOn = false;
      Globals::turnOffRelay();
    }
    framerate = framerateCounter > 0 ? framerateCounter : 0;
    framerateCounter = 0;
    NetManager::sendStatus();
  }
#elif defined(TARGET_GLOWWORMLUCIFERINLIGHT)
  currentMillisCheckConn = millis();
  if (currentMillisCheckConn - prevMillisCheckConn2 > 15000) {
    prevMillisCheckConn2 = currentMillisCheckConn;
    // No updates since 15 seconds, turn off LEDs
    if (currentMillisCheckConn > ledManager.lastLedUpdate + 10000) {
      LedManager::setColor(0, 0, 0);
      Globals::turnOffRelay();
    }
  }
#endif
  Globals::sendSerialInfo();
}
