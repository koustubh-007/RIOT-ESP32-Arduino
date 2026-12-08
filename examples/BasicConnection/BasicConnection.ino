#include <RiotSimpleESP32.h>

const char* WIFI_SSID = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";
const char* RIOT_HOST = "YOUR_RIOT_HOST_OR_LAN_IP";
const uint16_t MQTT_PORT = 1883;
const char* DEVICE_KEY = "YOUR_RIOT_DEVICE_KEY";
const char* DEVICE_CREDENTIAL = "YOUR_RIOT_DEVICE_CREDENTIAL";

RiotSimpleESP32 riot(DEVICE_KEY, DEVICE_CREDENTIAL, "1.0.0");

void setup() {
  Serial.begin(115200);
  riot.enableDefaultUptimeTelemetry();
  riot.enableOnboardLed();

  if (!riot.riotConnect(WIFI_SSID, WIFI_PASSWORD, RIOT_HOST, MQTT_PORT)) {
    Serial.println("Wi-Fi connection timed out; RIOT will retry in loop().");
  }
}

void loop() {
  riot.loop();
  delay(10);
}
