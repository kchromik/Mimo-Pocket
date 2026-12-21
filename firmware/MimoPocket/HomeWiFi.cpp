#include "HomeWiFi.h"

#include <ESPmDNS.h>
#include <ctype.h>

namespace {
constexpr char preferenceKey[] = "homeWifi";
constexpr uint32_t connectTimeoutMs = 22000;
constexpr uint32_t retryDelayMs = 30000;
}

void HomeWiFi::begin(Preferences &prefs, const char *suffix) {
  prefs_ = &prefs;
  host_ = "mimo-pocket-" + String(suffix);
  host_.toLowerCase();
  WiFi.setAutoReconnect(false);
  if (prefs.getBytesLength(preferenceKey) == sizeof(saved_) &&
      prefs.getBytes(preferenceKey, &saved_, sizeof(saved_)) == sizeof(saved_) &&
      saved_.ssid[32] == '\0' && saved_.password[64] == '\0' && configured()) {
    queue(saved_, false, 500);
  } else {
    saved_ = {};
  }
}

bool HomeWiFi::configured() const {
  return saved_.ssid[0] != '\0';
}

bool HomeWiFi::changing() const {
  return candidate_ && phase_ != Phase::Idle;
}

const char *HomeWiFi::state() const {
  if (changing() || phase_ == Phase::Connecting) return "connecting";
  if (connected()) return "connected";
  return configured() ? "offline" : "setup";
}

bool HomeWiFi::configure(const String &ssid, const String &password) {
  if (!prefs_ || !ssid.length() || ssid.length() > 32 ||
      strlen(ssid.c_str()) != ssid.length() || strlen(password.c_str()) != password.length() ||
      password.length() < 8 || password.length() > 64) return false;
  if (password.length() == 64) {
    for (size_t i = 0; i < password.length(); ++i) {
      if (!isxdigit(static_cast<unsigned char>(password[i]))) return false;
    }
  }
  Credentials next = {};
  ssid.toCharArray(next.ssid, sizeof(next.ssid));
  password.toCharArray(next.password, sizeof(next.password));
  message_ = "";
  queue(next, true, 500);
  return true;
}

bool HomeWiFi::forget() {
  if (!prefs_ || (configured() && !prefs_->remove(preferenceKey))) return false;
  saved_ = {};
  message_ = "";
  queue(saved_, false, 500);
  return true;
}

void HomeWiFi::queue(const Credentials &credentials, bool candidate, uint32_t delayMs) {
  attempt_ = credentials;
  candidate_ = candidate;
  phase_ = Phase::Queued;
  due_ = millis() + delayMs;
}

void HomeWiFi::changeAddress(IPAddress ip) {
  if (ip == address_) return;
  if (named_) MDNS.end();
  address_ = ip;
  named_ = connected() && MDNS.begin(host_.c_str());
  if (named_) MDNS.addService("http", "tcp", 80);
  if (connected()) Serial.printf("Heimnetz: http://%s/\n", address_.toString().c_str());
}

void HomeWiFi::suspend() {
  changeAddress(IPAddress());
  attempt_ = {};
  candidate_ = false;
  phase_ = Phase::Idle;
}

void HomeWiFi::tick() {
  if (!prefs_) return;
  const uint32_t now = millis();

  if (phase_ == Phase::Queued && static_cast<int32_t>(now - due_) >= 0) {
    changeAddress(IPAddress());
    WiFi.disconnect(false, false);
    if (attempt_.ssid[0] == '\0') {
      phase_ = Phase::Idle;
      return;
    }
    WiFi.setMinSecurity(WIFI_AUTH_WPA2_PSK);
    WiFi.begin(attempt_.ssid, attempt_.password);
    phase_ = Phase::Connecting;
    due_ = now + connectTimeoutMs;
    return;
  }

  if (phase_ == Phase::Connecting) {
    const IPAddress ip = WiFi.localIP();
    if (WiFi.status() == WL_CONNECTED && ip != IPAddress() && WiFi.SSID() == attempt_.ssid) {
      if (candidate_) {
        if (prefs_->putBytes(preferenceKey, &attempt_, sizeof(attempt_)) != sizeof(attempt_)) {
          message_ = "Die WLAN-Verbindung konnte nicht gespeichert werden.";
          queue(saved_, false, 500);
          return;
        }
        saved_ = attempt_;
      }
      attempt_ = {};
      candidate_ = false;
      phase_ = Phase::Idle;
      changeAddress(ip);
    } else if (static_cast<int32_t>(now - due_) >= 0) {
      if (candidate_) message_ = "Verbindung fehlgeschlagen. Prüfe WLAN-Name, Passwort und 2,4 GHz.";
      const uint32_t delayMs = candidate_ || !configured() ? 500 : retryDelayMs;
      WiFi.disconnect(false, false);
      queue(saved_, false, delayMs);
    }
    return;
  }

  if (phase_ == Phase::Idle && connected()) {
    if (WiFi.status() == WL_CONNECTED) {
      changeAddress(WiFi.localIP());
    } else {
      changeAddress(IPAddress());
      queue(saved_, false, retryDelayMs);
    }
  }
}
