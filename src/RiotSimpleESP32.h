#pragma once

#if !defined(ARDUINO_ARCH_ESP32)
#error "RiotSimpleESP32.h requires the Espressif ESP32 Arduino core."
#endif

#include <Arduino.h>
#include <WiFi.h>
#include <esp_system.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <type_traits>
#include <cstring>
#include <time.h>

namespace riot_detail {
class MqttDevice {
 public:
  using CommandHandler = bool (*)(const char* commandKey, bool on);
  using ControlHandler = bool (*)(JsonVariantConst value);

  MqttDevice(PubSubClient& mqtt, const char* deviceKey, const char* password, const char* firmware)
      : mqtt_(mqtt), key_(deviceKey), password_(password), firmware_(firmware) {}

  void setCommandHandler(CommandHandler handler) { commandHandler_ = handler; }

  bool onControl(const char* controlKey, ControlHandler handler) {
    if (!validToken(controlKey, 48) || handler == nullptr) return false;
    for (auto& control : controls_) {
      if (control.key == controlKey || control.key.length() == 0) {
        control.key = controlKey;
        control.handler = handler;
        return true;
      }
    }
    return false;
  }

  void begin() {
    const String base = String("riot/v1/devices/") + key_;
    availabilityTopic_ = base + "/availability";
    heartbeatTopic_ = base + "/heartbeat";
    commandTopicPrefix_ = base + "/commands/";
    commandSubscription_ = base + "/commands/+";
    commandAckTopicPrefix_ = base + "/command-acks/";
    configurationTopic_ = base + "/configuration";
    // Keep a stable LAN keepalive; connection changes are pushed by the API.
    mqtt_.setKeepAlive(10);
    mqtt_.setBufferSize(512);
    instanceRef() = this;
    mqtt_.setCallback(mqttCallback);
  }

  void loop() {
    if (!mqtt_.connected()) connectWithBackoff();
    if (!mqtt_.connected()) return;
    mqtt_.loop();
    const unsigned long now = millis();
    if (now - lastHeartbeat_ >= 30000UL) {
      lastHeartbeat_ = now;
      StaticJsonDocument<384> heartbeat;
      heartbeat["deviceKey"] = key_;
      heartbeat["sentAt"] = isoTime();
      heartbeat["uptimeSeconds"] = now / 1000UL;
      heartbeat["firmwareVersion"] = firmware_;
      heartbeat["wifiSsid"] = WiFi.SSID();
      heartbeat["ipAddress"] = WiFi.localIP().toString();
      String message;
      serializeJson(heartbeat, message);
      mqtt_.publish(heartbeatTopic_.c_str(), message.c_str(), false);
    }
  }

  bool publishTelemetry(const char* streamKey, const char* messageId, const char* valueJson) {
    if (!mqtt_.connected() || !validToken(streamKey, 64) || !validToken(messageId, 64) || valueJson == nullptr) return false;
    const String topic = String("riot/v1/devices/") + key_ + "/telemetry/" + streamKey;
    const String payload = String("{\"messageId\":\"") + messageId + "\",\"timestamp\":\"" + isoTime() +
        "\",\"value\":" + valueJson + "}";
    return mqtt_.publish(topic.c_str(), payload.c_str(), false);
  }

  bool virtualWrite(const char* streamKey, const char* messageId, const char* valueJson) {
    return publishTelemetry(streamKey, messageId, valueJson);
  }

  bool connected() const { return mqtt_.connected(); }

  bool publishConfiguration(const char* manifestJson) {
    if (!mqtt_.connected() || manifestJson == nullptr || strlen(manifestJson) > 16384) return false;
    return mqtt_.publish(configurationTopic_.c_str(), manifestJson, false);
  }

 private:
  PubSubClient& mqtt_;
  const char* key_;
  const char* password_;
  const char* firmware_;
  String availabilityTopic_;
  String heartbeatTopic_;
  String commandTopicPrefix_;
  String commandSubscription_;
  String commandAckTopicPrefix_;
  String configurationTopic_;
  CommandHandler commandHandler_ = nullptr;
  struct RegisteredControl { String key; ControlHandler handler = nullptr; } controls_[50];
  struct RecentCommand { String id; bool succeeded; String errorCode; } recentCommands_[16];
  size_t recentCommandCursor_ = 0;
  unsigned long lastAttempt_ = 0;
  unsigned long lastHeartbeat_ = 0;
  unsigned long retryDelay_ = 1000;

