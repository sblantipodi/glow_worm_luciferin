/*
  GlowWormLuciferin.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include <FS.h> // this needs to be first, or it all crashes and burns...
#include "GlowWormLuciferin.h"
#include "UsbFrameReceiver.h"
#include "MatterManager.h"
#ifdef TARGET_GLOWWORMLUCIFERINFULL
#include "OtaPublicKey.h"
#if defined(ESP8266)
#include <BearSSLHelpers.h>
#else
#include <Update.h>
#endif
#endif
#if defined(ARDUINO_ARCH_ESP32)
#include <esp_system.h>
#endif

// Zero means native USB. Its advertised line coding does not limit USB transfers.
static uint32_t usbUartBaud = 0;

/**
 * Loads the strip GPIOs and color mode before the first status update so the
 * status LED cannot pulse a saved data or DotStar clock line during boot.
 * Missing preferences leave the board defaults in place.
 */
static void loadStripPinsAndMode() {
  const String data = bootstrapManager.readValueFromFile(GPIO_FILENAME, GPIO_PARAM);
  if (!data.isEmpty() && data != ERROR) gpioInUse = data.toInt();
  const String clock = bootstrapManager.readValueFromFile(GPIO_CLOCK_FILENAME, GPIO_CLOCK_PARAM);
  if (!clock.isEmpty() && clock != ERROR) gpioClockInUse = clock.toInt();
  const String mode = bootstrapManager.readValueFromFile(ledManager.COLOR_MODE_FILENAME, ledManager.COLOR_MODE_PARAM);
  if (!mode.isEmpty() && mode != ERROR && mode.toInt() != 0) colorMode = mode.toInt();
}

#ifdef TARGET_GLOWWORMLUCIFERINFULL
namespace {
constexpr uint32_t OTA_RSA_SIGNATURE_SIZE = 2048 / 8;

// Keep the parsed key and the native verifier's working storage off the heap until OTA verification.
class OtaVerifier final : public UpdaterVerifyClass {
public:
#if defined(ESP8266)
  /** @return Length of an RSA-2048 signature in the ESP8266 trailer. */
  uint32_t length() override {
    return OTA_RSA_SIGNATURE_SIZE;
  }

  /**
   * Verifies the staged image with the native BearSSL verifier.
   * @param hash SHA-256 digest calculated by the updater
   * @param signature RSA signature read from the staging area
   * @param signatureLen size of the signature in bytes
   * @return true if the signature matches the installed public key and digest
   */
  bool verify(UpdaterHashClass *hash, const void *signature, uint32_t signatureLen) override {
    BearSSL::PublicKey key(otaPublicKey, sizeof(otaPublicKey));
    if (!key.isRSA()) return false;
    BearSSL::SigningVerifier verifier(&key);
    return verifier.verify(hash, signature, signatureLen);
  }
#else
  /** @return The SHA-256 algorithm identifier used by the Arduino updater. */
  int getHashType() const override {
    return HASH_SHA256;
  }

  /**
   * Checks the native trailer padding and verifies the staged image with Mbed TLS.
   * @param hash SHA-256 digest calculated by the updater
   * @param signature padded RSA-PSS signature read from the OTA partition
   * @param signatureLen size of the padded signature in bytes
   * @return true if the trailer is valid and the signature matches the installed key and digest
   */
  bool verify(SHA2Builder *hash, const void *signature, size_t signatureLen) override {
    const auto *bytes = static_cast<const uint8_t *>(signature);
    for (size_t i = OTA_RSA_SIGNATURE_SIZE; i < signatureLen; i++) {
      if (bytes[i] != 0) return false;
    }
    UpdaterRSAVerifier verifier(otaPublicKey, sizeof(otaPublicKey), getHashType());
    return verifier.verify(hash, signature, signatureLen);
  }
#endif
};

/**
 * Installs the build's trust key on the shared updater before Wi-Fi, Ethernet,
 * or HTTP can receive firmware. The verifier lives for the lifetime of Update.
 */
void installOtaVerifier() {
  static OtaVerifier verifier;
#if defined(ESP8266)
  static BearSSL::HashSHA256 hash;
  Update.installSignature(&hash, &verifier);
#else
  if (!Update.installSignature(&verifier)) {
    Serial.println(F("OTA signature verifier installation failed"));
  }
#endif
}
} // namespace
#endif

/**
 * Loads the stored pin assignments before selecting the strip outputs,
 * installs OTA verification on Full builds, starts the configured transports,
 * and restores the lighting state.
 * Logs an error if the ESP32 LDR task cannot be created.
 */
