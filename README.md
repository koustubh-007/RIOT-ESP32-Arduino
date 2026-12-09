# RIOT ESP32 Arduino Library

Arduino library for connecting ESP32 projects to the LI Blocks RIOT IoT platform.

The standalone Arduino library is distributed separately from the RIOT application. Arduino has accepted this repository into its Library Manager registry; its index may take up to 24 hours to refresh. Then search for **RiotSimpleESP32** in Arduino IDE's Library Manager. Release `v0.1.1` has the lint-clean package name matching `RiotSimpleESP32.h`. You can also install this repository as a ZIP library.

## Requirements

- An ESP32 board using Espressif's Arduino core
- A registered RIOT device key and device credential
- PubSubClient and ArduinoJson (installed automatically when supported by Library Manager)
- A reachable RIOT MQTT broker. For local Docker development, use the host PC's LAN IP and port 1883; do not use `localhost` from the ESP32.

## Basic usage

```cpp
#include <RiotSimpleESP32.h>

const char* WIFI_SSID = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";
const char* RIOT_HOST = "YOUR_RIOT_HOST_OR_LAN_IP";
const char* DEVICE_KEY = "YOUR_RIOT_DEVICE_KEY";
const char* DEVICE_CREDENTIAL = "YOUR_RIOT_DEVICE_CREDENTIAL";

RiotSimpleESP32 riot(DEVICE_KEY, DEVICE_CREDENTIAL, "1.0.0");

void setup() {
  Serial.begin(115200);
  riot.enableDefaultUptimeTelemetry();
  riot.enableOnboardLed();
  riot.riotConnect(WIFI_SSID, WIFI_PASSWORD, RIOT_HOST);
}

void loop() {
  riot.loop();
  delay(10);
}
```

`enableDefaultUptimeTelemetry()` registers `uptime_seconds` and publishes once per second. `enableOnboardLed()` registers the `onboard_led` switch and `onboard_led_state` Boolean stream (GPIO 2, active-high by default; board LED wiring can differ).

See `examples/` for a basic connection and a dashboard demo. The dashboard demo uses generated values for UI testing; it does not represent physical sensor readings.

## Available methods

- `riotConnect(ssid, password, brokerHost, port = 1883)` connects the ESP32 to Wi-Fi and configures its RIOT MQTT broker.
- `loop()` maintains Wi-Fi/MQTT, handles commands, and publishes manifests, heartbeat, and enabled uptime readings. Call frequently from Arduino `loop()`.
- `connected()` reports whether Wi-Fi and MQTT are connected.
- `mqttState()` returns the PubSubClient status code.
- `addDatastream(key, name, type, unit, description)` declares a RIOT stream (`NUMBER`, `INTEGER`, `BOOLEAN`, or `STRING`).
- `enableDefaultUptimeTelemetry()` declares and publishes the default uptime stream.
- `enableOnboardLed(pin = 2, activeHigh = true)` declares the default LED control and Boolean state stream.
- `defineButton(key, name, callback, pin = -1, buttonLabel = "Trigger")` declares a momentary event that sends one `true` command per press, with no retained on/off state. Its optional label appears in RIOT.
- `defineSwitch(key, name, callback, pin = -1, onLabel = "On", offLabel = "Off")` declares a Boolean toggle. Optional labels are displayed in RIOT while device commands remain `true`/`false`.
- `defineSlider(key, name, min, max, step, callback, pin = -1)` declares a bounded numeric control.
- `onControl(key, callback)` binds a callback to an existing control.
- `virtualWrite(key, value)` publishes integer, numeric, Boolean, or string telemetry.
- `virtualWriteJson(key, jsonScalar)` publishes a JSON scalar value.

Control callbacks have this form and should return `true` when the command succeeds:

```cpp
bool handleSwitch(JsonVariantConst value) {
  if (!value.is<bool>()) return false;
  // Apply the hardware action here.
  return true;
}
```

Keep Wi-Fi and device credentials out of public sketches and source control. The development sample uses unencrypted MQTT on a trusted LAN; use TLS and certificate validation for production deployments.