  bool validToken(const char* value, size_t maxLength) {
    if (value == nullptr) return false;
    const size_t length = strlen(value);
    if (length == 0 || length > maxLength) return false;
    for (size_t i = 0; i < length; ++i) {
      const char c = value[i];
      if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
  }

  static MqttDevice*& instanceRef() {
    static MqttDevice* instance = nullptr;
    return instance;
  }

  static void mqttCallback(char* topic, byte* payload, unsigned int length) {
    MqttDevice* instance = instanceRef();
    if (instance) instance->handleCommand(topic, payload, length);
  }

  bool findRecent(const String& id, bool& succeeded, String& errorCode) {
    for (const auto& recent : recentCommands_) {
      if (recent.id == id) {
        succeeded = recent.succeeded;
        errorCode = recent.errorCode;
        return true;
      }
    }
    return false;
  }

  void remember(const String& id, bool succeeded, const String& errorCode) {
    recentCommands_[recentCommandCursor_].id = id;
    recentCommands_[recentCommandCursor_].succeeded = succeeded;
    recentCommands_[recentCommandCursor_].errorCode = errorCode;
    recentCommandCursor_ = (recentCommandCursor_ + 1) % 16;
  }

  void handleCommand(char* topic, byte* payload, unsigned int length) {
    const String incomingTopic(topic);
    if (!incomingTopic.startsWith(commandTopicPrefix_)) return;
    JsonDocument document;
    if (deserializeJson(document, payload, length)) return;
    const char* commandId = document["commandId"];
    const char* commandKey = document["commandKey"];
    const String topicCommandId = incomingTopic.substring(commandTopicPrefix_.length());
    if (!commandId || !commandKey || topicCommandId != commandId || !validToken(commandId, 36)) return;

    bool succeeded = false;
    String errorCode;
    if (!findRecent(commandId, succeeded, errorCode)) {
      JsonObjectConst data = document["payload"].as<JsonObjectConst>();
      const bool validPayload = data.size() == 1 && data["on"].is<bool>();
      const int64_t expiresAtMs = document["expiresAtMs"] | static_cast<int64_t>(0);
      const time_t currentTime = time(nullptr);
      const bool expired = expiresAtMs > 0 && currentTime >= 1700000000 && static_cast<int64_t>(currentTime) * 1000 >= expiresAtMs;
      if (expired) {
        errorCode = "command_expired";
      } else if (strcmp(commandKey, "set_led") == 0 && (!validPayload || !commandHandler_)) {
        errorCode = "invalid_payload";
      } else if (strcmp(commandKey, "set_led") == 0) {
        succeeded = commandHandler_(commandKey, data["on"].as<bool>());
        if (!succeeded) errorCode = "execution_failed";
      } else {
        ControlHandler handler = nullptr;
        for (const auto& control : controls_) if (control.key == commandKey) { handler = control.handler; break; }
        JsonVariantConst value = data["value"];
        if (data.size() != 1 || value.isUnbound() || !handler) {
          errorCode = "unconfigured_control";
        } else {
          succeeded = handler(value);
          if (!succeeded) errorCode = "execution_failed";
        }
      }
      remember(commandId, succeeded, errorCode);
      Serial.printf("RIOT command %s: %s\n", commandKey, succeeded ? "succeeded" : "failed");
    } else {
      Serial.printf("RIOT duplicate command %s; resending acknowledgement\n", commandId);
    }
    publishCommandAck(commandId, succeeded, errorCode.c_str());
  }

  void publishCommandAck(const char* commandId, bool succeeded, const char* errorCode) {
    const String topic = commandAckTopicPrefix_ + commandId;
    const String payload = String("{\"commandId\":\"") + commandId + "\",\"status\":\"" +
        (succeeded ? "succeeded" : "failed") + "\",\"completedAt\":\"" + isoTime() +
        "\",\"error\":\"" + (succeeded ? "" : errorCode) + "\"}";
    mqtt_.publish(topic.c_str(), payload.c_str(), false);
  }

  String isoTime() {
    time_t now = time(nullptr);
    struct tm timeInfo;
    if (now < 1700000000 || !gmtime_r(&now, &timeInfo)) return "1970-01-01T00:00:00.000Z";
    char out[25];
    strftime(out, sizeof(out), "%Y-%m-%dT%H:%M:%S.000Z", &timeInfo);
    return String(out);
  }

  void connectWithBackoff() {
    const unsigned long now = millis();
    if (now - lastAttempt_ < retryDelay_) return;
    lastAttempt_ = now;
    const String will = String("{\"deviceKey\":\"") + key_ + "\",\"status\":\"offline\",\"timestamp\":\"" + isoTime() + "\"}";
    const bool connected = mqtt_.connect(key_, key_, password_, availabilityTopic_.c_str(), 1, true, will.c_str());
    if (!connected) {
      retryDelay_ = min(retryDelay_ * 2UL, 30000UL);
      Serial.printf("RIOT MQTT connection failed (PubSubClient state %d); retrying in %lu s\n",
          mqtt_.state(), retryDelay_ / 1000UL);
      return;
    }
    Serial.println("RIOT MQTT connected; publishing online status and heartbeat.");
    retryDelay_ = 1000;
    const String online = String("{\"deviceKey\":\"") + key_ + "\",\"status\":\"online\",\"timestamp\":\"" + isoTime() + "\"}";
    mqtt_.publish(availabilityTopic_.c_str(), online.c_str(), true);
    mqtt_.subscribe(commandSubscription_.c_str(), 1);
    lastHeartbeat_ = 0;
  }
};
} // namespace riot_detail

// Convenience facade for common ESP32 projects. Keep credentials in the sketch
// or a local secrets header; this file contains no device-specific secrets.
class RiotSimpleESP32 {
 public:
  using ControlHandler = riot_detail::MqttDevice::ControlHandler;

