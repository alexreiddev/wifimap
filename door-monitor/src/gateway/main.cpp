// Door monitor gateway: stays plugged in and on Wi-Fi, receives ESP-NOW packets
// from the battery door sensors, and turns them into phone alerts. It also
// alerts when a sensor stops checking in (dead battery, removed, out of range).

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <freertos/queue.h>

#include "alerts.h"
#include "load_config.h"
#include "protocol.h"

namespace {

struct Incoming {
  uint8_t mac[6];
  DoorPacket packet;
};

struct SensorInfo {
  bool used;
  uint8_t mac[6];
  char name[24];
  uint32_t lastSeq;
  uint32_t lastSeenMs;
  uint16_t heartbeatMinutes;
  DoorPacket last;
  bool offlineAlerted;
};

constexpr int MAX_SENSORS = 16;
SensorInfo sensors[MAX_SENSORS];
QueueHandle_t rxQueue;

// Runs in the Wi-Fi task: copy the packet out and return quickly.
#if ESP_IDF_VERSION_MAJOR >= 5
void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  const uint8_t* mac = info->src_addr;
#else
void onReceive(const uint8_t* mac, const uint8_t* data, int len) {
#endif
  if (!packetValid(data, len)) return;
  Incoming in;
  memcpy(in.mac, mac, 6);
  memcpy(&in.packet, data, sizeof(DoorPacket));
  in.packet.name[sizeof(in.packet.name) - 1] = '\0';
  xQueueSend(rxQueue, &in, 0);
}

SensorInfo* findSensor(const uint8_t* mac, bool create) {
  for (auto& s : sensors)
    if (s.used && memcmp(s.mac, mac, 6) == 0) return &s;
  if (!create) return nullptr;
  for (auto& s : sensors) {
    if (!s.used) {
      memset(&s, 0, sizeof(s));
      s.used = true;
      memcpy(s.mac, mac, 6);
      return &s;
    }
  }
  return nullptr;
}

void connectWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);  // modem sleep would make the gateway miss ESP-NOW packets
#ifdef WIFI_TX_POWER
  WiFi.setTxPower(WIFI_TX_POWER);
#endif
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("[wifi] connecting");
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(250);
    Serial.print('.');
    if (millis() - start > 60000) ESP.restart();
  }
  Serial.printf("\n[wifi] connected, channel %d, ip %s\n", WiFi.channel(),
                WiFi.localIP().toString().c_str());
}

// Alerts are retried for a while if the internet is down.
struct Outbox {
  static constexpr int N = 16;
  Alert items[N];
  int head = 0, count = 0;
  uint32_t nextTryMs = 0;
  void push(const Alert& a) {
    if (count == N) { head = (head + 1) % N; count--; }
    items[(head + count) % N] = a;
    count++;
  }
  void pump() {
    if (!count || millis() < nextTryMs || WiFi.status() != WL_CONNECTED) return;
    if (sendAlert(items[head])) {
      head = (head + 1) % N;
      count--;
      nextTryMs = 0;
    } else {
      nextTryMs = millis() + 15000;
    }
  }
} outbox;

void handlePacket(const Incoming& in) {
  const DoorPacket& p = in.packet;
  SensorInfo* s = findSensor(in.mac, true);
  if (!s) {
    Serial.println("[gw] sensor table full");
    return;
  }
  bool duplicate = s->lastSeenMs != 0 && p.seq == s->lastSeq;
  s->lastSeenMs = millis();
  s->lastSeq = p.seq;
  s->heartbeatMinutes = p.heartbeatMinutes;
  strncpy(s->name, p.name, sizeof(s->name) - 1);
  s->last = p;
  Serial.printf("[gw] %02X:%02X:%02X:%02X:%02X:%02X '%s' event=%u seq=%u%s\n",
                in.mac[0], in.mac[1], in.mac[2], in.mac[3], in.mac[4], in.mac[5], p.name,
                p.event, p.seq, duplicate ? " (duplicate)" : "");
  if (duplicate) return;

  if (s->offlineAlerted) {
    s->offlineAlerted = false;
    outbox.push({"📶 " + String(p.name) + " is back online.\n" + statusLine(p), false});
  }
  if (p.event == EVT_HEARTBEAT && !GATEWAY_FORWARD_HEARTBEATS) return;
  Alert a;
  if (formatAlert(p, a)) outbox.push(a);
}

void checkOffline() {
  for (auto& s : sensors) {
    if (!s.used || s.offlineAlerted || s.heartbeatMinutes == 0) continue;
    uint32_t limitMs = (uint32_t)OFFLINE_AFTER_MINUTES * 60000UL;
    // Scale with the sensor's own interval if it differs from ours.
    uint32_t sensorLimitMs = (uint32_t)(3UL * s.heartbeatMinutes + 10) * 60000UL;
    if (sensorLimitMs > limitMs) limitMs = sensorLimitMs;
    if (millis() - s.lastSeenMs > limitMs) {
      s.offlineAlerted = true;
      outbox.push({"❗ " + String(s.name) + " has gone silent (no check-in for " +
                       String((millis() - s.lastSeenMs) / 60000UL) +
                       " min). Battery, range, or someone removed it.",
                   true});
    }
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(500);
  rxQueue = xQueueCreate(32, sizeof(Incoming));
  connectWifi();
  Serial.printf("[gw] gateway MAC (put this in GATEWAY_MAC): %s\n", WiFi.macAddress().c_str());

  if (esp_now_init() != ESP_OK) {
    Serial.println("[gw] ESP-NOW init failed, restarting");
    delay(2000);
    ESP.restart();
  }
  esp_now_register_recv_cb(onReceive);
  outbox.push({"🛡️ Door monitor gateway online.", false});
}

void loop() {
  Incoming in;
  while (xQueueReceive(rxQueue, &in, 0) == pdTRUE) handlePacket(in);

  static uint32_t lastCheck = 0;
  if (millis() - lastCheck > 30000) {
    lastCheck = millis();
    checkOffline();
    if (WiFi.status() != WL_CONNECTED) Serial.println("[wifi] disconnected, waiting for reconnect");
  }
  outbox.pump();
  delay(10);
}
