#include <RiotSimpleESP32.h>
#include <math.h>

const char* WIFI_SSID = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";
const char* RIOT_HOST = "YOUR_RIOT_HOST_OR_LAN_IP";
const char* DEVICE_KEY = "YOUR_RIOT_DEVICE_KEY";
const char* DEVICE_CREDENTIAL = "YOUR_RIOT_DEVICE_CREDENTIAL";

RiotSimpleESP32 riot(DEVICE_KEY, DEVICE_CREDENTIAL, "dashboard-demo-1.0");
bool demoEnabled = true;
double demoLevel = 1.0;
unsigned long buttonPresses = 0;

bool handleDemoSwitch(JsonVariantConst value) {
  if (!value.is<bool>()) return false;
  demoEnabled = value.as<bool>();
  riot.virtualWrite("demo_switch_state", demoEnabled);
  riot.virtualWrite("demo_status", demoEnabled ? "Demo telemetry enabled" : "Demo telemetry paused");
  return true;
}

bool handleDemoButton(JsonVariantConst value) {
  (void)value;
  riot.virtualWrite("demo_button_presses", ++buttonPresses);
  riot.virtualWrite("demo_status", "Dashboard button pressed");
  return true;
}

bool handleDemoSlider(JsonVariantConst value) {
  if (!value.is<double>() && !value.is<int>()) return false;
  demoLevel = value.as<double>();
  riot.virtualWrite("demo_status", "Slider updated");
  return true;
}

void setup() {
  Serial.begin(115200);
  riot.enableDefaultUptimeTelemetry();
  riot.enableOnboardLed();

  riot.addDatastream("demo_temperature_c", "Demo temperature", "NUMBER", "°C");
  riot.addDatastream("demo_voltage_v", "Demo voltage", "NUMBER", "V");
  riot.addDatastream("demo_button_presses", "Button presses", "INTEGER", "presses");
  riot.addDatastream("demo_switch_state", "Demo switch state", "BOOLEAN");
  riot.addDatastream("demo_status", "Demo status", "STRING");

  riot.defineSwitch("demo_switch", "Pause demo telemetry", handleDemoSwitch);
  riot.defineButton("demo_button", "Count a press", handleDemoButton);
  riot.defineSlider("demo_level", "Demo signal level", 0.0, 3.0, 0.1, handleDemoSlider);

  if (!riot.riotConnect(WIFI_SSID, WIFI_PASSWORD, RIOT_HOST)) {
    Serial.println("Wi-Fi connection timed out; RIOT will retry in loop().");
  }
}

void loop() {
  riot.loop();
  static unsigned long lastReading = 0;
  static unsigned long lastStatus = 0;
  const unsigned long now = millis();

  // Simulated values for checking widgets. This board has no sensors attached.
  if (demoEnabled && now - lastReading >= 1000UL) {
    lastReading = now;
    const double wave = sin(now / 5000.0);
    riot.virtualWrite("demo_temperature_c", 24.0 + 2.0 * demoLevel * wave);
    riot.virtualWrite("demo_voltage_v", 3.0 + 0.3 * wave);
  }

  if (demoEnabled && now - lastStatus >= 5000UL) {
    lastStatus = now;
    riot.virtualWrite("demo_status", "ESP32 demo is running");
  }
  delay(5);
}