  RiotSimpleESP32(const char* deviceKey, const char* devicePassword, const char* firmwareVersion)
      : mqtt_(network_), device_(mqtt_, deviceKey, devicePassword, firmwareVersion), deviceKey_(deviceKey), firmwareVersion_(firmwareVersion), bootId_(esp_random()) {}

  bool riotConnect(const char* wifiSsid, const char* wifiPassword, const char* brokerHost, uint16_t brokerPort = 1883) {
    if (!wifiSsid || !wifiPassword || !brokerHost || brokerHost[0] == '\0') return false;
    wifiSsid_ = wifiSsid;
    wifiPassword_ = wifiPassword;
    mqtt_.setServer(brokerHost, brokerPort);
    if (!started_) {
      device_.begin();
      started_ = true;
    }
    mqtt_.setBufferSize(8192);
    WiFi.mode(WIFI_STA);
    WiFi.begin(wifiSsid_, wifiPassword_);
    const unsigned long startedAt = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - startedAt < 30000UL) delay(250);
    if (WiFi.status() != WL_CONNECTED) return false;
    Serial.print("RIOT Wi-Fi connected. ESP32 IP: ");
    Serial.println(WiFi.localIP());
    return true;
  }

  void loop() {
    if (WiFi.status() != WL_CONNECTED) {
      const unsigned long now = millis();
      if (wifiSsid_ && now - lastWifiAttempt_ >= 5000UL) {
        lastWifiAttempt_ = now;
        WiFi.begin(wifiSsid_, wifiPassword_);
      }
      return;
    }
    device_.loop();
    const bool connected = device_.connected();
    const unsigned long now = millis();
    const bool justConnected = connected && !wasConnected_;
    if (connected && (justConnected || now - lastManifestAt_ >= 60000UL)) {
      publishManifest();
      lastManifestAt_ = now;
    }
    if (justConnected && onboardLedEnabled_) virtualWrite("onboard_led_state", onboardLedState_);
    if (connected && uptimeTelemetryEnabled_ && now - lastUptimeAt_ >= 1000UL) {
      lastUptimeAt_ = now;
      virtualWrite("uptime_seconds", now / 1000UL);
    }
    wasConnected_ = connected;
  }

  bool connected() const { return WiFi.status() == WL_CONNECTED && device_.connected(); }

  int mqttState() { return mqtt_.state(); }

  bool onControl(const char* key, ControlHandler handler) { return device_.onControl(key, handler); }

  bool addDatastream(const char* key, const char* name, const char* dataType, const char* unit = nullptr, const char* description = nullptr) {
    if (!validKey(key, 64) || !name || !name[0] || strlen(name) > 100 || !validDataType(dataType)) return false;
    for (auto& stream : streams_) {
      if (stream.key == key || stream.key.length() == 0) {
        stream.key = key;
        stream.name = name;
        stream.dataType = dataType;
        stream.unit = unit ? unit : "";
        stream.description = description ? description : "";
        return true;
      }
    }
    return false;
  }

