#pragma once

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>

class HomeWiFi {
 public:
  void begin(Preferences &prefs, const char *suffix);
  void tick();
  void suspend();
  bool configure(const String &ssid, const String &password);
  bool forget();
  bool changing() const;
  bool configured() const;
  const char *state() const;
  const char *message() const { return message_; }
  const String &host() const { return host_; }
  IPAddress address() const { return address_; }
  bool connected() const { return address_ != IPAddress(); }
  bool named() const { return named_; }

 private:
  struct Credentials {
    char ssid[33];
    char password[65];
  };
  enum class Phase { Idle, Queued, Connecting };
  void queue(const Credentials &credentials, bool candidate, uint32_t delayMs);
  void changeAddress(IPAddress ip);

  Preferences *prefs_ = nullptr;
  Credentials saved_{};
  Credentials attempt_{};
  Phase phase_ = Phase::Idle;
  bool candidate_ = false;
  uint32_t due_ = 0;
  String host_;
  IPAddress address_;
  bool named_ = false;
  const char *message_ = "";
};
