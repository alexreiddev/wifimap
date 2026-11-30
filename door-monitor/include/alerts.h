#pragma once
// Turning packets into phone alerts and sending them (Telegram and/or ntfy).
// Used by the gateway, and by a sensor running in Wi-Fi mode.
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include "load_config.h"
#include "protocol.h"

struct Alert {
  String text;
  bool urgent;  // urgent = loud notification, otherwise silent
  Alert() : urgent(false) {}
  Alert(const String& t, bool u) : text(t), urgent(u) {}
};

inline int batteryPercent(int mv) {
  // Rough LiPo curve: 3.3 V empty, 4.15 V full.
  if (mv <= 0) return -1;
  return constrain((mv - 3300) * 100 / (4150 - 3300), 0, 100);
}

inline String statusLine(const DoorPacket& p) {
  String s = p.doorClosed ? "Door closed" : "Door OPEN";
  if (p.locked >= 0) s += p.locked ? " · locked" : " · UNLOCKED";
  if (p.batteryMv > 0) {
    s += " · battery " + String(p.batteryMv / 1000.0f, 2) + " V (" +
         String(batteryPercent(p.batteryMv)) + "%)";
  }
  return s;
}

// Returns false when the packet should not produce a message.
inline bool formatAlert(const DoorPacket& p, Alert& out) {
  String name(p.name);
  String when;
  if (p.ageSeconds >= 60) when = " (" + String(p.ageSeconds / 60) + " min ago)";
  switch (p.event) {
    case EVT_BOOT:
      out.text = "✅ " + name + ": monitor started.\n" + statusLine(p);
      out.urgent = false;
      return true;
    case EVT_CHANGE: {
      String lines;
      bool urgent = false;
      if (p.flags & FLAG_DOOR_CHANGED) {
        lines += p.doorClosed ? "🚪 " + name + " closed" : "🚨 " + name + " OPENED";
        urgent |= !p.doorClosed;
      }
      if (p.flags & FLAG_LOCK_CHANGED) {
        if (lines.length()) lines += "\n";
        lines += p.locked ? "🔒 " + name + " locked" : "🔓 " + name + " UNLOCKED";
        urgent |= p.locked == 0;
      }
      out.text = lines + when + "\n" + statusLine(p);
      out.urgent = urgent;
      return true;
    }
    case EVT_REMINDER:
      out.text = "⚠️ " + name + (p.doorClosed ? " still unlocked" : " still open") +
                 " after " + String(p.insecureMinutes) + " min" + when;
      out.urgent = true;
      return true;
    case EVT_HEARTBEAT:
      out.text = "💤 " + name + " check-in. " + statusLine(p);
      out.urgent = false;
      return true;
    case EVT_LOW_BATTERY:
      out.text = "🪫 " + name + " battery low: " + String(p.batteryMv / 1000.0f, 2) +
                 " V. Charge it soon.";
      out.urgent = true;
      return true;
  }
  return false;
}

inline String jsonEscape(const String& in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '"' || c == '\\') { out += '\\'; out += c; }
    else if (c == '\n') out += "\\n";
    else if ((uint8_t)c < 0x20) continue;
    else out += c;
  }
  return out;
}

// Note: setInsecure() keeps traffic encrypted but skips checking the server's
// certificate, which avoids certificate updates breaking alerts. Pin a root CA
// with client.setCACert() if you want full verification.
inline bool sendTelegram(const Alert& a) {
#if ALERT_TELEGRAM
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setTimeout(8000);
  String url = String("https://api.telegram.org/bot") + TELEGRAM_BOT_TOKEN + "/sendMessage";
  if (!http.begin(client, url)) return false;
  http.addHeader("Content-Type", "application/json");
  String body = String("{\"chat_id\":\"") + TELEGRAM_CHAT_ID + "\",\"text\":\"" +
                jsonEscape(a.text) + "\",\"disable_notification\":" +
                (a.urgent ? "false" : "true") + "}";
  int code = http.POST(body);
  http.end();
  Serial.printf("[alert] telegram -> %d\n", code);
  return code == 200;
#else
  (void)a;
  return false;
#endif
}

inline bool sendNtfy(const Alert& a) {
#if ALERT_NTFY
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(client, String(NTFY_SERVER) + "/" + NTFY_TOPIC)) return false;
  http.addHeader("Title", "Door monitor");
  http.addHeader("Priority", a.urgent ? "urgent" : "low");
  http.addHeader("Tags", a.urgent ? "rotating_light" : "door");
  int code = http.POST(a.text);
  http.end();
  Serial.printf("[alert] ntfy -> %d\n", code);
  return code == 200;
#else
  (void)a;
  return false;
#endif
}

// True if at least one channel accepted it (so a retry won't duplicate the other).
inline bool sendAlert(const Alert& a) {
  Serial.printf("[alert] %s%s\n", a.urgent ? "URGENT " : "", a.text.c_str());
  bool ok = false;
  ok |= sendTelegram(a);
  ok |= sendNtfy(a);
  return ok;
}
