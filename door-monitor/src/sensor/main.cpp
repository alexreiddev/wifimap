// Battery door sensor for the ESP32-C3 SuperMini.
//
// Sleeps in deep sleep almost all the time. It wakes when the door switch or
// the lock switch changes (GPIO wake), or on a timer for reminders, check-ins
// and retries. On each wake it works out what changed, reports it, and goes
// back to sleep. Reporting is either ESP-NOW to a plugged-in gateway or a
// direct Wi-Fi alert, chosen by SENSOR_USE_ESPNOW in config.h.

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_sleep.h>
#include <esp_wifi.h>
#include <sys/time.h>

#include "load_config.h"
#include "protocol.h"
#if !SENSOR_USE_ESPNOW
#include "alerts.h"
#endif

static_assert(DOOR_PIN >= 0 && DOOR_PIN <= 5, "ESP32-C3 deep-sleep GPIO wake only works on GPIO0-5");
static_assert(LOCK_PIN <= 5, "ESP32-C3 deep-sleep GPIO wake only works on GPIO0-5");
static_assert(sizeof(DEVICE_NAME) <= 24, "DEVICE_NAME is limited to 23 characters");

namespace {

constexpr uint32_t RTC_MAGIC = 0xD00A5EC2;  // change when RtcState layout changes
constexpr int MAX_PENDING = 8;
constexpr int64_t MIN_SLEEP_S = 2;

// Survives deep sleep (lost on power loss or reset).
struct RtcState {
  uint32_t magic;
  uint32_t seq;
  uint8_t doorClosed;       // last reported state
  int8_t locked;
  int64_t insecureSince;    // RTC seconds when door opened/unlocked, 0 = secure
  uint8_t remindersSent;
  int64_t lastHeartbeat;
  bool lowBatteryWarned;
  uint8_t sendFailures;
  // Events that could not be delivered yet. eventTime is in RTC seconds.
  uint8_t pendingCount;
  DoorPacket pending[MAX_PENDING];
  int64_t pendingTime[MAX_PENDING];
  // Radio cache for fast reconnects.
  uint8_t channel;          // ESP-NOW: gateway channel. Wi-Fi: AP channel. 0 = unknown
  uint8_t bssid[6];
};
RTC_DATA_ATTR RtcState rtc;

struct Sensors {
  bool doorClosed;
  int8_t locked;  // -1 when there is no lock switch
};

// System time keeps running through deep sleep on the RTC timer, so this is a
// usable clock for "how long has the door been open" even without NTP.
int64_t nowSeconds() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return tv.tv_sec;
}

void configurePins() {
  // External pull-ups are optional; the internal ones stay on for the wake pins.
  pinMode(DOOR_PIN, INPUT_PULLUP);
#if LOCK_PIN >= 0
  pinMode(LOCK_PIN, INPUT_PULLUP);
#endif
}

Sensors readRaw() {
  Sensors s;
  s.doorClosed = digitalRead(DOOR_PIN) == DOOR_CLOSED_LEVEL;
#if LOCK_PIN >= 0
  s.locked = digitalRead(LOCK_PIN) == LOCKED_LEVEL ? 1 : 0;
#else
  s.locked = -1;
#endif
  return s;
}

// Wait until both switches read the same value DEBOUNCE_SAMPLES times in a row.
Sensors readStable() {
  Sensors last = readRaw();
  int same = 0;
  uint32_t start = millis();
  while (same < DEBOUNCE_SAMPLES && millis() - start < 1000) {
    delay(5);
    Sensors s = readRaw();
    if (s.doorClosed == last.doorClosed && s.locked == last.locked) {
      same++;
    } else {
      same = 0;
      last = s;
    }
  }
  return last;
}

uint16_t readBatteryMv() {
#if BATTERY_ADC_PIN >= 0
  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) sum += analogReadMilliVolts(BATTERY_ADC_PIN);
  return (uint16_t)((sum / 16) * BATTERY_DIVIDER_RATIO);
#else
  return 0;
#endif
}

bool isInsecure(const Sensors& s) {
  return !s.doorClosed || (REMIND_WHEN_UNLOCKED && s.locked == 0);
}

