/*
  MatterManager.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#ifdef GLOW_WORM_MATTER

#include <FS.h>
#include <Arduino.h>
#include <ETH.h>
#include <Matter.h>
#include <Preferences.h>
#include <WiFi.h>
#include <app/server/Server.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <mdns.h>
#include <platform/PlatformManager.h>
#include <qrcode.h>
#include <sdkconfig.h>
#include <setup_payload/OnboardingCodesUtil.h>
#include <setup_payload/QRCodeSetupPayloadGenerator.h>
#include <setup_payload/SetupPayload.h>

#include "Globals.h"
#include "NetManager.h"
#include "MatterManager.h"

// The Matter requestor writes through ESP-IDF rather than the signed Arduino updater.
#if defined(CONFIG_ENABLE_OTA_REQUESTOR) && CONFIG_ENABLE_OTA_REQUESTOR
#error "Luciferin Matter builds require the SDK OTA requestor to be disabled"
#endif

namespace {

MatterEnhancedColorLight light;
constexpr const char *pairingPreferences = "gw-matter";
constexpr const char *passcodeKey = "passcode";
constexpr unsigned long matterStartRetryMs = 5000;

enum class PairingReset { idle, scheduled, restarting };
PairingReset pairingReset = PairingReset::idle;
unsigned long resetRequestedAt = 0;

struct LightState {
  bool on;
  uint8_t level;
  espRgbColor_t rgb;
};

// Matter callbacks run on the CHIP task. The Arduino loop consumes these fields
// under the CHIP stack lock and applies the command after releasing the lock.
struct LightChanges {
  bool power = false;
  bool level = false;
  bool color = false;
  LightState state{};

  bool any() const { return power || level || color; }
};

LightChanges pending;
LightState reported{};
bool publishing = false;

// Matter sets the shared mDNS responder's primary hostname when it publishes its services.
// Keep the configured Glow Worm name reachable at the selected interface's IPv4 address.
void updateMdnsAlias() {
  static unsigned long lastCheck = 0;
  const unsigned long now = millis();
  if (now - lastCheck < 2000) return;
  lastCheck = now;

  static uint32_t publishedIp = 0;
  const uint32_t ip = NetManager::wifiDisabled()
                      ? (ETH.connected() && ETH.hasIP() ? uint32_t(ETH.localIP()) : 0)
                      : (WiFi.status() == WL_CONNECTED ? uint32_t(WiFi.localIP()) : 0);
  const char *name = deviceName.c_str();
  if (!ip) {
    if (publishedIp && mdns_delegate_hostname_remove(name) == ESP_OK) publishedIp = 0;
    return;
  }
  char primary[MDNS_NAME_BUF_LEN];
  if (mdns_hostname_get(primary) != ESP_OK || !strcasecmp(primary, name)) return;

  const bool exists = mdns_hostname_exists(name);
  if (exists && publishedIp == ip) return;
  mdns_ip_addr_t address{};
  address.addr.type = ESP_IPADDR_TYPE_V4;
  address.addr.u_addr.ip4.addr = ip;
  const esp_err_t result = exists ? mdns_delegate_hostname_set_address(name, &address)
                                  : mdns_delegate_hostname_add(name, &address);
  if (result == ESP_OK) publishedIp = ip;
}

LightState readLight() {
  return {ledManager.stateOn, brightness, {ledManager.red, ledManager.green, ledManager.blue}};
}

bool sameColor(espRgbColor_t first, espRgbColor_t second) {
  return first.r == second.r && first.g == second.g && first.b == second.b;
}

uint8_t matterLevel(uint8_t level) {
  return max(1, (level * 254 + 127) / 255);
}

espHsvColor_t matterColor(const LightState &state) {
  espHsvColor_t hsv = espRgbColorToHsvColor(state.rgb);
  hsv.h = min(static_cast<uint8_t>(hsv.h), uint8_t{254});
  hsv.s = (hsv.s * 254 + 127) / 255;
  hsv.v = matterLevel(state.level);
  return hsv;
}

uint32_t newPasscode(uint32_t previous) {
  uint32_t passcode;
  do {
    passcode = 1 + esp_random() % 99999998;
  } while (passcode == previous || !chip::SetupPayload::IsValidSetupPIN(passcode));
  return passcode;
}

bool configurePairing() {
  Preferences preferences;
  if (!preferences.begin(pairingPreferences)) {
    return false;
  }
  uint32_t passcode = preferences.getUInt(passcodeKey, 0);
  uint16_t discriminator = preferences.getUShort("discriminator", 0xffff);
  if (!chip::SetupPayload::IsValidSetupPIN(passcode)) {
    passcode = newPasscode(passcode);
    if (preferences.putUInt(passcodeKey, passcode) != sizeof(passcode)) {
      return false;
    }
  }
  if (discriminator > 0x0fff) {
    discriminator = esp_random() & 0x0fff;
    if (preferences.putUShort("discriminator", discriminator) != sizeof(discriminator)) {
      return false;
    }
  }
  return Matter.setSetupPasscode(passcode) && Matter.setSetupDiscriminator(discriminator);
}

bool authorizePairingReset() {
  server.sendHeader(F("Cache-Control"), F("no-store"));
  if (OTApass.isEmpty() || OTApass == F("XXX")) {
    return true;
  }
  if (!server.authenticate([](HTTPAuthMethod mode, String username, String[]) -> String * {
    return mode == DIGEST_AUTH && username.equalsConstantTime(F("admin")) ? new String(OTApass) : nullptr;
  })) {
    server.requestAuthentication(DIGEST_AUTH, "Glow Worm Matter");
    return false;
  }
  return true;
}

bool pairingWindowOpen() {
  return chip::Server::GetInstance().GetCommissioningWindowManager().IsCommissioningWindowOpen();
}

void writeQrRows(esp_qrcode_handle_t qr, void *context) {
  auto &response = *static_cast<JsonDocument *>(context);
  JsonArray rows = response["qrRows"].to<JsonArray>();
  const int size = esp_qrcode_get_size(qr);
  String row;
  row.reserve(size);
  for (int y = 0; y < size; ++y) {
    row.clear();
    for (int x = 0; x < size; ++x) {
      row += esp_qrcode_get_module(qr, x, y) ? '1' : '0';
    }
    rows.add(row);
  }
}

void sendPairingCode() {
  server.sendHeader(F("Cache-Control"), F("no-store"));
  if (pairingReset != PairingReset::idle) {
    server.send(503, F("application/json"), F("{\"status\":\"resetting\"}"));
    return;
  }
  auto &platform = chip::DeviceLayer::PlatformMgr();
  if (!Matter.isStackStarted() || !platform.TryLockChipStack()) {
    server.send(503, F("application/json"), F("{\"status\":\"unavailable\"}"));
    return;
  }
  const bool paired = Matter.isDeviceCommissioned();
  const bool open = !paired && pairingWindowOpen();
  const String code = open ? Matter.getManualPairingCode() : String();
  char qrText[chip::QRCodeBasicSetupPayloadGenerator::kMaxQRCodeBase38RepresentationLength + 1]{};
  chip::MutableCharSpan qr(qrText);
  const chip::RendezvousInformationFlags discovery(chip::RendezvousInformationFlag::kOnNetwork);
  const bool hasQr = open && GetQRCode(qr, discovery) == CHIP_NO_ERROR;
  platform.UnlockChipStack();

  if (paired) {
    server.send(200, F("application/json"), F("{\"status\":\"paired\"}"));
  } else if (!open) {
    server.send(409, F("application/json"), F("{\"status\":\"closed\"}"));
  } else {
    JsonDocument response;
    response["status"] = "ready";
    response["pairingCode"] = code;
    if (hasQr) {
      esp_qrcode_config_t config = ESP_QRCODE_CONFIG_DEFAULT();
      config.display_func_with_cb = writeQrRows;
      config.user_data = &response;
      esp_qrcode_generate(&config, qrText);
    }
    if (code.isEmpty() && response["qrRows"].isNull()) {
      server.send(503, F("application/json"), F("{\"status\":\"unavailable\"}"));
      return;
    }
    String payload;
    serializeJson(response, payload);
    server.send(200, F("application/json"), payload);
  }
}

void requestPairingReset() {
  if (!authorizePairingReset()) {
    return;
  }
  // Requiring a JSON POST prevents a cross-origin form from using cached credentials.
  String mediaType = server.header(F("Content-Type"));
  const int parameters = mediaType.indexOf(';');
  if (parameters >= 0) {
    mediaType.remove(parameters);
  }
  mediaType.trim();
  if (!mediaType.equalsIgnoreCase(F("application/json"))) {
    server.send(415, F("application/json"), F("{\"error\":\"Send application/json.\"}"));
    return;
  }
  JsonDocument command;
  if (deserializeJson(command, server.arg(F("plain"))) || !command["reset"].is<bool>() ||
      !command["reset"].as<bool>()) {
    server.send(400, F("application/json"), F("{\"error\":\"Confirm reset with reset: true.\"}"));
    return;
  }
  if (!Matter.isStackStarted()) {
    server.send(503, F("application/json"), F("{\"error\":\"Matter is not ready.\"}"));
    return;
  }
  if (pairingReset == PairingReset::idle) {
    Preferences preferences;
    if (!preferences.begin(pairingPreferences) ||
        preferences.putUInt(passcodeKey, newPasscode(preferences.getUInt(passcodeKey, 0))) != sizeof(uint32_t)) {
      server.send(500, F("application/json"), F("{\"error\":\"Could not save a new Matter passcode.\"}"));
      return;
    }
    resetRequestedAt = millis();
    pairingReset = PairingReset::scheduled;
  }
  server.send(202, F("application/json"), F("{\"status\":\"resetting\"}"));
}

/**
 * Creates the light endpoint with the current LED state and registers its command callbacks.
 * @return True if the endpoint was created, or false if endpoint initialization failed.
 */
