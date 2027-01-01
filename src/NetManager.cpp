/*
  NetManager.cpp - Glow Worm Luciferin for Firefly Luciferin
  All in one Bias Lighting system for PC

  Copyright © 2020 - 2027  Davide Perini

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

#ifdef TARGET_GLOWWORMLUCIFERINFULL
#include <stdarg.h>
#include <stdio.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <esp_mac.h>
#endif
#endif

[[maybe_unused]] boolean NetManager::firmwareUpgrade = false;

#ifdef TARGET_GLOWWORMLUCIFERINFULL

#ifndef NET_MANAGER_JSON_BUFFERS_ON_STACK
static char jsonStatus[512];
static char jsonUdp[512];
#endif

// Limit network effect names to fit the fixed /prefs response buffer.
static constexpr size_t FFEFFECT_MAX_LEN = 64;

#if defined(ARDUINO_ARCH_ESP32)
namespace {
/** Feeds the watchdog and starts MQTT and OTA once Ethernet has an IP address. */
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

/**
 * Disables Wi-Fi, starts Ethernet with the saved IP settings and enables the watchdog.
 * Reports the Ethernet start event over Serial so Firefly can finish provisioning.
 */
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

  Network.onEvent([](arduino_event_id_t) {
    constexpr char ethernetStarted[] = "ETH Started";
    ETH.setHostname(deviceName.c_str());
    Serial.println(ethernetStarted);
  }, ARDUINO_EVENT_ETH_START);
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
 * MANAGE HARDWARE BUTTON
 */
void NetManager::manageHardwareButton() {
  // no hardware button at the moment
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
 * Replaces the base topic in the MQTT routes used by this device.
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

/**
 * Dispatches an MQTT stream frame or device command and updates the strip.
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
 * Parses the MQTT stream in place, resizes or retries the strip and counts
 * submitted frames. A zero LED count stops streaming.
 * @param payload mutable, null-terminated comma-separated frame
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
    ledManager.prepareStream(numLedFromLuciferin);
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
  if (effect != Effect::solid && ledManager.ledShow()) {
    framerateCounter++;
    lastStream = millis();
  }
}

/**
 * Switches to the instance stream topic and powers the strip for the selected manager.
 * @return true even when the request targets a different device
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
 * Applies the current on/off state and brightness to the strip.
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

/**
 * Normalizes streaming effects, applies the command and notifies Firefly via MQTT or UDP.
 * @param command mutable lighting request whose effect may be mapped to GlowWormWifi
 */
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
 * Applies the last command parsed by the bootstrap manager.
 * @return result of processing the shared JSON document
 */
bool NetManager::processJson() {
  return processJson(bootstrapManager.jsonDoc);
}

/**
 * Refreshes the activity timer and applies matching state, color and effect changes.
 * Saves changed settings when autosave is enabled.
 * @param command parsed device command
 * @return true even when the MAC filter excludes this device
 */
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
 * Reports the off state and requests a safe restart for an OFF command.
 * @return true if control returns to the caller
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
 * Append formatted data to a fixed JSON buffer
 * @param buf destination buffer
 * @param size buffer size
 * @param len current payload length (updated on success)
 * @param fmt printf-style format
 * @return false on a formatting error or truncation, leaving len unchanged
 */
bool NetManager::jsonAppend(char *buf, size_t size, size_t &len, const char *fmt, ...) {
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
float NetManager::maxFramerate() {
  return framerate > framerateSerial ? framerate : framerateSerial;
}

/**
 * Compute the subnet broadcast so this device can announce itself before receiving Firefly's discovery PING.
 * @return Broadcast address or an empty address if the IP or subnet is unavailable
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

/**
 * Sends device status via MQTT or UDP and schedules the status LED indication.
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
