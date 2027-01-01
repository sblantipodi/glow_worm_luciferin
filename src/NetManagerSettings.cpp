/*
  NetManagerSettings.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#ifdef TARGET_GLOWWORMLUCIFERINFULL

#include "NetManager.h"

#if defined(ARDUINO_ARCH_ESP32)
/**
 * Checks the RMII and SPI profiles available on the current controller.
 * @param device Ethernet selection from setup.json
 * @return true for a supported adapter selection
 */
bool NetManager::isEthernetDeviceSupported(int device) {
#if CONFIG_IDF_TARGET_ESP32
  constexpr int rmiiPresetCount = 9;
  if (device >= 1 && device <= rmiiPresetCount) return true;
#endif
  constexpr int spiPresetCount = 2;
  return device >= spiStartIdx && device <= spiStartIdx + spiPresetCount;
}

namespace {
constexpr char wifiDisabledKey[] = "wifiDisabled";
bool ethernetOnly = false;
} // namespace

/**
 * Loads saved segment layouts before strip initialization and applies Ethernet-only
 * preferences when the configured adapter and network settings are available.
 */
void NetManager::loadNetworkPreferences() {
  const JsonDocument settings = BootstrapManager::readLittleFS(F("setup.json"));
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  LedSegments::configured.read(settings[LedSegments::settingsKey]);
#endif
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

/** @return True when the saved settings select a supported Ethernet-only connection. */
bool NetManager::wifiDisabled() {
  return ethernetOnly;
}
#endif

/**
 * Registers the setup form, settings readback and save/reboot handlers.
 * Reports segment capacity, layouts and GPIO choices for controllers with parallel output.
 * @param isSettingRoot serve the offline provisioning page at the root URL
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
    prefsData += '"';
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
    JsonDocument layout;
    LedSegments::configured.write(layout);
    prefsData += F(",\"maxSegments\":");
    prefsData += LedSegments::capacity;
    prefsData += F(",\"segments\":");
    String rows;
    serializeJson(layout[LedSegments::settingsKey], rows);
    prefsData += rows;
    prefsData += F(",\"segmentPins\":[");
    bool firstPin = true;
    for (int pin = 0; pin < SOC_GPIO_PIN_COUNT; ++pin) {
      if (!LedSegments::selectable(pin)) continue;
      if (!firstPin) prefsData += ',';
      prefsData += pin;
      firstPin = false;
    }
    prefsData += ']';
#if CONFIG_IDF_TARGET_ESP32
    LedSegments::writeRmiiPins(layout.to<JsonArray>());
    serializeJson(layout, rows);
    prefsData += F(",\"rmiiPins\":");
    prefsData += rows;
#endif
#endif
#ifdef GLOW_WORM_MATTER
    prefsData += F(",\"matter\":true");
#endif
    prefsData += '}';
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
 * Validates LED segments against the proposed network settings, replaces
 * setup.json and schedules a reboot.
 * The segment array is optional so clients with single-strip controls preserve saved layouts.
 * @return false with an HTTP error on invalid settings or a failed write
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
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
    LedSegments layout = LedSegments::configured;
    const JsonVariantConst rows = bootstrapManager.jsonDoc[LedSegments::settingsKey];
    if (!rows.isNull()) {
      const int primary = doc[F("additionalParam")].as<int>();
      const int total = lednum.toInt();
      const bool parsed = layout.read(rows);
      layout.outputs[0].gpio = primary;
      if (!parsed || (layout.count > 1 && (primary < 0 || primary >= GPIO_DISABLED ||
          total < 1 || total > UINT16_MAX || !layout.valid(total, doc.as<JsonObjectConst>())))) {
        server.send(400, F("text/plain"), F("Invalid LED segment configuration."));
        return false;
      }
    }
    layout.write(doc);
#endif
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
 * Applies Firefly hardware settings for this MAC. Pin changes can restart the
 * controller, while strip changes trigger output reinitialization.
 * @return true even when the request targets another MAC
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
 * Saves LDR settings and optional calibration, pausing UDP during the update.
 * A pin update also requests a restart.
 * @return true when processing returns, including requests without LDR settings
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

#endif