bool createMatterLight() {
  reported = readLight();
  if (!light.begin(reported.on, matterColor(reported), matterLevel(reported.level),
                   DAYLIGHT_WHITE_COLOR_TEMPERATURE.ctMireds)) {
    return false;
  }
  light.onChangeOnOff([](bool on) {
    if (!publishing) {
      pending.power = true;
      pending.state.on = on;
    }
    return true;
  });
  light.onChangeBrightness([](uint8_t level) {
    if (!publishing) {
      pending.level = true;
      pending.state.level = (level * 255 + 127) / 254;
    }
    return true;
  });
  light.onChangeColorHSV([](espHsvColor_t hsv) {
    if (!publishing) {
      pending.color = true;
      const uint8_t saturation = (min(hsv.s, uint8_t{254}) * 255 + 127) / 254;
      pending.state.rgb = espHsvToRgbColor(hsv.h, saturation, 255);
    }
    return true;
  });
  light.onChangeColorTemperature([](uint16_t mireds) {
    if (!publishing && mireds != 0) {
      pending.color = true;
      pending.state.rgb = espCTToRgbColor(mireds);
    }
    return true;
  });
  return true;
}

/**
 * Starts Matter on the selected network, resuming after any completed setup steps.
 * @param network IP transport selected for this boot.
 * @return True if the stack started, or false if a startup step failed.
 */
