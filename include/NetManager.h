/*
  NetManager.h - Glow Worm Luciferin for Firefly Luciferin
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

#ifndef GLOW_WORM_LUCIFERIN_NET_MANAGER_H
#define GLOW_WORM_LUCIFERIN_NET_MANAGER_H

#include <Arduino.h>
#include "Version.h"
#include "WebSettings.h"
#include "Globals.h"

#include "UdpFrameReceiver.h"

const uint8_t UDP_BR_MAX_BUFFER_SIZE = 50;

// Full ESP32 builds receive directly into the caller's buffer and send
// complete messages. NetworkUDP otherwise reserves a TX buffer per open port.
#if defined(ARDUINO_ARCH_ESP32) && defined(TARGET_GLOWWORMLUCIFERINFULL)
class LuciferinUDP {
    int fd = -1;
    IPAddress sender;
    uint16_t senderPort = 0;

public:
    bool begin(uint16_t port);
    void stop();
    int readPacket(char *buffer, size_t capacity);
    IPAddress remoteIP() const { return sender; }
    uint16_t remotePort() const { return senderPort; }
    void sendText(IPAddress destination, uint16_t port, const char *text);
    void sendText(IPAddress destination, uint16_t port, const __FlashStringHelper *text) {
        sendText(destination, port, reinterpret_cast<const char *>(text));
    }
};
#else
class LuciferinUDP : public WiFiUDP {
public:
    int readPacket(char *buffer, size_t capacity) {
        return parsePacket() > 0 ? read(buffer, capacity) : -1;
    }

    template<typename T>
    void sendText(IPAddress destination, uint16_t port, const T *text) {
        if (beginPacket(destination, port)) {
            print(text);
            endPacket();
        }
    }
};
#endif

class NetManager {

public:

    LuciferinUDP UDP;
    LuciferinUDP broadcastUDP;

    #define UDP_PORT 4210 // this value must match with the one in Firefly Luciferin
    #define UDP_BROADCAST_PORT 5001 // this value must match with the one in Firefly Luciferin
    char packet[UDP_MAX_BUFFER_SIZE];

    String lightStateTopic = "lights/glowwormluciferin";
    String updateStateTopic = "lights/glowwormluciferin/update";
    String helloTopic = "stat/glowwormluciferin/hello";
    String updateResultStateTopic = "lights/glowwormluciferin/update/result";
    String lightSetTopic = "lights/glowwormluciferin/set";
    String effectToGw = "lights/glowwormluciferin/effectToGw";
    String effectToFw = "lights/glowwormluciferin/effectToFf";
    String baseStreamTopic = "lights/glowwormluciferin/set/stream";
    String streamTopic = "lights/glowwormluciferin/set/stream";
    String unsubscribeTopic = "lights/glowwormluciferin/unsubscribe";
    String cmndReboot = "cmnd/glowwormluciferin/reboot";
    String firmwareConfigTopic = "lights/glowwormluciferin/firmwareconfig";
    String deviceTopic = "lights/glowwormluciferin/device";
    const char *BASE_TOPIC = "glowwormluciferin";
    String topicInUse = "glowwormluciferin";
    static constexpr const char *MQTT_PARAM = "mqttopic";
    static constexpr const char *TOPIC_FILENAME = "topic.json";
    bool servingWebPages = false;

    IPAddress remoteIpForUdp;
    IPAddress remoteIpForUdpBroadcast;

    [[maybe_unused]] static boolean firmwareUpgrade;
    static size_t updateSize;

    /** Processes a bounded UDP batch, checks frame age before display, then handles discovery. */
    void getUDPStream();

    static void fromMqttStreamToStrip(char *payload);

    static void httpCallback(bool (*callback)());

    void listenOnHttpGet();

    static void startUDP();

    static void stopUDP();

    static void swapTopicUnsubscribe();

    static void swapTopicReplace(const String &customtopic);

    static void swapTopicSubscribe();

    static bool processUpdate();

    static bool processMqttUpdate();

    static bool processJson();

    static bool processFirmwareConfig();

    static bool processFirmwareConfigWithReboot();

    static bool processGlowWormLuciferinRebootCmnd();

    static bool processSetIp();

    static bool processLDR();

    static bool processUnSubscribeStream();

    static void manageDisconnections();

    static void manageQueueSubscription();

    static void executeMqttSwap(const String &customtopic);

    static void callback(char *topic, byte *payload, unsigned int length);

    static void manageHardwareButton();

    static void sendStatus();

    static void checkConnection();

#if defined(ARDUINO_ARCH_ESP32) && defined(TARGET_GLOWWORMLUCIFERINFULL)
    /**
     * Checks the available Ethernet profiles before indexing the board tables.
     * @param device Ethernet selection from setup.json
     * @return true for a supported RMII profile, custom SPI or a supported SPI preset
     */
    static bool isEthernetDeviceSupported(int device);

    /** Loads LED segments and Ethernet preferences before LED initialization. */
    static void loadNetworkPreferences();
    static bool wifiDisabled();
    static void startEthernetOnly();
#endif

    static void setLeds();

    static void setLeds(JsonDocument &command);

    static void setColor();

    void manageAPSetting(bool isSettingRoot);

private:
    static UdpFrameReceiver udpFrames; ///< Shared by the UDP loop and the HTTP statistics endpoint.

#ifdef TARGET_GLOWWORMLUCIFERINFULL
    /**
     * Appends a formatted fragment to a status or HTTP response buffer.
     * @param buf destination buffer
     * @param size capacity including the terminator
     * @param len current payload length, updated only on success
     * @param fmt printf-style format followed by its arguments
     * @return false on a formatting error or truncation
     */
    static bool jsonAppend(char *buf, size_t size, size_t &len, const char *fmt, ...);

    /** @return The higher of the network and serial frame rates. */
    static float maxFramerate();
#endif

    static bool processJson(JsonDocument &command);

};

#endif //GLOW_WORM_LUCIFERIN_NET_MANAGER_H
