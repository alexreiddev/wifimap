#pragma once
// Copy this file to include/config.h and fill in your values.
// config.h is gitignored so your Wi-Fi password and bot token stay out of git.
// Sensor and gateway share this file. Flash each sensor with its own DEVICE_NAME.

// Shown in every alert. Give each door its own name (max 23 characters).
#define DEVICE_NAME "Front door"

// ---------- How the sensor reports ----------
// 1 = ESP-NOW to a plugged-in gateway (best battery life, recommended).
// 0 = the sensor joins Wi-Fi and sends alerts itself (no gateway needed).
#define SENSOR_USE_ESPNOW 1

// Gateway's MAC address. The gateway prints it on its serial log at boot.
#define GATEWAY_MAC {0x00, 0x00, 0x00, 0x00, 0x00, 0x00}

// ---------- Wi-Fi (gateway always; sensor only when SENSOR_USE_ESPNOW is 0) ----------
#define WIFI_SSID     "your-wifi-name"
#define WIFI_PASSWORD "your-wifi-password"
#define WIFI_TIMEOUT_MS 8000
// Many SuperMini boards have a weak antenna design and only connect reliably at
// reduced TX power. Comment this out to use full power.
#define WIFI_TX_POWER WIFI_POWER_8_5dBm
// Sensor in Wi-Fi mode only: a static IP skips DHCP and saves ~0.5-1 s per wake.
#define USE_STATIC_IP 0
#define STATIC_IP   192, 168, 1, 60
#define GATEWAY_IP  192, 168, 1, 1
#define SUBNET_MASK 255, 255, 255, 0
#define DNS_IP      1, 1, 1, 1

// ---------- Alerts (enable one or both) ----------
// Telegram: create a bot with @BotFather, send it any message, then open
// https://api.telegram.org/bot<TOKEN>/getUpdates to find your chat id.
#define ALERT_TELEGRAM 1
#define TELEGRAM_BOT_TOKEN "123456789:replace-with-your-bot-token"
#define TELEGRAM_CHAT_ID   "123456789"

// ntfy: install the ntfy app and subscribe to the topic below. Anyone who knows
// the topic name can read it, so make it long and random.
#define ALERT_NTFY 0
#define NTFY_SERVER "https://ntfy.sh"
#define NTFY_TOPIC  "door-change-me-to-something-random-8f3k2"

// ---------- Sensor pins (deep-sleep wake works on GPIO0-5 only) ----------
// Roller lever switch: COM -> GND, NC -> DOOR_PIN. A closed door presses the lever,
// NC opens, the pull-up reads HIGH and no current flows while the door is shut.
#define DOOR_PIN 3
#define DOOR_CLOSED_LEVEL HIGH

// Second switch pressed by the bolt. Set LOCK_PIN to -1 if you have none.
#define LOCK_PIN 4
#define LOCKED_LEVEL HIGH

// Battery voltage through a 1M/1M divider into an ADC pin. -1 disables it.
#define BATTERY_ADC_PIN 0
#define BATTERY_DIVIDER_RATIO 2.0f

// ---------- Sensor behaviour ----------
#define DEBOUNCE_SAMPLES 6        // consecutive identical reads, 5 ms apart
#define REMINDER_MINUTES 10       // remind while the door stays open (0 = never)
#define MAX_REMINDERS 3           // reminders per open/unlocked period
#define REMIND_WHEN_UNLOCKED 0    // 1 = also remind while the door stays unlocked
#define LOW_BATTERY_MV 3500       // warn once below this voltage
// "Still alive" check-in. ESP-NOW check-ins cost almost nothing, so they can be
// frequent; in Wi-Fi mode each one is a silent Telegram/ntfy message.
#if SENSOR_USE_ESPNOW
#define HEARTBEAT_MINUTES 60
#else
#define HEARTBEAT_MINUTES (24 * 60)
#endif

// ---------- Gateway behaviour ----------
// Alert when a known sensor has not checked in for this long.
#define OFFLINE_AFTER_MINUTES (3 * HEARTBEAT_MINUTES + 10)
#define GATEWAY_FORWARD_HEARTBEATS 0   // 1 = also forward check-ins as silent messages