void queueEvent(DoorEvent ev, uint8_t flags, const Sensors& s, uint16_t batteryMv,
                int64_t now) {
  DoorPacket p = {};
  p.magic[0] = PACKET_MAGIC0;
  p.magic[1] = PACKET_MAGIC1;
  p.version = PACKET_VERSION;
  p.event = ev;
  p.seq = ++rtc.seq;
  p.flags = flags;
  p.doorClosed = s.doorClosed;
  p.locked = s.locked;
  p.batteryMv = batteryMv;
  p.heartbeatMinutes = HEARTBEAT_MINUTES;
  if (rtc.insecureSince) p.insecureMinutes = (uint16_t)((now - rtc.insecureSince) / 60);
  strncpy(p.name, DEVICE_NAME, sizeof(p.name) - 1);

  if (rtc.pendingCount == MAX_PENDING) {  // drop the oldest
    memmove(&rtc.pending[0], &rtc.pending[1], sizeof(DoorPacket) * (MAX_PENDING - 1));
    memmove(&rtc.pendingTime[0], &rtc.pendingTime[1], sizeof(int64_t) * (MAX_PENDING - 1));
    rtc.pendingCount--;
  }
  rtc.pending[rtc.pendingCount] = p;
  rtc.pendingTime[rtc.pendingCount] = now;
  rtc.pendingCount++;
}

// Compare with the last reported state and queue a change event if needed.
void detectChanges(const Sensors& s, uint16_t batteryMv, int64_t now) {
  uint8_t flags = 0;
  if (s.doorClosed != rtc.doorClosed) flags |= FLAG_DOOR_CHANGED;
  if (s.locked != rtc.locked) flags |= FLAG_LOCK_CHANGED;
  if (!flags) return;

  bool wasInsecure = isInsecure({(bool)rtc.doorClosed, rtc.locked});
  bool nowInsecure = isInsecure(s);
  if (nowInsecure && !wasInsecure) {
    rtc.insecureSince = now;
    rtc.remindersSent = 0;
  } else if (!nowInsecure) {
    rtc.insecureSince = 0;
    rtc.remindersSent = 0;
  }
  rtc.doorClosed = s.doorClosed;
  rtc.locked = s.locked;
  queueEvent(EVT_CHANGE, flags, s, batteryMv, now);
}

int64_t nextReminderDue() {
  if (!rtc.insecureSince || REMINDER_MINUTES <= 0 || rtc.remindersSent >= MAX_REMINDERS) return -1;
  return rtc.insecureSince + (int64_t)(rtc.remindersSent + 1) * REMINDER_MINUTES * 60;
}

void detectTimedEvents(const Sensors& s, uint16_t batteryMv, int64_t now) {
  int64_t due = nextReminderDue();
  if (due >= 0 && now >= due) {
    rtc.remindersSent++;
    queueEvent(EVT_REMINDER, 0, s, batteryMv, now);
  }
  if (HEARTBEAT_MINUTES > 0 && now - rtc.lastHeartbeat >= (int64_t)HEARTBEAT_MINUTES * 60) {
    rtc.lastHeartbeat = now;
    queueEvent(EVT_HEARTBEAT, 0, s, batteryMv, now);
  }
  if (batteryMv > 0) {
    if (!rtc.lowBatteryWarned && batteryMv < LOW_BATTERY_MV) {
      rtc.lowBatteryWarned = true;
      queueEvent(EVT_LOW_BATTERY, 0, s, batteryMv, now);
    } else if (rtc.lowBatteryWarned && batteryMv > LOW_BATTERY_MV + 200) {
      rtc.lowBatteryWarned = false;  // recharged
    }
  }
}

// ---------------------------------------------------------------- transports

#if SENSOR_USE_ESPNOW

const uint8_t kGatewayMac[6] = GATEWAY_MAC;
volatile int g_sendStatus = -1;  // -1 waiting, 0 ok, 1 failed

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
void onSent(const wifi_tx_info_t*, esp_now_send_status_t status) {
#else
void onSent(const uint8_t*, esp_now_send_status_t status) {
#endif
  g_sendStatus = status == ESP_NOW_SEND_SUCCESS ? 0 : 1;
}

void setChannel(uint8_t ch) {
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);
}

