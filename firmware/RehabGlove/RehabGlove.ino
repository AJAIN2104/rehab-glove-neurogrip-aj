#include <ESP32Servo.h>
#include <WiFi.h>
#include <WebServer.h>
#include <esp_system.h>
#include <Update.h>
#include <esp_ota_ops.h>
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
const char *FIRMWARE_VERSION = "0.2.0-ota";
bool otaBusy = false, otaSuccess = false, otaAuthorized = false;
size_t otaExpected = 0, otaReceived = 0;
uint32_t rebootAt = 0;
String otaError;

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
  if (cmd != "ARM" || !ALLOW_ASSISTANCE || fault().length() || otaBusy || rebootAt) return false;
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

bool hexDigest(const String &value) {
  if (value.length() != 32) return false;
  for (size_t i=0; i<value.length(); i++) if (!isxdigit((unsigned char)value[i])) return false;
  return true;
}

void receiveFirmware() {
  HTTPUpload &upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    otaAuthorized = server.header("X-Glove-Key") == DEVICE_KEY;
    otaSuccess = false; otaError = ""; otaReceived = 0; otaExpected = 0;
    if (!otaAuthorized) return;
    stopAssistance();
    otaBusy = true;
    String sizeHeader = server.header("X-Firmware-Size");
    bool digits = sizeHeader.length() > 0 && sizeHeader.length() < 9;
    for (size_t i=0; i<sizeHeader.length(); i++) if (!isDigit(sizeHeader[i])) digits = false;
    String md5 = server.header("X-Firmware-MD5");
    const esp_partition_t *partition = esp_ota_get_next_update_partition(nullptr);
    otaExpected = digits ? strtoul(sizeHeader.c_str(), nullptr, 10) : 0;
    if (!partition || otaExpected < 256 || otaExpected > partition->size || !hexDigest(md5)) {
      otaError = "Invalid size, digest, or missing OTA partition";
      return;
    }
    if (!Update.begin(otaExpected, U_FLASH) || !Update.setMD5(md5.c_str())) {
      otaError = "Could not begin firmware update";
      Update.abort();
    }
  } else if (upload.status == UPLOAD_FILE_WRITE && otaAuthorized && otaError.isEmpty()) {
    if (otaReceived + upload.currentSize > otaExpected || Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      otaError = "Firmware write failed";
      Update.abort();
    } else otaReceived += upload.currentSize;
  } else if (upload.status == UPLOAD_FILE_END && otaAuthorized) {
    if (otaError.isEmpty() && otaReceived == otaExpected && Update.end(false)) otaSuccess = true;
    else {
      if (otaError.isEmpty()) otaError = "Incomplete image or firmware validation failed";
      Update.abort();
    }
    otaBusy = false;
  } else if (upload.status == UPLOAD_FILE_ABORTED && otaAuthorized) {
    Update.abort(); otaBusy = false; otaSuccess = false; otaError = "Upload interrupted";
  }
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
  const char *headers[] = {"X-Glove-Key", "X-Firmware-Size", "X-Firmware-MD5"};
  server.collectHeaders(headers, 3);
  server.on("/api/data", HTTP_GET, []() {
    if (authorized()) { server.sendHeader("Cache-Control","no-store"); server.send(200,"application/json",telemetry()); }
  });
  server.on("/api/command", HTTP_POST, []() {
    if (!authorized()) return;
    String cmd=server.arg("plain"); cmd.trim();
    bool ok=command(cmd);
    server.send(ok ? 200 : 409,"application/json",ok ? "{\"ok\":true}" : "{\"error\":\"command rejected\"}");
  });
  server.on("/api/firmware", HTTP_GET, []() {
    if (!authorized()) return;
    const esp_partition_t *partition = esp_ota_get_next_update_partition(nullptr);
    server.send(200, "application/json", String("{\"ota\":true,\"version\":\"") + FIRMWARE_VERSION +
      "\",\"chip_id\":0,\"sketch_md5\":\"" + ESP.getSketchMD5() + "\",\"max_size\":" + String(partition ? partition->size : 0) + "}");
  });
  server.on("/api/firmware", HTTP_POST, []() {
    if (!authorized()) return;
    otaBusy = false;
    server.sendHeader("Connection", "close");
    bool accepted = otaAuthorized && otaSuccess;
    otaAuthorized = false; otaSuccess = false;
    if (accepted) {
      server.send(200, "application/json", "{\"ok\":true,\"rebooting\":true}");
      rebootAt = millis() + 300;
    } else {
      if (otaError.isEmpty()) otaError = "No valid firmware received";
      server.send(400, "application/json", String("{\"error\":\"") + otaError + "\"}");
    }
  }, receiveFirmware);
  server.begin();
  Serial.println("# AP: " + WiFi.softAPIP().toString());
}

void loop() {
  uint32_t now=millis();
  if (rebootAt && (int32_t)(now-rebootAt) >= 0) ESP.restart();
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
