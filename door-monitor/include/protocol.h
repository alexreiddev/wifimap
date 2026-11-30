#pragma once
// Packet a door sensor sends, over ESP-NOW to the gateway, or formatted locally
// into an alert when the sensor is in Wi-Fi mode.
#include <stdint.h>

enum DoorEvent : uint8_t {
  EVT_BOOT = 0,         // sensor powered up
  EVT_CHANGE = 1,       // door and/or lock changed (see flags)
  EVT_REMINDER = 2,     // door still open / still unlocked
  EVT_HEARTBEAT = 3,    // periodic "still alive"
  EVT_LOW_BATTERY = 4,
};

enum DoorFlags : uint8_t {
  FLAG_DOOR_CHANGED = 1 << 0,
  FLAG_LOCK_CHANGED = 1 << 1,
};

constexpr uint8_t PACKET_MAGIC0 = 'D';
constexpr uint8_t PACKET_MAGIC1 = 'M';
constexpr uint8_t PACKET_VERSION = 1;

struct __attribute__((packed)) DoorPacket {
  uint8_t magic[2];
  uint8_t version;
  uint8_t event;            // DoorEvent
  uint32_t seq;             // per-sensor counter, lets the gateway drop duplicates
  uint8_t flags;            // DoorFlags
  uint8_t doorClosed;       // 1 closed, 0 open
  int8_t locked;            // 1 locked, 0 unlocked, -1 no lock switch
  uint16_t batteryMv;       // 0 = not measured
  uint16_t insecureMinutes; // how long open/unlocked (reminders)
  uint16_t ageSeconds;      // how long ago the event happened (delayed retries)
  uint16_t heartbeatMinutes;// sensor's check-in interval, for offline detection
  char name[24];
};
static_assert(sizeof(DoorPacket) <= 250, "ESP-NOW payload limit is 250 bytes");

inline bool packetValid(const uint8_t* data, int len) {
  return len == (int)sizeof(DoorPacket) && data[0] == PACKET_MAGIC0 &&
         data[1] == PACKET_MAGIC1 && data[2] == PACKET_VERSION;
}