  bool enableDefaultUptimeTelemetry() {
    if (!addDatastream("uptime_seconds", "Uptime", "INTEGER", "s", "Seconds since the ESP32 started.")) return false;
    uptimeTelemetryEnabled_ = true;
    return true;
  }

  bool defineButton(const char* key, const char* name, ControlHandler handler, int pin = -1, const char* buttonLabel = "Trigger") {
    return defineControl(key, name, "BUTTON", handler, pin, 0, 0, 0, nullptr, nullptr, buttonLabel);
  }

  bool defineSwitch(const char* key, const char* name, ControlHandler handler, int pin = -1, const char* onLabel = "On", const char* offLabel = "Off") {
    return defineControl(key, name, "SWITCH", handler, pin, 0, 0, 0, onLabel, offLabel);
  }

  bool defineSlider(const char* key, const char* name, double minValue, double maxValue, double step, ControlHandler handler, int pin = -1) {
    if (!isfinite(minValue) || !isfinite(maxValue) || !isfinite(step) || minValue >= maxValue || step <= 0 || step > maxValue - minValue) return false;
    const double increments = (maxValue - minValue) / step;
    if (fabs(increments - round(increments)) > 1e-8) return false;
    return defineControl(key, name, "SLIDER", handler, pin, minValue, maxValue, step);
  }

  bool enableOnboardLed(int pin = 2, bool activeHigh = true) {
    if (pin < 0 || pin > 48) return false;
    onboardLedPin_ = pin;
    onboardLedActiveHigh_ = activeHigh;
    onboardLedState_ = false;
    onboardLedEnabled_ = true;
    activeInstance() = this;
    pinMode(onboardLedPin_, OUTPUT);
    digitalWrite(onboardLedPin_, onboardLedActiveHigh_ ? LOW : HIGH);
    const bool streamAdded = addDatastream("onboard_led_state", "Onboard LED state", "BOOLEAN", nullptr, "Current commanded state of the onboard LED.");
    const bool controlAdded = defineSwitch("onboard_led", "Onboard LED", handleOnboardLedControl, pin);
    device_.setCommandHandler(handleBuiltinLedCommand);
    return streamAdded && controlAdded;
  }

  template <typename Integer>
  typename std::enable_if<std::is_integral<Integer>::value && !std::is_same<Integer, bool>::value, bool>::type
  virtualWrite(const char* streamKey, Integer value) { return writeNumber(streamKey, String(value)); }
  bool virtualWrite(const char* streamKey, double value) {
    if (!isfinite(value)) return false;
    return writeNumber(streamKey, String(value, 6));
  }
  bool virtualWrite(const char* streamKey, bool value) { return writeJson(streamKey, value ? "true" : "false"); }
  bool virtualWrite(const char* streamKey, const char* value) {
    JsonDocument document;
    document.set(value ? value : "");
    char json[2050];
    const size_t length = serializeJson(document, json, sizeof(json));
    return length > 0 && length < sizeof(json) && writeJson(streamKey, json);
  }

  bool virtualWriteJson(const char* streamKey, const char* jsonScalar) { return writeJson(streamKey, jsonScalar); }

 private:
  WiFiClient network_;
  PubSubClient mqtt_;
  riot_detail::MqttDevice device_;
  struct ManifestStream { String key; String name; String dataType; String unit; String description; } streams_[50];
  struct ManifestControl { String key; String name; String type; String onLabel; String offLabel; String buttonLabel; int pin = -1; double min = 0; double max = 0; double step = 0; } controls_[50];
  const char* deviceKey_;
  const char* firmwareVersion_;
  const char* wifiSsid_ = nullptr;
  const char* wifiPassword_ = nullptr;
  uint32_t bootId_;
  uint32_t sequence_ = 0;
  unsigned long lastWifiAttempt_ = 0;
  unsigned long lastManifestAt_ = 0;
  bool started_ = false;
  bool wasConnected_ = false;
  bool uptimeTelemetryEnabled_ = false;
  unsigned long lastUptimeAt_ = 0;
  bool onboardLedEnabled_ = false;
  bool onboardLedActiveHigh_ = true;
  bool onboardLedState_ = false;
  int onboardLedPin_ = 2;

  static RiotSimpleESP32*& activeInstance() {
    static RiotSimpleESP32* instance = nullptr;
    return instance;
  }

