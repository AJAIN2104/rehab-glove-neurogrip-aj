#include <ESP32Servo.h>
#include <WiFi.h>
#include <WebServer.h>
#include <esp_system.h>
#include "config.h"

// Original ESP32 DevKit pin mapping (not ESP32-C3/S3).
const int FLEX[4] = {32, 33, 34, 35};
const int SERVO[4] = {26, 27, 14, 25};
const int STOP_PIN = 23; // Normally-closed stop loop to GND; opening trips stop.
const uint32_t HOLD_MS = 4000, COOLDOWN_MS = 2000, LEASE_MS = 800;
Servo servos[4];
WebServer server(80);
int raw[4];
float filtered[4];
bool initialized = false, armed = false, ready[4] = {};
enum Phase { REST, HOLD, COOL };
Phase phase[4] = {REST, REST, REST, REST};
uint32_t changed[4] = {}, lastSample = 0, heartbeat = 0, bootId;
String serialCommand;

bool sensorFault() {
  if (!initialized) return true;
  for (int i=0; i<4; i++) if (raw[i] < 20 || raw[i] > 4075) return true;
  return false; // Rail check cannot detect all broken/disconnected sensors.
}

String fault() {
  if (digitalRead(STOP_PIN) != LOW) return "physical_stop";
  if (sensorFault()) return "sensor_rail";
  return "";
}

void stopAssistance() {
  armed = false;
  for (int i=0; i<4; i++) {
    servos[i].detach(); // Stops PWM; does NOT guarantee tendon release.
    phase[i] = REST;
    ready[i] = false;
  }
}

bool command(const String &cmd) {
  if (cmd == "STOP") { stopAssistance(); return true; }
  if (cmd == "HEARTBEAT") { if (!armed) return false; heartbeat=millis(); return true; }
  if (cmd != "ARM" || !ALLOW_ASSISTANCE || fault().length()) return false;
  if (armed) return false; // ARM is not a heartbeat or a way to restart a hold timer.
  for (int i=0; i<4; i++)
    if (REST_ANGLE[i] < 0 || REST_ANGLE[i] > 180 || BEND_ANGLE[i] < 0 ||
        BEND_ANGLE[i] > 180 || BEND_ANGLE[i] == REST_ANGLE[i]) return false;
  for (int i=0; i<4; i++) {
    servos[i].setPeriodHertz(50);
    servos[i].attach(SERVO[i], SERVO_MIN_US, SERVO_MAX_US);
    if (!servos[i].attached()) { stopAssistance(); return false; }
    servos[i].write(REST_ANGLE[i]);
    ready[i] = false; // Must first return below threshold before triggering.
    phase[i] = REST;
  }
  heartbeat=millis(); armed=true;
  return true;
}

String telemetry() {
  String out = "{\"type\":\"sample\",\"boot\":" + String(bootId) +
    ",\"ms\":" + String(lastSample) + ",\"raw\":[";
  for (int i=0; i<4; i++) { if(i) out+=","; out+=String((int)filtered[i]); }
  out += "],\"armed\":" + String(armed ? "true" : "false") +
    ",\"fault\":\"" + fault() + "\",\"assist_allowed\":" +
    String(ALLOW_ASSISTANCE ? "true" : "false") + "}";
  return out;
}

bool authorized() {
  if (server.header("X-Glove-Key") == DEVICE_KEY) return true;
  server.send(401,"application/json","{\"error\":\"unauthorized\"}");
  return false;
}

void setup() {
  Serial.begin(115200);
  pinMode(STOP_PIN, INPUT_PULLUP);
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);
  bootId = esp_random();
  WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);
  WiFi.softAP(AP_SSID, AP_PASSWORD);
  WiFi.begin(STA_SSID, STA_PASSWORD); // Nonblocking; AP works without router.
  const char *headers[] = {"X-Glove-Key"};
  server.collectHeaders(headers, 1);
  server.on("/api/data", HTTP_GET, []() {
    if (authorized()) { server.sendHeader("Cache-Control","no-store"); server.send(200,"application/json",telemetry()); }
  });
  server.on("/api/command", HTTP_POST, []() {
    if (!authorized()) return;
    String cmd=server.arg("plain"); cmd.trim();
    bool ok=command(cmd);
    server.send(ok ? 200 : 409,"application/json",ok ? "{\"ok\":true}" : "{\"error\":\"command rejected\"}");
  });
  server.begin();
  Serial.println("# AP: " + WiFi.softAPIP().toString());
}

void loop() {
  uint32_t now=millis();
  if (armed && (now-heartbeat > LEASE_MS || fault().length())) stopAssistance();
  server.handleClient();
  while (Serial.available()) {
    char c=Serial.read();
    if (c=='\n') { serialCommand.trim(); command(serialCommand); serialCommand=""; }
    else if (serialCommand.length()<32) serialCommand+=c;
    else serialCommand="";
  }
  now=millis();
  if (now-lastSample < 50) return;
  lastSample=now;
  for (int i=0; i<4; i++) {
    raw[i]=analogRead(FLEX[i]);
    filtered[i]=initialized ? filtered[i]+.25f*(raw[i]-filtered[i]) : raw[i];
  }
  initialized=true;
  if (armed && (now-heartbeat > LEASE_MS || fault().length())) stopAssistance();
  for (int i=0; i<4 && armed; i++) {
    bool bent=BEND_INCREASES[i] ? filtered[i]>THRESHOLD[i] : filtered[i]<THRESHOLD[i];
    bool released=BEND_INCREASES[i] ? filtered[i]<THRESHOLD[i]-100 : filtered[i]>THRESHOLD[i]+100;
    if (phase[i]==REST) {
      if (released) ready[i]=true;
      if (bent && ready[i]) { servos[i].write(BEND_ANGLE[i]); phase[i]=HOLD; changed[i]=now; ready[i]=false; }
    } else if (phase[i]==HOLD && now-changed[i]>=HOLD_MS) {
      servos[i].write(REST_ANGLE[i]); phase[i]=COOL; changed[i]=now;
    } else if (phase[i]==COOL && now-changed[i]>=COOLDOWN_MS) phase[i]=REST;
  }
  Serial.println(telemetry());
  static uint32_t lastIP=0;
  if (now-lastIP>10000 && WiFi.status()==WL_CONNECTED) {
    lastIP=now; Serial.println("# STA: " + WiFi.localIP().toString());
  }
}