// One unicast send; true when the gateway's radio acknowledged it.
bool sendOne(const DoorPacket& p) {
  for (int attempt = 0; attempt < 3; attempt++) {
    g_sendStatus = -1;
    if (esp_now_send(kGatewayMac, (const uint8_t*)&p, sizeof(p)) != ESP_OK) return false;
    uint32_t start = millis();
    while (g_sendStatus < 0 && millis() - start < 100) delay(1);
    if (g_sendStatus == 0) return true;
    delay(5 + attempt * 10);
  }
  return false;
}

bool radioUp = false;

bool startRadio() {
  if (radioUp) return true;
  WiFi.mode(WIFI_STA);
#ifdef WIFI_TX_POWER
  WiFi.setTxPower(WIFI_TX_POWER);
#endif
  if (esp_now_init() != ESP_OK) return false;
  esp_now_register_send_cb(onSent);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, kGatewayMac, 6);
  peer.channel = 0;  // whatever channel the radio is on
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) return false;
  radioUp = true;
  return true;
}

// Delivers pending[i]. On the first failure it searches channels 1-13 for the
// gateway (it follows your router's channel, which can change).
bool deliver(const DoorPacket& p) {
  if (!startRadio()) return false;
  if (rtc.channel) {
    setChannel(rtc.channel);
    if (sendOne(p)) return true;
  }
  for (uint8_t ch = 1; ch <= 13; ch++) {
    if (ch == rtc.channel) continue;
    setChannel(ch);
    if (sendOne(p)) {
      Serial.printf("[espnow] gateway found on channel %u\n", ch);
      rtc.channel = ch;
      return true;
    }
  }
  rtc.channel = 0;
  return false;
}

void stopRadio() {
  if (!radioUp) return;
  esp_now_deinit();
  WiFi.mode(WIFI_OFF);
  radioUp = false;
}

#else  // Wi-Fi direct alerts

bool radioUp = false;

bool startRadio() {
  if (radioUp) return true;
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
#ifdef WIFI_TX_POWER
  WiFi.setTxPower(WIFI_TX_POWER);
#endif
#if USE_STATIC_IP
  WiFi.config(IPAddress(STATIC_IP), IPAddress(GATEWAY_IP), IPAddress(SUBNET_MASK),
              IPAddress(DNS_IP));
#endif
  for (int attempt = 0; attempt < 2; attempt++) {
    bool useCache = attempt == 0 && rtc.channel != 0;
    if (useCache) {
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD, rtc.channel, rtc.bssid, true);
    } else {
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    }
    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < WIFI_TIMEOUT_MS) delay(20);
    if (WiFi.status() == WL_CONNECTED) {
      rtc.channel = WiFi.channel();
      memcpy(rtc.bssid, WiFi.BSSID(), 6);
      Serial.printf("[wifi] connected in %lu ms\n", millis() - start);
      radioUp = true;
      return true;
    }
    WiFi.disconnect();
    rtc.channel = 0;
    if (!useCache) break;
  }
  return false;
}

bool deliver(const DoorPacket& p) {
  Alert a;
  if (!formatAlert(p, a)) return true;  // nothing to say, treat as delivered
  if (!startRadio()) return false;
  return sendAlert(a);
}

void stopRadio() {
  if (!radioUp) return;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  radioUp = false;
}

#endif

// Try to send everything queued. Keeps undelivered events for the next wake.
bool flushPending(int64_t now) {
  int sent = 0;
  while (sent < rtc.pendingCount) {
    DoorPacket p = rtc.pending[sent];
    int64_t age = now - rtc.pendingTime[sent];
    p.ageSeconds = (uint16_t)min<int64_t>(age, 65535);
    if (!deliver(p)) break;
    sent++;
  }
  if (sent) {
    memmove(&rtc.pending[0], &rtc.pending[sent], sizeof(DoorPacket) * (rtc.pendingCount - sent));
    memmove(&rtc.pendingTime[0], &rtc.pendingTime[sent], sizeof(int64_t) * (rtc.pendingCount - sent));
    rtc.pendingCount -= sent;
  }
  return rtc.pendingCount == 0;
}

