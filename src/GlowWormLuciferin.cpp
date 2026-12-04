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
#include "MatterManager.h"
#if defined(ARDUINO_ARCH_ESP32)
#include <esp_system.h>
#endif

/**
 * Setup function
 */
void setup() {
  String ledBiFromStorage = bootstrapManager.readValueFromFile(ledManager.PIN_FILENAME, ledManager.LED_BUILTIN_PARAM);
  if (!ledBiFromStorage.isEmpty() && ledBiFromStorage != ERROR) {
    ledBuiltin = ledBiFromStorage.toInt();
  }
  String sbPinFromStorage = bootstrapManager.readValueFromFile(ledManager.PIN_FILENAME, ledManager.SB_PIN_PARAM);
  if (!sbPinFromStorage.isEmpty() && sbPinFromStorage != ERROR) {
    sbPin = sbPinFromStorage.toInt();
  }
  BootstrapManager::isWifiConfigured();
#if defined(ARDUINO_ARCH_ESP32) && defined(TARGET_GLOWWORMLUCIFERINFULL)
  NetManager::loadNetworkPreferences();
#endif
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

#if defined(ARDUINO_ARCH_ESP32)
  // Increase the RX Buffer size allows to send bigger messages via Serial in one chunk, increase performance.
  Serial.setRxBufferSize(SERIAL_SIZE_RX);
#endif

  Serial.begin(baudRateToUse);
  Serial.setTimeout(SERIAL_TIMEOUT);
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
  String relayPinFromStorage = bootstrapManager.readValueFromFile(ledManager.PIN_FILENAME, ledManager.RELAY_PIN_PARAM);
  String relayInvStorage = bootstrapManager.readValueFromFile(ledManager.PIN_FILENAME, ledManager.RELAY_INV_PARAM);
  String ldrPinFromStorage = bootstrapManager.readValueFromFile(ledManager.PIN_FILENAME, ledManager.LDR_PIN_PARAM);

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
  if (!relayPinFromStorage.isEmpty() && relayPinFromStorage != ERROR) {
    relayPin = relayPinFromStorage.toInt();
  }
  if (!relayInvStorage.isEmpty() && relayInvStorage != ERROR) {
    relInv = relayInvStorage == TRUE;
  }
  if (!ldrPinFromStorage.isEmpty() && ldrPinFromStorage != ERROR) {
    ldrPin = ldrPinFromStorage.toInt();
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
 * Configure LEDs using the stored params
 */
void configureLeds() {
  // GPIO pin from configuration storage, overwrite the one saved during initial Arduino Bootstrapper config
  String gpioFromStorage = bootstrapManager.readValueFromFile(GPIO_FILENAME, GPIO_PARAM);
  if (!gpioFromStorage.isEmpty() && gpioFromStorage != ERROR) {
    gpioInUse = gpioFromStorage.toInt();
#if defined(ESP8266)
    if (ledBuiltin != GPIO_DISABLED && LED_BUILTIN != gpioInUse) {
      pinMode(LED_BUILTIN, OUTPUT);
    }
#endif
  }

  Serial.print(F("GPIO IN USE="));
  Serial.println(gpioInUse);

  // GPIO clock pin from configuration storage
  String gpioClockFromStorage = bootstrapManager.readValueFromFile(GPIO_CLOCK_FILENAME, GPIO_CLOCK_PARAM);
  if (!gpioClockFromStorage.isEmpty() && gpioClockFromStorage != ERROR) {
    gpioClockInUse = gpioClockFromStorage.toInt();
  }

  Serial.print(F("GPIO CLOCK IN USE="));
  Serial.println(gpioClockInUse);

  // Color mode from configuration storage
  String colorModeFromStorage = bootstrapManager.readValueFromFile(ledManager.COLOR_MODE_FILENAME,
                                                                   ledManager.COLOR_MODE_PARAM);
  if (!colorModeFromStorage.isEmpty() && colorModeFromStorage != ERROR && colorModeFromStorage.toInt() != 0) {
    colorMode = colorModeFromStorage.toInt();
  }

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

/**
 * Main loop (workhorse)
 */
void mainLoop() {
  yield();
  NetManager::checkConnection();

  // GLOW_WORM_LUCIFERIN, serial connection with Firefly Luciferin
#ifdef TARGET_GLOWWORMLUCIFERINFULL
  if (effect == Effect::GlowWorm && Serial.peek() != -1) {
    // Using peek() instead of available() because it's non blocking
#else
    if (Serial.peek() != -1) {
#endif

    // Buffer contains bloated data, it's too big, flush it
    if (Serial.available() > DROP_THRESHOLD) {
      while (Serial.available() > 0) Serial.read();
      return;
    }

    if (!ledManager.led_state) ledManager.led_state = true;

    int i = 0;
    yield();
    int prefixLength = Serial.readBytes((byte*)pre, CONFIG_PREFIX_LENGTH);
    bool prefixOk = false;
    if (prefixLength == CONFIG_PREFIX_LENGTH) {
      if (pre[0] == prefix[0] && pre[1] == prefix[1] && pre[2] == prefix[2] && pre[3] == prefix[3] &&
        pre[4] == prefix[4] && pre[5] == prefix[5]) {
        prefixOk = true;
      }
    }
    // Buffer is not aligned, flush it
    if (!prefixOk) {
      while (Serial.available() > 0) Serial.read();
      return;
    }
    yield();
    int configLen = Serial.readBytes((byte*)config, CONFIG_NUM_PARAMS);
    if (configLen == CONFIG_NUM_PARAMS) {
      hi = config[i++];
      lo = config[i++];
      usbBrightness = config[i++];
      gpio = config[i++];
      baudRate = config[i++];
      whiteTemp = config[i++];
      fireflyEffect = config[i++];
      ldrEn = config[i++];
      ldrTo = config[i++];
      ldrInt = config[i++];
      ldrMn = config[i++];
      ldrAction = config[i++];
      fireflyColorMode = config[i++];
      fireflyColorOrder = config[i++];
      relaySerialPin = config[i++];
      relayInvPin = config[i++];
      sbSerialPin = config[i++];
      ldrSerialPin = config[i++];
      gpioClock = config[i++];
      chk = config[i++];

      if (breakLoop ||
          (chk == (hi ^ lo ^ usbBrightness ^ gpio ^ baudRate ^ whiteTemp ^ fireflyEffect
          ^ ldrEn ^ ldrTo ^ ldrInt ^ ldrMn ^ ldrAction ^ fireflyColorMode ^ fireflyColorOrder
          ^ relaySerialPin ^ relayInvPin ^ sbSerialPin ^ ldrSerialPin ^ gpioClock ^ 0x55))) {
        if (!breakLoop) {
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
            delay(DELAY_500);
            if (ldrAction == 2 && ldrPin != GPIO_DISABLED) {
              ldrDivider = ldrValue;
              ledManager.setLdr(ldrDivider);
            }
            else if (ldrAction == 3) {
              ldrDivider = LDR_DIVIDER;
              ledManager.setLdr(-1);
            }
          }

          // Pins is set to +10 because null values are zero, so GPIO 0 is 10, GPIO 1 is 11.
          if (relaySerialPin > 9 && sbSerialPin > 9 && ldrSerialPin > 9) {
            relaySerialPin = relaySerialPin - 10;
            sbSerialPin = sbSerialPin - 10;
            ldrSerialPin = ldrSerialPin - 10;

            if ((relayPin != relaySerialPin) || (sbPin != sbSerialPin) || (ldrPin != ldrSerialPin) || (relayInvPin ==
              10 && relInv) || (relayInvPin == 11 && !relInv)) {
              relayPin = relaySerialPin;
              sbPin = sbSerialPin;
              ldrPin = ldrSerialPin;
              relInv = relayInvPin == 11;
              ledManager.setPins(relayPin, sbPin, ldrPin, relInv, ledBuiltin);
            }
          }
          // Byte is limited to 255, use byte splitting via byte shifting
          uint16_t numLedFromLuciferin = (hi << 8) | lo;

          if (ledManager.dynamicLedNum != numLedFromLuciferin) {
            LedManager::setNumLed(numLedFromLuciferin);
            ledManager.reinitLEDTriggered = true;
          }

          if (ledManager.reinitLEDTriggered) {
            ledManager.reinitLEDTriggered = false;
            ledManager.initLeds();
            breakLoop = true;
          }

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

          // Read RLE (Run-Length Encoding) for compressed transmission
          byte rleMode = 0;

          static RleEntry rle[RLE_GRP_MAP_SIZE];
          static uint16_t totalPhys = 0; // Also validates subsequent frames sent without a map.
          uint8_t numRleEntries = 0;
          uint16_t numColorsToRead = numLedFromLuciferin;

          if (Serial.readBytes(&rleMode, 1) == 1) {
            if (rleMode == 1) {
              if (Serial.readBytes(&numRleEntries, 1) == 1) {
                if (numRleEntries > RLE_GRP_MAP_SIZE) {
                  while (Serial.available() > 0) Serial.read();
                  return;
                }

                uint16_t rleBytesCount = numRleEntries * 2;
                if (Serial.readBytes(reinterpret_cast<uint8_t*>(rle), rleBytesCount) == rleBytesCount) {
                  totalPhys = 0;
                  numColorsToRead = 0;
                  for (uint8_t entry = 0; entry < numRleEntries; entry++) {
                    totalPhys += uint16_t(rle[entry].count) * rle[entry].size;
                    numColorsToRead += rle[entry].count;
                  }
                } else {
                  while (Serial.available() > 0) Serial.read();
                  return;
                }
              } else {
                while (Serial.available() > 0) Serial.read();
                return;
              }
            }
          } else {
            while (Serial.available() > 0) Serial.read();
            return;
          }
          // RLE reading finished

          // RLE VALIDATION: ensure total physical LEDs match expected count
          if (totalPhys != numLedFromLuciferin) {
            // Invalid RLE map → avoid buffer overflow
            while (Serial.available() > 0) Serial.read();
            return;
          }
          // --- END RLE VALIDATION ---

          // Security clamp
          if (numColorsToRead > numLedFromLuciferin) {
            numColorsToRead = numLedFromLuciferin;
          }

          uint16_t physIndex = 0;
          uint16_t colorIndex = 0;
          uint8_t nextEntry = 0;
          uint16_t groupEnd = 0;
          uint8_t groupSize = 1;

          while (colorIndex < numColorsToRead) {
            byte r, g, b;
              if (Serial.readBytes(&r, 1) != 1) {
                while (Serial.available() > 0) Serial.read();
                return;
              }
              if (Serial.readBytes(&g, 1) != 1) {
                while (Serial.available() > 0) Serial.read();
                return;
              }
              if (Serial.readBytes(&b, 1) != 1) {
                while (Serial.available() > 0) Serial.read();
                return;
              }
              while (colorIndex == groupEnd && nextEntry < numRleEntries) {
                const RleEntry &entry = rle[nextEntry++];
                groupEnd += entry.count;
                groupSize = entry.size;
              }
              for (uint8_t rep = 0; rep < groupSize; rep++) {
                if (physIndex >= ledManager.dynamicLedNum) {
                  break;
                }
                setSerialPixel(physIndex++, r, g, b);
              }
              colorIndex++;
            }

          ledManager.lastLedUpdate = millis();
          framerateCounterSerial++;
          ledManager.ledShow();

        }
      }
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