  static bool handleBuiltinLedCommand(const char*, bool on) {
    RiotSimpleESP32* instance = activeInstance();
    return instance && instance->setOnboardLedState(on);
  }

  static bool handleOnboardLedControl(JsonVariantConst value) {
    RiotSimpleESP32* instance = activeInstance();
    if (!instance || !value.is<bool>()) return false;
    return instance->setOnboardLedState(value.as<bool>());
  }

  bool setOnboardLedState(bool on) {
    if (!onboardLedEnabled_) return false;
    digitalWrite(onboardLedPin_, on == onboardLedActiveHigh_ ? HIGH : LOW);
    onboardLedState_ = on;
    virtualWrite("onboard_led_state", onboardLedState_);
    return true;
  }

  bool writeNumber(const char* streamKey, const String& json) { return writeJson(streamKey, json.c_str()); }
  bool writeJson(const char* streamKey, const char* valueJson) {
    const String messageId = String(bootId_, HEX) + "_" + String(++sequence_);
    return device_.virtualWrite(streamKey, messageId.c_str(), valueJson);
  }

  bool validKey(const char* key, size_t maxLength) const {
    if (!key || !key[0] || strlen(key) > maxLength || key[0] < 'a' || key[0] > 'z') return false;
    for (size_t i = 1; key[i]; ++i) {
      const char c = key[i];
      if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
  }

  bool validDataType(const char* dataType) const {
    return dataType && (strcmp(dataType, "NUMBER") == 0 || strcmp(dataType, "INTEGER") == 0 || strcmp(dataType, "BOOLEAN") == 0 || strcmp(dataType, "STRING") == 0);
  }

  bool defineControl(const char* key, const char* name, const char* type, ControlHandler handler, int pin, double minValue = 0, double maxValue = 0, double step = 0, const char* onLabel = nullptr, const char* offLabel = nullptr, const char* buttonLabel = nullptr) {
    if (!validKey(key, 48) || !name || !name[0] || strlen(name) > 100 || (pin < -1 || pin > 48)) return false;
    if (strcmp(type, "SWITCH") == 0 && ((!onLabel || !onLabel[0] || strlen(onLabel) > 24) || (!offLabel || !offLabel[0] || strlen(offLabel) > 24))) return false;
    if (strcmp(type, "BUTTON") == 0 && (!buttonLabel || !buttonLabel[0] || strlen(buttonLabel) > 24)) return false;
    if (!device_.onControl(key, handler)) return false;
    for (auto& control : controls_) {
      if (control.key == key || control.key.length() == 0) {
        control.key = key;
        control.name = name;
        control.type = type;
        control.onLabel = onLabel ? onLabel : "";
        control.offLabel = offLabel ? offLabel : "";
        control.buttonLabel = buttonLabel ? buttonLabel : "";
        control.pin = pin;
        control.min = minValue;
        control.max = maxValue;
        control.step = step;
        return true;
      }
    }
    return false;
  }

  void publishManifest() {
    JsonDocument document;
    document["deviceKey"] = deviceKey_;
    document["firmwareVersion"] = firmwareVersion_;
    JsonArray datastreams = document["datastreams"].to<JsonArray>();
    for (const auto& stream : streams_) {
      if (!stream.key.length()) continue;
      JsonObject row = datastreams.add<JsonObject>();
      row["key"] = stream.key;
      row["name"] = stream.name;
      row["dataType"] = stream.dataType;
      if (stream.unit.length()) row["unit"] = stream.unit;
      if (stream.description.length()) row["description"] = stream.description;
    }
    JsonArray declaredControls = document["controls"].to<JsonArray>();
    for (const auto& control : controls_) {
      if (!control.key.length()) continue;
      JsonObject row = declaredControls.add<JsonObject>();
      row["key"] = control.key;
      row["name"] = control.name;
      row["type"] = control.type;
      if (control.type == "SWITCH") { row["onLabel"] = control.onLabel; row["offLabel"] = control.offLabel; }
      if (control.type == "BUTTON") row["buttonLabel"] = control.buttonLabel;
      if (control.pin >= 0) row["pin"] = control.pin;
      if (control.type == "SLIDER") {
        row["min"] = control.min;
        row["max"] = control.max;
        row["step"] = control.step;
      }
    }
    String json;
    serializeJson(document, json);
    if (json.length() <= 7000) device_.publishConfiguration(json.c_str());
  }
};