[[noreturn]] void sleepUntilNextEvent(const Sensors& s, int64_t now) {
  stopRadio();

  // Wake when a switch moves away from the state we just reported. If it has
  // already moved, we wake again immediately and report it.
  uint64_t wakeHigh = 0, wakeLow = 0;
  int doorLevel = s.doorClosed ? DOOR_CLOSED_LEVEL : !DOOR_CLOSED_LEVEL;
  (doorLevel ? wakeLow : wakeHigh) |= 1ULL << DOOR_PIN;
#if LOCK_PIN >= 0
  int lockLevel = s.locked ? LOCKED_LEVEL : !LOCKED_LEVEL;
  (lockLevel ? wakeLow : wakeHigh) |= 1ULL << LOCK_PIN;
#endif
  if (wakeHigh) esp_deep_sleep_enable_gpio_wakeup(wakeHigh, ESP_GPIO_WAKEUP_GPIO_HIGH);
  if (wakeLow) esp_deep_sleep_enable_gpio_wakeup(wakeLow, ESP_GPIO_WAKEUP_GPIO_LOW);

  // Timer wake for whichever comes first: reminder, check-in, or retry.
  int64_t sleepFor = INT64_MAX;
  int64_t due = nextReminderDue();
  if (due >= 0) sleepFor = min(sleepFor, due - now);
  if (HEARTBEAT_MINUTES > 0)
    sleepFor = min(sleepFor, rtc.lastHeartbeat + (int64_t)HEARTBEAT_MINUTES * 60 - now);
  if (rtc.pendingCount) {
    // 30 s, 60 s, 2 min ... up to 30 min between retries
    int64_t backoff = min<int64_t>(30LL << min<int>(rtc.sendFailures, 6), 30 * 60);
    sleepFor = min(sleepFor, backoff);
  }
  if (sleepFor != INT64_MAX) {
    sleepFor = max<int64_t>(sleepFor, MIN_SLEEP_S);
    esp_sleep_enable_timer_wakeup((uint64_t)sleepFor * 1000000ULL);
  }

  Serial.printf("[sleep] door=%s lock=%d pending=%u timer=%llds\n",
                s.doorClosed ? "closed" : "open", s.locked, rtc.pendingCount,
                sleepFor == INT64_MAX ? -1LL : (long long)sleepFor);
  Serial.flush();
  esp_deep_sleep_start();
  while (true) {}
}

}  // namespace

void setup() {
  Serial.begin(115200);
  configurePins();
  int64_t now = nowSeconds();
  bool firstBoot = rtc.magic != RTC_MAGIC;

  Sensors s = readStable();
  uint16_t batteryMv = readBatteryMv();

  if (firstBoot) {
    memset(&rtc, 0, sizeof(rtc));
    rtc.magic = RTC_MAGIC;
    rtc.doorClosed = s.doorClosed;
    rtc.locked = s.locked;
    rtc.lastHeartbeat = now;
    rtc.insecureSince = isInsecure(s) ? now : 0;
    queueEvent(EVT_BOOT, 0, s, batteryMv, now);
  }
  Serial.printf("[wake] cause=%d door=%d lock=%d bat=%umV\n",
                (int)esp_sleep_get_wakeup_cause(), s.doorClosed, s.locked, batteryMv);

  detectChanges(s, batteryMv, now);
  detectTimedEvents(s, batteryMv, now);

  // Send, then re-check the switches: the door may have moved while we were
  // talking. Loop a few times so quick open/close pairs are not lost.
  for (int round = 0; round < 4 && rtc.pendingCount; round++) {
    if (!flushPending(nowSeconds())) {
      rtc.sendFailures = min<int>(rtc.sendFailures + 1, 250);
      break;
    }
    rtc.sendFailures = 0;
    s = readStable();
    detectChanges(s, batteryMv, nowSeconds());
  }

  sleepUntilNextEvent(s, nowSeconds());
}

void loop() {}