bool startMatter(matterNetwork_t network) {
  static bool configured = false;
  if (!configured) {
    // Select the IP transport before creating the node and keep BLE off during streaming.
    if (!Matter.selectNetwork(network, true) || !configurePairing()) {
      return false;
    }
    Matter.setVendorName(AUTHOR);
    Matter.setProductName("Glow Worm Luciferin");
    Matter.setDeviceName("Glow Worm Luciferin");
    Matter.setSoftwareVersionString(VERSION);
    configured = true;
  }
  if (light.getEndPointId() == 0 && !createMatterLight()) {
    return false;
  }

  static bool ethernetPrepared = false;
  if (network == MATTER_NETWORK_ETHERNET && !ethernetPrepared) {
    // CHIP can initialize the Wi-Fi driver before applying the Ethernet selection.
    // Clear the driver's cached AP without joining it. Glow Worm retains its saved credentials.
    WiFi.persistent(true);
    const bool cleared = WiFi.STA.begin(false) && WiFi.disconnect(true, true);
    WiFi.mode(WIFI_OFF);
    if (!cleared) return false;
    ethernetPrepared = true;
  }
  Matter.begin();
  return Matter.isStackStarted();
}

/**
 * Starts or retries Matter once the configured interface has link-local IPv6.
 * The loop remains available between retries of IPv6 setup or Matter startup.
 * @return True when the Matter stack is running, or false while waiting to start.
 */
