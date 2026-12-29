/*
  NetManagerHttp.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#ifdef TARGET_GLOWWORMLUCIFERINFULL

#include "NetManager.h"
#include "MatterManager.h"
#include <cmath>
#include <stdio.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <esp_system.h>
#include <esp_timer.h>
#endif

#ifndef NET_MANAGER_JSON_BUFFERS_ON_STACK
static char jsonPrefs[512];
#endif

namespace {
constexpr char OTA_UPLOAD_PATH[] = "/update";
constexpr char OTA_SIGNATURE_HEADER[] = "X-Luciferin-OTA-Signed";
constexpr char OTA_SIGNATURE_SUPPORTED[] = "1";

enum class UploadState : uint8_t { Idle, Receiving, Ready, Failed };
UploadState otaUploadState = UploadState::Idle;
size_t otaUploadBytes = 0;

/** Cancels an incomplete HTTP upload and releases the native update buffer. */
void cancelOtaUpload() {
  if (otaUploadState == UploadState::Receiving || otaUploadState == UploadState::Ready) {
#if defined(ESP8266)
    // HTTP writes leave at least one byte of capacity, so end() always aborts.
    Update.end();
#else
    Update.abort();
#endif
  }
  otaUploadState = UploadState::Failed;
}
} // namespace

/**
 * Registers the settings, UDP streaming counters, and signed OTA capabilities.
 */
void NetManager::listenOnHttpGet() {
  processUpdate();
  server.on(OTA_UPLOAD_PATH, HTTP_GET, []() {
    server.sendHeader(OTA_SIGNATURE_HEADER, OTA_SIGNATURE_SUPPORTED);
    server.send(200, F("text/plain"), F(""));
  });
  server.on(F("/"), []() {
    stopUDP();
    server.send_P(200, PSTR("text/html"), settingsPage, sizeof(settingsPage) - 1);
    startUDP();
  });
  // Cumulative since boot. Reading the counters leaves the stream socket open.
  server.on(F("/udpStats"), []() {
    const auto &s = udpFrames.stats;
    char data[224];
    snprintf(data, sizeof(data),
             "{\"packets\":%lu,\"received\":%lu,\"shown\":%lu,\"dropped\":%lu,"
             "\"incomplete\":%lu,\"rejectedPackets\":%lu,\"limitHits\":%lu,\"expired\":%lu}",
             (unsigned long)s.packets, (unsigned long)s.received, (unsigned long)s.shown,
             (unsigned long)s.dropped, (unsigned long)s.incomplete,
             (unsigned long)s.rejectedPackets, (unsigned long)s.limitHits, (unsigned long)s.expired);
    server.send(200, F("application/json"), data);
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
 * Parses the HTTP payload, optionally applies the new color, then acknowledges the request.
 * @param callback command handler to invoke before applying the color, or nullptr to parse only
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
 * Pauses UDP and parses the supplied IP into both remote addresses before resuming.
 * @return true after processing the request, regardless of address validity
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
 * Registers the HTTP upload route once. A complete multipart request is verified
 * before reporting success and rebooting. Failed or aborted uploads can be retried.
 * @return true when the route is registered
 */
bool NetManager::processUpdate() {
  if (firmwareUpgrade) return true;
  server.on(
    OTA_UPLOAD_PATH,
    HTTP_POST,
    []() {
      const bool ok = otaUploadState == UploadState::Ready && Update.end(true);
      if (!ok) {
        Update.printError(Serial);
        cancelOtaUpload();
      }
      otaUploadState = UploadState::Idle;
      server.sendHeader(F("Connection"), F("close"));
      server.send(ok ? 200 : 500, F("text/plain"), ok ? F("OK") : F("KO"));
      if (!ok) return;

      Serial.printf("Update success: %u bytes\n", static_cast<unsigned>(otaUploadBytes));
      if (mqttIP.length() > 0) {
        BootstrapManager::publish(netManager.updateResultStateTopic.c_str(), deviceName.c_str(), false);
      } else {
#if defined(ESP8266)
        if (netManager.remoteIpForUdp.isSet()) {
#else
        if (!netManager.remoteIpForUdp.toString().equals(F("0.0.0.0"))) {
#endif
          netManager.broadcastUDP.sendText(netManager.remoteIpForUdp, UDP_BROADCAST_PORT, deviceName.c_str());
        }
      }
      delay(DELAY_200);
      Helpers::safeRestart();
    },
    []() {
      HTTPUpload &upload = server.upload();
#if defined(ARDUINO_ARCH_ESP32)
      esp_task_wdt_reset();
#endif
      if (upload.status == UPLOAD_FILE_START) {
        if (otaUploadState != UploadState::Idle) {
          cancelOtaUpload();
          return;
        }
#if defined(ESP8266)
        // Use the entire multipart length as a strict upper bound. This keeps
        // the compressed image near the end of the staging area for eboot.
        const size_t capacity = upload.contentLength;
#else
        const size_t capacity = UPDATE_SIZE_UNKNOWN;
#endif
        otaUploadBytes = 0;
        Serial.printf("Update start: %s\n", upload.filename.c_str());
        otaUploadState = Update.begin(capacity, U_FLASH) ? UploadState::Receiving : UploadState::Failed;
      } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (otaUploadState != UploadState::Receiving) return;
#if defined(ESP8266)
        if (upload.currentSize >= Update.size() - otaUploadBytes) {
          cancelOtaUpload();
          return;
        }
#endif
        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
          Update.printError(Serial);
          cancelOtaUpload();
        } else {
          otaUploadBytes += upload.currentSize;
        }
      } else if (upload.status == UPLOAD_FILE_END) {
        if (otaUploadState == UploadState::Receiving) {
          otaUploadState = UploadState::Ready;
        }
      } else if (upload.status == UPLOAD_FILE_ABORTED) {
        cancelOtaUpload();
        otaUploadState = UploadState::Idle;
      }
    }
  );
  firmwareUpgrade = true;
  return true;
}

#endif