void setup() {
#ifdef TARGET_GLOWWORMLUCIFERINFULL
  installOtaVerifier();
#endif
  String ledBiFromStorage = bootstrapManager.readValueFromFile(ledManager.PIN_FILENAME, ledManager.LED_BUILTIN_PARAM);
  if (!ledBiFromStorage.isEmpty() && ledBiFromStorage != ERROR) {
    ledBuiltin = ledBiFromStorage.toInt();
  }
  String sbPinFromStorage = bootstrapManager.readValueFromFile(ledManager.PIN_FILENAME, ledManager.SB_PIN_PARAM);
  if (!sbPinFromStorage.isEmpty() && sbPinFromStorage != ERROR) {
    sbPin = sbPinFromStorage.toInt();
  }
  String relayPinFromStorage = bootstrapManager.readValueFromFile(ledManager.PIN_FILENAME, ledManager.RELAY_PIN_PARAM);
  if (!relayPinFromStorage.isEmpty() && relayPinFromStorage != ERROR) {
    relayPin = relayPinFromStorage.toInt();
  }
  String ldrPinFromStorage = bootstrapManager.readValueFromFile(ledManager.PIN_FILENAME, ledManager.LDR_PIN_PARAM);
  if (!ldrPinFromStorage.isEmpty() && ldrPinFromStorage != ERROR) {
    ldrPin = ldrPinFromStorage.toInt();
  }
  BootstrapManager::isWifiConfigured();
#if defined(ARDUINO_ARCH_ESP32) && defined(TARGET_GLOWWORMLUCIFERINFULL)
  NetManager::loadNetworkPreferences();
#endif
  loadStripPinsAndMode();
  LedManager::manageBuiltInLed(0, 240, 255);

  firmwareVersion = VERSION;
  // if fastDisconnectionManagement we need to execute the disconnection callback immediately
  fastDisconnectionManagement = true;

  // BaudRate from configuration storage
  String baudRateFromStorage = bootstrapManager.readValueFromFile(BAUDRATE_FILENAME, BAUDRATE_PARAM);
  if (!baudRateFromStorage.isEmpty() && baudRateFromStorage != ERROR && baudRateFromStorage.toInt() != 0) {
    baudRateInUse = baudRateFromStorage.toInt();
  }

  int baudRateToUse = Globals::setBaudRateInUse(baudRateInUse);

  // Buffer a full 500-LED frame even while the strip is busy.
#if defined(ESP8266)
  Serial.setRxBufferSize(2048);
#else
  Serial.setRxBufferSize(SERIAL_SIZE_RX);
#endif

  Serial.begin(baudRateToUse);
#if !defined(ARDUINO_ARCH_ESP32) || !ARDUINO_USB_CDC_ON_BOOT
  usbUartBaud = baudRateToUse;
#endif
  Serial.setDebugOutput(false); // switch off kernel messages when using USBCDC
#if defined(ARDUINO_ARCH_ESP32) && ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);
#endif
#if defined(ESP8266)
  while (!Serial);
#elif defined(ARDUINO_ARCH_ESP32)
  unsigned long start = millis();
  while (!Serial && millis() - start < 3000) {
    delay(10);
  }
#endif

  Serial.print(F("BAUDRATE IN USE="));
  Serial.println(baudRateToUse);
#if defined(ARDUINO_ARCH_ESP32)
  Serial.printf("ESP reset reason: %d\n", static_cast<int>(esp_reset_reason()));
#endif

#ifdef TARGET_GLOWWORMLUCIFERINFULL
  if (sbPin != GPIO_DISABLED) {
    pinMode(sbPin, INPUT_PULLUP);
  }
#endif

  // LED number from configuration storage
  String ledNumToUse = bootstrapManager.readValueFromFile(LED_NUM_FILENAME, LED_NUM_PARAM);
  if (!ledNumToUse.isEmpty() && ledNumToUse != ERROR && ledNumToUse.toInt() != 0) {
    ledManager.dynamicLedNum = ledNumToUse.toInt();
  }
  else {
    ledManager.dynamicLedNum = 50;
  }

  Serial.print(F("\nUsing LEDs="));
  Serial.println(ledManager.dynamicLedNum);

  // White temp to use
  String whiteTempToUse = bootstrapManager.readValueFromFile(WHITE_TEMP_FILENAME, WHITE_TEMP_PARAM);
  if (!whiteTempToUse.isEmpty() && whiteTempToUse != ERROR && whiteTempToUse.toInt() != 0) {
    whiteTempInUse = whiteTempToUse.toInt();
  }

  Serial.print(F("\nUsing White temp="));
  Serial.println(whiteTempInUse);

#ifdef TARGET_GLOWWORMLUCIFERINLIGHT
  MAC = WiFi.macAddress();
  bootstrapManager.littleFsInit();
  configureLeds();
#endif

#ifdef TARGET_GLOWWORMLUCIFERINFULL
  String ap = bootstrapManager.readValueFromFile(AP_FILENAME, AP_PARAM);
  if (!ap.isEmpty() && ap != ERROR && ap.toInt() == 10) {
    setApState(11);
    ledManager.stateOn = true;
    LedManager::setColorLoop(0, 255, 0);
    LedManager::manageBuiltInLed(0, 255, 0);
  }
  else if (!ap.isEmpty() && ap != ERROR && ap.toInt() == 11) {
    setApState(12);
    ledManager.stateOn = true;
    LedManager::setColorLoop(0, 0, 255);
    LedManager::manageBuiltInLed(0, 0, 255);
  }
  else if (!ap.isEmpty() && ap != ERROR && ap.toInt() == 12) {
    bootstrapManager.littleFsInit();
#if defined(ARDUINO_ARCH_ESP32)
    if (!NetManager::wifiDisabled()) BootstrapManager::isWifiConfigured();
#else
    BootstrapManager::isWifiConfigured();
#endif
    setApState(13);
    ledManager.stateOn = true;
    LedManager::setColorLoop(255, 75, 0);
    LedManager::manageBuiltInLed(255, 75, 0);
    bootstrapManager.launchWebServerCustom(false, manageApRoot);
  }
  else if (!ap.isEmpty() && ap != ERROR && ap.toInt() == 13) {
    setApState(0);
  }
  else {
    bootstrapManager.littleFsInit();
#if defined(ARDUINO_ARCH_ESP32)
    if (NetManager::wifiDisabled() || BootstrapManager::isWifiConfigured()) {
#else
    if (BootstrapManager::isWifiConfigured()) {
#endif
      configureLeds();
    }
  }
#endif

#ifdef TARGET_GLOWWORMLUCIFERINFULL
  // LED number from configuration storage
  String topicToUse = bootstrapManager.readValueFromFile(netManager.TOPIC_FILENAME, netManager.MQTT_PARAM);
  if (topicToUse != "null" && !topicToUse.isEmpty() && topicToUse != ERROR && topicToUse != netManager.topicInUse) {
    netManager.topicInUse = topicToUse;
    NetManager::executeMqttSwap(netManager.topicInUse);
  }
  Serial.print(F("\nMQTT topic in use="));
  Serial.println(netManager.topicInUse);

  blockingMqtt = false;
  // A saved setup file can still lack Wi-Fi credentials after using Ethernet only.
  const bool missingSsid = qsid.isEmpty() || (qsid == F("XXX") && (qpass.isEmpty() || qpass == F("XXX")));
  if (ethd <= 0 && missingSsid) {
    forceWebServer = true;
  }
#if defined(ARDUINO_ARCH_ESP32)
  if (NetManager::wifiDisabled()) {
    NetManager::startEthernetOnly();
  } else
#endif
  {
    bootstrapManager.bootstrapSetup(NetManager::manageDisconnections, NetManager::manageHardwareButton,
                                    NetManager::callback, true, manageApRoot);
  }
#if defined(GLOW_WORM_MATTER) && CONFIG_IDF_TARGET_ESP32C5
  if (mqttIP.isEmpty()) {
    // PubSubClient reserves the full packet buffer at boot and accepts a minimum size of one byte.
    QueueManager::getMqttClient().setBufferSize(1);
  }
#endif
#endif

  // Color mode from configuration storage
  String ldrFromStorage = bootstrapManager.readValueFromFile(ledManager.LDR_FILENAME, ledManager.LDR_PARAM);
  String ldrTurnOffFromStorage = bootstrapManager.readValueFromFile(ledManager.LDR_FILENAME, ledManager.LDR_TO_PARAM);
  String ldrIntervalFromStorage = bootstrapManager.readValueFromFile(ledManager.LDR_FILENAME,
                                                                     ledManager.LDR_INTER_PARAM);
  String ldrMinFromStorage = bootstrapManager.readValueFromFile(ledManager.LDR_FILENAME, ledManager.MIN_LDR_PARAM);
  String ldrMaxFromStorage = bootstrapManager.readValueFromFile(ledManager.LDR_CAL_FILENAME, ledManager.MAX_LDR_PARAM);
  String relayInvStorage = bootstrapManager.readValueFromFile(ledManager.PIN_FILENAME, ledManager.RELAY_INV_PARAM);

  if (!ldrFromStorage.isEmpty() && ldrFromStorage != ERROR) {
    ldrEnabled = ldrFromStorage == TRUE;
  }
  if (!ldrTurnOffFromStorage.isEmpty() && ldrTurnOffFromStorage != ERROR) {
    ldrTurnOff = ldrTurnOffFromStorage == TRUE;
  }
  if (!ldrIntervalFromStorage.isEmpty() && ldrIntervalFromStorage != ERROR) {
    ldrInterval = ldrIntervalFromStorage.toInt();
  }
  if (!ldrMinFromStorage.isEmpty() && ldrMinFromStorage != ERROR && ldrMinFromStorage.toInt() != 0) {
    ldrMin = ldrMinFromStorage.toInt();
  }
  if (!relayInvStorage.isEmpty() && relayInvStorage != ERROR) {
    relInv = relayInvStorage == TRUE;
  }
  if (!ldrMaxFromStorage.isEmpty() && ldrMaxFromStorage != ERROR && ldrMaxFromStorage.toInt() != 0) {
    ldrDivider = ldrMaxFromStorage.toInt();
    if (ldrDivider == -1) {
      ldrDivider = LDR_DIVIDER;
    }
  }

  JsonDocument cbDoc = bootstrapManager.readLittleFS(COLOR_BRIGHT_FILENAME);
  String ef = Globals::effectToString(Effect::solid);
  const JsonVariant rVar = cbDoc["r"];
  if (rVar.is<int>() && rVar.as<int>() != -1) {
    ledManager.red = rVar.as<int>();
    rStored = ledManager.red;
    ledManager.green = cbDoc["g"].as<int>();
    gStored = ledManager.green;
    ledManager.blue = cbDoc["b"].as<int>();
    bStored = ledManager.blue;
    brightness = cbDoc["brightness"].as<int>();
    brightnessStored = brightness;
    const char *effectFromStorage = cbDoc["effect"].as<const char *>();
    if (effectFromStorage != nullptr) {
      ef = effectFromStorage;
    }
    effectStored = Globals::stringToEffect(ef);
    toggleStored = cbDoc["toggle"].as<bool>();
  }
  JsonDocument asDoc = bootstrapManager.readLittleFS(AUTO_SAVE_FILENAME);
  const JsonVariant asVar = asDoc["autosave"];
  if (asVar.is<int>() && asVar.as<int>() != -1) {
    autoSave = asVar.as<int>();
  }

  if (relayPin != GPIO_DISABLED) {
    pinMode(relayPin, OUTPUT);
    digitalWrite(relayPin, LOW);
  }

#ifdef TARGET_GLOWWORMLUCIFERINFULL
  // Begin listening to UDP port
  netManager.UDP.begin(UDP_PORT);
  netManager.broadcastUDP.begin(UDP_BROADCAST_PORT);
  Serial.print("Listening on UDP port ");
  Serial.println(UDP_PORT);
  netManager.listenOnHttpGet();

#if defined(ESP8266)
  // Hey gateway, GlowWorm is here
  delay(DELAY_500);
  pingESP.ping();
#endif
#endif

#ifdef TARGET_GLOWWORMLUCIFERINFULL
  if (toggleStored) {
    Globals::turnOnRelay();
    ledManager.stateOn = true;
    effect = Globals::stringToEffect(ef);
    NetManager::setColor();
  }
#endif

#if defined(ARDUINO_ARCH_ESP32)
  if (xTaskCreatePinnedToCore(ldrTask, "ldr", 2048, NULL, 1, NULL, 0) != pdPASS) {
    Serial.println(F("ERROR: LDR task creation failed"));
  }
#endif
}

/**
 * LDR Task (ESP32 FreeRTOS)
 */
#if defined(ARDUINO_ARCH_ESP32)
void ldrTask(void*) {
  for (;;) {
    manageLdr();
    vTaskDelay(10);
  }
}
#endif

/**
 * Applies the current strip pins, loads the saved channel order and starts
 * the LED output. Keeps the ESP8266 status pin clear of both strip signals.
 */
void configureLeds() {
#if defined(ESP8266)
  if (ledBuiltin != GPIO_DISABLED && LED_BUILTIN != gpioInUse &&
      (colorMode != DOTSTAR_MODE || LED_BUILTIN != gpioClockInUse)) {
    pinMode(LED_BUILTIN, OUTPUT);
  }
#endif

  Serial.print(F("GPIO IN USE="));
  Serial.println(gpioInUse);
  Serial.print(F("GPIO CLOCK IN USE="));
  Serial.println(gpioClockInUse);
  Serial.print(F("COLOR_MODE IN USE="));
  Serial.println(colorMode);

  // Color order from configuration storage
  String colorOrderFromStorage = bootstrapManager.readValueFromFile(ledManager.COLOR_ORDER_FILENAME,
                                                                    ledManager.COLOR_ORDER_PARAM);
  if (!colorOrderFromStorage.isEmpty() && colorOrderFromStorage != ERROR && colorOrderFromStorage.toInt() != 0) {
    colorOrder = colorOrderFromStorage.toInt();
  }

  Serial.print(F("COLOR_ORDER IN USE="));
  Serial.println(colorOrder);

  ledManager.initLeds();
}

#ifdef TARGET_GLOWWORMLUCIFERINFULL

void manageApRoot() {
  netManager.manageAPSetting(true);
}

#endif

void setApState(byte state) {
  apState = state;
  configureLeds();
  JsonDocument asDoc;
  asDoc[AP_PARAM] = state;
  BootstrapManager::writeToLittleFS(asDoc, AP_FILENAME);
  effect = Effect::solid;
}

namespace {
UsbFrameReceiver usbReceiver;
uint32_t usbLdrCalibrationStart = 0;
bool usbLdrCalibrationPending = false;

/**
 * Applies settings and prepares or retries the strip even when video colors
 * have expired. Local effects share the same header and must survive a slow transfer.
 * @param frame validated frame view from the USB receiver
 * @return true if the strip buffer was prepared for display
 */
bool applyUsbFrame(const UsbFrameReceiver::Frame &frame) {
  const uint8_t *config = frame.config;
  const uint8_t usbBrightness = config[2];
  const uint8_t gpio = config[3];
  const uint8_t baudRate = config[4];
  const uint8_t whiteTemp = config[5];
  const uint8_t fireflyEffect = config[6];
  const uint8_t ldrEn = config[7];
  const uint8_t ldrTo = config[8];
  const uint8_t ldrInt = config[9];
  const uint8_t ldrMn = config[10];
  const uint8_t ldrAction = config[11];
  const uint8_t fireflyColorMode = config[12];
  const uint8_t fireflyColorOrder = config[13];
  const uint8_t relaySerialPin = config[14] - 10;
  const uint8_t relayInvPin = config[15];
  const uint8_t sbSerialPin = config[16] - 10;
  const uint8_t ldrSerialPin = config[17] - 10;
  const uint8_t gpioClock = config[18];

  if (!ledManager.led_state) ledManager.led_state = true;

#ifdef TARGET_GLOWWORMLUCIFERINLIGHT
  if (!relayState) {
    Globals::turnOnRelay();
  }
#endif

  if ((usbBrightness != brightness) && !Globals::isLdrEnabled()) {
    brightness = usbBrightness;
  }

  if (gpio != 255 && gpioInUse != gpio) {
    Globals::setGpio(gpio);
    ledManager.reinitLEDTriggered = true;
  }

  if (gpioClock != 255 && gpioClockInUse != gpioClock) {
    Globals::setGpioClock(gpioClock);
    ledManager.reinitLEDTriggered = true;
  }

  if (ldrAction == 2 || ldrAction == 3 || ldrAction == 4) {
    ldrEnabled = ldrEn == 1;
    ldrTurnOff = ldrTo == 1;
    ldrInterval = ldrInt;
    ldrMin = ldrMn;
    ledManager.setLdr(ldrEn == 1, ldrTo == 1, ldrInt, ldrMn);
    // Let the sensor settle while the main loop continues reading USB.
    usbLdrCalibrationPending = ldrAction == 2 && ldrPin != GPIO_DISABLED;
    if (usbLdrCalibrationPending) usbLdrCalibrationStart = millis();
    if (ldrAction == 3) {
      ldrDivider = LDR_DIVIDER;
      ledManager.setLdr(-1);
    }
  }

  // Pins is set to +10 because null values are zero, so GPIO 0 is 10, GPIO 1 is 11.
  if (config[14] > 9 && config[16] > 9 && config[17] > 9) {
    if ((relayPin != relaySerialPin) || (sbPin != sbSerialPin) || (ldrPin != ldrSerialPin) || (relayInvPin ==
      10 && relInv) || (relayInvPin == 11 && !relInv)) {
      relayPin = relaySerialPin;
      sbPin = sbSerialPin;
      ldrPin = ldrSerialPin;
      relInv = relayInvPin == 11;
      ledManager.setPins(relayPin, sbPin, ldrPin, relInv, ledBuiltin);
    }
  }
  ledManager.prepareStream(frame.ledCount);

  if (baudRate != 0 && baudRateInUse != baudRate && (baudRate >= 1 && baudRate <= 10)) {
    Globals::setBaudRate(baudRate);
    Helpers::safeRestart();
  }

  if (whiteTemp != 0 && whiteTempInUse != whiteTemp && (whiteTemp >= 20 && whiteTemp <= 110)) {
    LedManager::setWhiteTemp(whiteTemp);
  }

  // If MQTT is enabled but using USB cable, effect is 0 and is set via MQTT callback
  if (fireflyEffect != 0 && ledManager.fireflyEffectInUse != fireflyEffect) {
    ledManager.fireflyEffectInUse = fireflyEffect;
    switch (ledManager.fireflyEffectInUse) {
#ifdef TARGET_GLOWWORMLUCIFERINLIGHT
    case 1:
    case 2:
    case 3:
    case 4:
    case 5:
      if (effect != Effect::GlowWorm) {
        previousMillisLDR = 0;
      }
      effect = Effect::GlowWorm;
      break;
#endif
    case 6:
      effect = Effect::solid;
      break;
    case 7:
      effect = Effect::fire;
      break;
    case 8:
      effect = Effect::twinkle;
      break;
    case 9:
      effect = Effect::bpm;
      break;
    case 10:
      effect = Effect::rainbow;
      break;
    case 11:
      effect = Effect::slowRainbow;
      break;
    case 12:
      effect = Effect::chase_rainbow;
      break;
    case 13:
      effect = Effect::solid_rainbow;
      break;
    case 14:
      effect = Effect::randomColors;
      break;
    case 15:
      effect = Effect::rainbowColors;
      break;
    case 16:
      effect = Effect::meteor;
      break;
    case 17:
      effect = Effect::colorWaterfall;
      break;
    case 18:
      effect = Effect::randomMarquee;
      break;
    case 19:
      effect = Effect::rainbowMarquee;
      break;
    case 20:
      effect = Effect::pulsing_rainbow;
      break;
    case 21:
      effect = Effect::christmas;
      break;
    case 100:
      ledManager.fireflyEffectInUse = 0;
      break;
    }
  }

  if (fireflyColorMode != 0 && (fireflyColorMode >= 1 && fireflyColorMode <= 5)) {
    ledManager.setColorModeInit(fireflyColorMode);
  }

  if (fireflyColorOrder != 0 && (fireflyColorOrder >= 1 && fireflyColorOrder <= 6)) {
    ledManager.setColorOrderInit(fireflyColorOrder);
  }

  // Configuration writes and strip initialization can consume the deadline.
  if (effect == Effect::GlowWorm && !frame.timing.fresh(millis(), usbUartBaud)) return false;
  const uint8_t *rgb = frame.rgb;
  uint16_t pixel = 0;
  if (frame.mapSize == 0) {
    for (; pixel < frame.ledCount; ++pixel, rgb += 3) {
      setSerialPixel(pixel, rgb[0], rgb[1], rgb[2]);
    }
  } else {
    for (uint8_t group = 0; group < frame.mapSize; ++group) {
      uint8_t count = frame.map[2u * group];
      const uint8_t size = frame.map[2u * group + 1];
      while (count-- != 0) {
        for (uint8_t repeat = 0; repeat < size; ++repeat) {
          setSerialPixel(pixel++, rgb[0], rgb[1], rgb[2]);
        }
        rgb += 3;
      }
    }
  }
  return true;
}

// Full firmware accepts serial frames only in USB streaming mode.
// Light firmware also takes its settings and local effect commands over serial.
bool usbStreamingEnabled() {
#ifdef TARGET_GLOWWORMLUCIFERINFULL
  return effect == Effect::GlowWorm;
#else
  return true;
#endif
}

/**
 * Reads the current serial backlog without waiting for more bytes. Applies
 * complete frames in order so their settings take effect, then displays the
 * newest fresh colors in the batch. An idle timeout recovers a truncated
 * stream, while a separate absolute deadline prevents a slow trickle of
 * bytes from keeping old colors eligible indefinitely. Full firmware also
 * drains inactive input so a later USB session cannot replay queued colors.
 * Only a successful LED submission updates the USB frame counter and timestamp.
 */
void receiveUsbFrames() {
  const bool streaming = usbStreamingEnabled();
  if (!streaming) usbReceiver.reset();
  else if (breakLoop) return;

  // Read only the bytes already queued at entry, leaving time for network and LED work.
  uint8_t bytes[128];
  size_t remaining = Serial.available();
  if (remaining > SERIAL_SIZE_RX) remaining = SERIAL_SIZE_RX;
  if (!remaining && !streaming) return;
  // All these bytes were already waiting. An expensive command or yield()
  // between reads must not make the next queued frame appear younger.
  const uint32_t batchMs = millis();
  bool show = false;
  UsbFrameReceiver::Timing latest{};
  using Input = UsbFrameReceiver::Input;
  auto applyReadyFrames = [&](Input input) {
    UsbFrameReceiver::Frame frame;
    while (usbStreamingEnabled() && usbReceiver.next(frame, input)) {
      show = applyUsbFrame(frame);
      latest = frame.timing;
      usbReceiver.consume();
    }
  };
  // Discard only while inactive. Flushing on re-entry could lose the first
  // valid frame, and Light must always receive its serial effect commands.
  while (remaining != 0 && usbStreamingEnabled() == streaming) {
    const size_t requested = remaining < sizeof(bytes) ? remaining : sizeof(bytes);
    const size_t count = Serial.read(bytes, requested);
    if (count == 0 || count > requested) break;
    remaining -= count;
    if (streaming) {
      if (!usbReceiver.append(bytes, count, batchMs)) {
        usbReceiver.reset(); // Allocation failed. Look for a fresh prefix on the next read.
      }
      if (remaining != 0) applyReadyFrames(Input::MoreQueued);
    }
    yield();
  }
  if (!streaming) return;
  const bool idle = usbReceiver.idle(batchMs) && Serial.available() == 0;
  applyReadyFrames(idle ? Input::IdleTimeout : Input::EndOfBatch);
  if (!show) return;

  // A later read or RGB expansion can have used the remaining display time.
  const uint32_t now = millis();
  if ((effect != Effect::GlowWorm || latest.fresh(now, usbUartBaud)) && ledManager.ledShow()) {
    ledManager.lastLedUpdate = now;
    ++framerateCounterSerial;
  }
}
}

/**
 * Services connectivity and USB input, then handles deferred LDR calibration and local effects.
 */
void mainLoop() {
  yield();
  NetManager::checkConnection();
  receiveUsbFrames();
  if (usbLdrCalibrationPending && uint32_t(millis() - usbLdrCalibrationStart) >= DELAY_500) {
    usbLdrCalibrationPending = false;
    if (ldrPin != GPIO_DISABLED) {
      ldrDivider = ldrValue;
      ledManager.setLdr(ldrDivider);
    }
  }

  if (effect == Effect::solid && !ledManager.transitioning) {
    temporaryDisableImprove = false;
  }
  else {
    temporaryDisableImprove = true;
  }

  breakLoop = false;

  // Dispatch local effects
  if (effect == Effect::bpm) {
    effectsManager.bpm();
  }
  else if (effect == Effect::fire) {
    effectsManager.fire(55, 120, 15);
  }
  else if (effect == Effect::rainbow) {
    effectsManager.rainbow(false);
  }
  else if (effect == Effect::slowRainbow) {
    effectsManager.rainbow(true);
  }
  else if (effect == Effect::solid_rainbow) {
    effectsManager.solidRainbow();
  }
  else if (effect == Effect::twinkle) {
    effectsManager.twinkleRandom();
  }
  else if (effect == Effect::chase_rainbow) {
    effectsManager.theaterChaseRainbow();
  }
  else if (effect == Effect::randomColors) {
    effectsManager.randomColors();
  }
  else if (effect == Effect::rainbowColors) {
    effectsManager.rainbowColors();
  }
  else if (effect == Effect::meteor) {
    effectsManager.meteor();
  }
  else if (effect == Effect::colorWaterfall) {
    effectsManager.colorWaterfall();
  }
  else if (effect == Effect::randomMarquee) {
    effectsManager.randomMarquee();
  }
  else if (effect == Effect::rainbowMarquee) {
    effectsManager.rainbowMarquee();
  }
  else if (effect == Effect::pulsing_rainbow) {
    effectsManager.pulsing_rainbow();
  }
  else if (effect == Effect::christmas) {
    effectsManager.christmas();
  }
  if (effect != Effect::fire) {
    effectsManager.freeFireBuffer();
  }
}

// Helper used by serial stream processing
void setSerialPixel(int j, byte r, byte g, byte b) {
  if (ldrInterval != 0 && Globals::isLdrEnabled() && ldrReading && ldrTurnOff) {
    r = g = b = 0;
  }
  if (ledManager.fireflyEffectInUse <= 6) {
    ledManager.setPixelColor(j, r, g, b);
  }
}

#ifdef TARGET_GLOWWORMLUCIFERINFULL
void debounceSmartButton() {
  if (sbPin == GPIO_DISABLED) return;

  int reading = digitalRead(sbPin);

  if (reading != lastButtonState) {
    lastDebounceTime = currentMillisMainLoop;
  }

  if ((currentMillisMainLoop - lastDebounceTime) > debounceDelay) {
    if (reading != buttonState) {
      buttonState = reading;
      // LOW = pressed (INPUT_PULLUP)
      if (buttonState == LOW) {
#if defined(ARDUINO_ARCH_ESP32)
        if (currentMillisMainLoop > esp32DebounceInitialPeriod) {
#else
          if (currentMillisMainLoop > esp8266DebounceInitialPeriod) {
#endif
          if (!ledManager.stateOn) {
            Globals::turnOnRelay();
            ledManager.stateOn = true;
            NetManager::setColor();
          }
          else {
            ledManager.stateOn = false;
            NetManager::setColor();
            Globals::turnOffRelay();
          }
        }
      }
    }
  }

  lastButtonState = reading;
}

#endif

/**
 * LDR manager
 * - This is a robust, non-shadowing implementation suitable for ESP8266 and ESP32.
 * - Key points:
 *   * Do NOT redeclare globals here (previousMillisLDR, ldrReading, ldrValue, brightness, ...)
 *   * Use yield() on ESP8266 to avoid watchdog resets on long blocking operations
 *   * Keep analogRead() calls minimised and guarded by timing logic
 */
void manageLdr() {
  // if LDR disabled, nothing to do
  if (!Globals::isLdrEnabled()) {
    ldrReading = false;
    return;
  }

  // Ensure currentMillisMainLoop is up-to-date when called from elsewhere
  // (loop() already updates it; if invoked from a task, consider setting it here too)

  // Case 1: interval == 0 -> sample every DELAY_1000 (1s)
  if (ldrInterval == 0) {
    if ((currentMillisMainLoop - previousMillisLDR) > DELAY_1000) {
      // mark start of reading time
      previousMillisLDR = currentMillisMainLoop;
      ldrReading = true;
    }
  }
  else {
    // interval in minutes, convert to ms
    unsigned long intervalMs = (unsigned long)ldrInterval * 60UL * 1000UL;
    if (previousMillisLDR == 0 || (currentMillisMainLoop - previousMillisLDR) >= intervalMs) {
      ldrReading = true;
      previousMillisLDR = currentMillisMainLoop;
    }
  }

  if (!ldrReading) return;

  // If we recently read (recover time), skip reading to give LDR/ADC time
  if ((ldrInterval == 0) || ((currentMillisMainLoop - previousMillisLDR) >= LDR_RECOVER_TIME)) {
    // On ESP8266 long ADC operations can trigger watchdog, so yield before/after
#if defined(ESP8266)
    yield();
#endif
    // Read ADC
#if CONFIG_IDF_TARGET_ESP32S31
    // analogRead() is unsupported on S31; its raw result is a comparator vector.
    // The calibrated API also handles the P/N side of the selected channel.
    if (ldrPin < 42 || ldrPin > 57) {
      log_e("Invalid LDR ADC pin: GPIO%u", ldrPin);
      ldrReading = false;
      return;
    }
    constexpr int adcFullScaleMv = 2000;
    int millivolts = analogReadMilliVolts(ldrPin);
    millivolts = constrain(millivolts, 0, adcFullScaleMv);
    // Keep the existing LDR percentage and stored calibration on a 12-bit scale.
    int raw = (millivolts * (LDR_DIVIDER - 1)) / adcFullScaleMv;
#else
    int raw = analogRead(ldrPin);
#endif
#if defined(ESP8266)
    yield();
#endif

    // Store the reading in the global ldrValue (do not create a local with same name)
    ldrValue = raw;

    // Calculate brightness scaled 0..255 using ldrDivider and ldrMin
    uint8_t minBright = (uint8_t)((ldrMin * 255) / 100);
    int br = (Globals::ldrPercent() * 255) / 100;

    if (br > 255) {
      brightness = 255;
    }
    else if (br <= minBright) {
      brightness = minBright;
    }
    else {
      brightness = (uint8_t)br;
    }

    // mark done
    ldrReading = false;
    // keep previousMillisLDR as the timestamp of the last full cycle (already set)
  }
}

/**
 * Loop
 */
void loop() {
  mainLoop();
  currentMillisMainLoop = millis();

#ifdef TARGET_GLOWWORMLUCIFERINFULL
  debounceSmartButton();
#endif

#ifdef TARGET_GLOWWORMLUCIFERINFULL
  if (relayState && !ledManager.stateOn) {
    Globals::turnOffRelay();
  }
  netManager.getUDPStream();
#endif

#ifdef TARGET_GLOWWORMLUCIFERINFULL
#if defined(ESP8266)
  if (currentMillisMainLoop - prevMillisPing > 30000) {
    prevMillisPing = currentMillisMainLoop;
    // Hey gateway, GlowWorm is here
    if (!pingESP.ping()) {
      WiFi.reconnect();
    }
  }
#endif
#endif

#if defined(ESP8266)
  manageLdr();
#endif

  if (wifiReconnectAttemp == 0 && mqttReconnectAttemp == 0 && apState > 0) {
    setApState(0);
    LedManager::manageBuiltInLed(0, 0, 0);
    LedManager::setColor(0, 0, 0);
    ledManager.stateOn = false;
  }

  if (bLed && wifiReconnectAttemp == 0 && mqttReconnectAttemp == 0 && apState == 0) {
    LedManager::manageBuiltInLed(0, 0, 0);
    bLed = false;
    disconnectionTime = millis();
  }
  else if (mqttReconnectAttemp > 10 && apState == 0) {
    LedManager::manageBuiltInLed(0, 255, 125);
    bLed = true;
  }
  else if (wifiReconnectAttemp > 10 && apState == 0) {
    LedManager::manageBuiltInLed(0, 240, 255);
    bLed = true;
  }

  ledManager.updateTransition();

#ifdef GLOW_WORM_MATTER
  MatterManager::loop();
#endif

  Helpers::safeRestartGuard();
}