bool ensureMatterStarted() {
  if (Matter.isStackStarted()) {
    return true;
  }
  const bool ethernet = NetManager::wifiDisabled();
  if (ethernet ? !ETH.connected() : WiFi.status() != WL_CONNECTED) {
    return false;
  }

  const unsigned long now = millis();
  NetworkInterface &interface = ethernet ? static_cast<NetworkInterface &>(ETH) : WiFi.STA;
  static bool ipv6Requested = false;
  static unsigned long ipv6RequestedAt = 0;
  if (!ipv6Requested || (!interface.hasLinkLocalIPv6() && now - ipv6RequestedAt >= matterStartRetryMs)) {
    interface.enableIPv6();
    ipv6Requested = true;
    ipv6RequestedAt = now;
  }
  if (!interface.hasLinkLocalIPv6()) {
    return false;
  }

  static bool startupFailed = false;
  static unsigned long startupFailedAt = 0;
  if (startupFailed && now - startupFailedAt < matterStartRetryMs) {
    return false;
  }
  if (startMatter(ethernet ? MATTER_NETWORK_ETHERNET : MATTER_NETWORK_WIFI)) {
    return true;
  }
  startupFailed = true;
  startupFailedAt = millis();
  Serial.println(ethernet ? F("Matter over Ethernet could not start. Retrying.")
                          : F("Matter over Wi-Fi could not start. Retrying."));
  return false;
}

void publishLight(const LightState &state) {
  publishing = true;
  if (!sameColor(state.rgb, reported.rgb)) {
    light.setColorHSV(matterColor(state));
  }
  if (state.level != reported.level) {
    light.setBrightness(matterLevel(state.level));
  }
  if (state.on != reported.on) {
    light.setOnOff(state.on);
  }
  publishing = false;
  reported = state;
}

void applyChanges(const LightChanges &changes, bool streaming) {
  JsonDocument command;
  if (changes.power) {
    reported.on = changes.state.on;
    if (reported.on != ledManager.stateOn || (!reported.on && streaming)) {
      command["state"] = reported.on ? ON_CMD : OFF_CMD;
    }
  }
  if (changes.level) {
    reported.level = changes.state.level;
    if (reported.level != brightness) {
      command["brightness"] = reported.level;
    }
  }
  if (changes.color) {
    reported.rgb = changes.state.rgb;
    if (!sameColor(reported.rgb, readLight().rgb)) {
      JsonObject rgb = command["color"].to<JsonObject>();
      rgb["r"] = reported.rgb.r;
      rgb["g"] = reported.rgb.g;
      rgb["b"] = reported.rgb.b;
    }
  }
  if (!command.isNull()) {
    command["effect"] = "Solid";
    NetManager::setLeds(command);
    NetManager::setColor();
  }
}

} // namespace

void MatterManager::registerHttpHandlers() {
  const char *headers[] = {"Content-Type"};
  server.collectHeaders(headers, 1);
  server.on(F("/matter/pairing"), HTTP_GET, sendPairingCode);
  server.on(F("/matter/reset"), HTTP_POST, requestPairingReset);
}

/**
 * Services a pending reset, starts or retries the Matter stack, and synchronizes the light once running.
 */
void MatterManager::loop() {
  if (pairingReset != PairingReset::idle) {
    if (pairingReset == PairingReset::scheduled && millis() - resetRequestedAt >= DELAY_200) {
      pairingReset = PairingReset::restarting;
      Helpers::prepareRestart();
      Matter.decommission();
    }
    return;
  }
  if (!ensureMatterStarted()) {
    return;
  }

  updateMdnsAlias();
  static unsigned long lastSync = 0;
  static bool pairingCodePrinted = false;
  const unsigned long now = millis();
  if (now - lastSync < 100) {
    return;
  }
  auto &platform = chip::DeviceLayer::PlatformMgr();
  if (!platform.TryLockChipStack()) {
    return;
  }
  lastSync = now;
  const LightChanges changes = pending;
  pending = {};
  const bool streaming = effect == Effect::GlowWorm || effect == Effect::GlowWormWifi;
  // Streaming can change brightness on every packet. Track the light's
  // configured brightness separately from those per-frame changes.
  if (!changes.any()) {
    LightState state = readLight();
    if (streaming) {
      state.level = reported.level;
    }
    publishLight(state);
  }
  String pairingCode;
  if (!Serial || Matter.isDeviceCommissioned() || !pairingWindowOpen()) {
    pairingCodePrinted = false;
  } else if (!pairingCodePrinted) {
    pairingCode = Matter.getManualPairingCode();
    pairingCodePrinted = !pairingCode.isEmpty();
  }
  platform.UnlockChipStack();

  if (changes.any()) {
    applyChanges(changes, streaming);
  }
  if (!pairingCode.isEmpty()) {
    Serial.print(F("Matter pairing code: "));
    Serial.println(pairingCode);
  }
}

#endif
