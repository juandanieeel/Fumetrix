#pragma once
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <EEPROM.h>
#include <stddef.h>
#include "LocalUi.h"

class WifiSetup {
 public:
  explicit WifiSetup(ESP8266WebServer& server) : server_(server) {}

  void begin(const char* apName, const char* apPassword) {
    apName_ = apName;
    apPassword_ = apPassword;
    WiFi.persistent(false);
    WiFi.setAutoReconnect(false);
    EEPROM.begin(512);
    reloadConfig();
    token_ = String(ESP.getCycleCount(), HEX) + String(micros(), HEX);
    server_.on("/local.css", HTTP_GET, [this]() {
      server_.sendHeader("Cache-Control", "public, max-age=600");
      server_.send_P(200, PSTR("text/css"), FUMETRIX_LOCAL_CSS);
    });
    server_.on("/wifi", HTTP_GET, [this]() {
      server_.sendHeader("Cache-Control", "no-store");
      server_.send_P(200, PSTR("text/html"), FUMETRIX_WIFI_PAGE);
    });
    server_.on("/wifi-status", HTTP_GET, [this]() {
      server_.sendHeader("Cache-Control", "no-store");
      server_.send(200, "text/plain", status());
    });
    server_.on("/wifi-info", HTTP_GET, [this]() { sendInfo(); });
    server_.on("/wifi-save", HTTP_POST, [this]() { save(); });
    if (config_.ssid[0]) {
      connect();
    } else {
      openAP();
      message_ = F("Choose a 2.4 GHz Wi-Fi network.");
    }
  }

  void tick() {
    const unsigned long now = millis();
    switch (net_) {
      case Net::STARTING:
        if (now - startedAt_ >= 600UL) {
          openAP();
          connect();
        }
        break;

      case Net::CONNECTING:
        if (now - startedAt_ >= 300UL && stationReady() && WiFi.SSID() == config_.ssid) {
          joined(now);
        } else if (now - startedAt_ >= (trial_ ? 40000UL : 25000UL)) {
          joinFailed(now);
        }
        break;

      case Net::CONNECTED:
        if (!stationReady()) {
          openAP();
          net_ = Net::AP_READY;
          startedAt_ = now;
          retryDelay_ = FIRST_RETRY_MS;
          message_ = F("Wi-Fi disconnected. Retrying the saved network.");
        } else if (apOpen_) {
          if (setupRequested_ && now - setupRequestedAt_ >= 300000UL) setupRequested_ = false;
          if (setupRequested_ || WiFi.softAPgetStationNum()) {
            apIdleAt_ = now;
          } else if (now - apIdleAt_ >= 90000UL && WiFi.softAPdisconnect(true)) {
            apOpen_ = false;
          }
        }
        break;

      case Net::AP_READY:
        if (!apOpen_ && now - apAttemptAt_ >= 5000UL) openAP();
        if (config_.ssid[0] && now - startedAt_ >= retryDelay_) connect();
        break;
    }
  }

  bool openSetupHotspot() {
    if (trial_) return false;
    openAP();
    if (!apOpen_) return false;
    setupRequested_ = true;
    setupRequestedAt_ = apIdleAt_ = millis();
    return true;
  }

  bool validSetupToken(const String& token) const {
    return token.length() && token == token_;
  }

  bool remoteReady() const {
    return net_ == Net::CONNECTED && stationReady() && millis() - startedAt_ >= 5000UL;
  }

  const char* oledMode() const {
    if (net_ == Net::CONNECTED && stationReady()) return apOpen_ ? "AP+STA" : "STA";
    if (apOpen_) return "AP";
    return net_ == Net::CONNECTING || net_ == Net::STARTING ? "JOINING" : "OFFLINE";
  }

 private:
  enum class Net : uint8_t { AP_READY, STARTING, CONNECTING, CONNECTED };
  // Keep the existing EEPROM format so already-saved credentials still work.
  struct Config { uint32_t magic; char ssid[33]; char password[65]; uint32_t checksum; };
  static constexpr uint32_t MAGIC = 0x46574D31UL;
  static constexpr unsigned long FIRST_RETRY_MS = 12000UL;
  Config config_{};
  ESP8266WebServer& server_;
  const char* apName_ = nullptr;
  const char* apPassword_ = nullptr;
  String token_;
  const __FlashStringHelper* message_ = nullptr;
  Net net_ = Net::AP_READY;
  bool apOpen_ = false;
  bool trial_ = false;
  bool setupRequested_ = false;
  unsigned long setupRequestedAt_ = 0;
  int lastJoinStatus_ = -1;
  unsigned long startedAt_ = 0;
  unsigned long apIdleAt_ = 0;
  unsigned long apAttemptAt_ = 0;
  unsigned long retryDelay_ = FIRST_RETRY_MS;

  static uint32_t checksum(const Config& config) {
    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&config);
    uint32_t hash = 2166136261UL;
    for (size_t i = 0; i < offsetof(Config, checksum); ++i) {
      hash ^= bytes[i];
      hash *= 16777619UL;
    }
    return hash;
  }

  void reloadConfig() {
    EEPROM.get(0, config_);
    if (config_.magic != MAGIC || !config_.ssid[0] ||
        !memchr(config_.ssid, 0, sizeof(config_.ssid)) ||
        !memchr(config_.password, 0, sizeof(config_.password)) ||
        config_.checksum != checksum(config_)) {
      memset(&config_, 0, sizeof(config_));
    }
  }

  bool stationReady() const {
    return WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0);
  }

  void openAP() {
    if (apOpen_) return;
    apAttemptAt_ = millis();
    WiFi.mode(WIFI_AP_STA);
    const IPAddress address(192, 168, 4, 1);
    if (WiFi.softAPConfig(address, address, IPAddress(255, 255, 255, 0))) {
      apOpen_ = WiFi.softAP(apName_, apPassword_);
    }
  }

  void connect() {
    WiFi.mode(apOpen_ ? WIFI_AP_STA : WIFI_STA);
    WiFi.disconnect();
    WiFi.begin(config_.ssid, config_.password);
    startedAt_ = millis();
    net_ = Net::CONNECTING;
    message_ = trial_ ? F("Trying the new network.") : F("Connecting to the saved network.");
  }

  void joined(unsigned long now) {
    net_ = Net::CONNECTED;
    startedAt_ = apIdleAt_ = now;
    retryDelay_ = FIRST_RETRY_MS;
    message_ = F("Connected to Wi-Fi.");
    lastJoinStatus_ = -1;
    if (!trial_) return;
    trial_ = false;
    Config previous;
    EEPROM.get(0, previous);
    if (memcmp(&previous, &config_, sizeof(config_)) == 0) return;
    EEPROM.put(0, config_);
    if (EEPROM.commit()) {
      message_ = F("Connected. Wi-Fi settings saved.");
    } else {
      EEPROM.put(0, previous);
      reloadConfig();
      message_ = F("Connected for this session. Saving failed. You may need to enter these credentials again after restart.");
    }
  }

  void joinFailed(unsigned long now) {
    const auto result = WiFi.status();
    lastJoinStatus_ = static_cast<int>(result);
    WiFi.disconnect();
    openAP();
    net_ = Net::AP_READY;
    startedAt_ = now;
    if (trial_) {
      trial_ = false;
      reloadConfig();
      retryDelay_ = 25000UL;
      if (result == WL_NO_SSID_AVAIL) {
        message_ = F("Network not found. Check the name and use 2.4 GHz.");
      } else if (result == WL_CONNECT_FAILED || result == WL_WRONG_PASSWORD) {
        message_ = F("Could not join. Check the Wi-Fi password and router security.");
      } else {
        message_ = F("Wi-Fi connection timed out. Check that the hotspot is still on and accepts devices.");
      }
    } else {
      retryDelay_ = retryDelay_ < 30000UL ? retryDelay_ * 2 : 60000UL;
      message_ = F("Saved network unavailable. Choose another network or wait for a retry.");
    }
  }

  void save() {
    // GET /wifi-info supplies the form token to this origin only.
    if (!validSetupToken(server_.arg("token"))) {
      server_.send(403, "text/plain", "Reopen Wi-Fi setup and try again.");
      return;
    }
    if (trial_) {
      server_.send(409, "text/plain", "The ESP is already trying a network.");
      return;
    }
    const String ssid = server_.arg("ssid");
    const String password = server_.arg("password");
    const bool hexKey = password.length() == 64 &&
        strspn(password.c_str(), "0123456789abcdefABCDEF") == 64;
    if (!ssid.length() || ssid.length() > 32 ||
        (password.length() && (password.length() < 8 || (password.length() > 63 && !hexKey))) ||
        strlen(ssid.c_str()) != ssid.length() || strlen(password.c_str()) != password.length()) {
      server_.send(400, "text/plain", "Use a 1-32 byte Wi-Fi name and an 8-63 byte password, or leave it empty for open Wi-Fi.");
      return;
    }
    memset(&config_, 0, sizeof(config_));
    config_.magic = MAGIC;
    ssid.toCharArray(config_.ssid, sizeof(config_.ssid));
    password.toCharArray(config_.password, sizeof(config_.password));
    config_.checksum = checksum(config_);
    trial_ = true;
    net_ = Net::STARTING;
    startedAt_ = millis();
    message_ = F("Switching to the new network.");
    server_.sendHeader("Cache-Control", "no-store");
    server_.send(202, "text/plain", "Trying the network for up to 40 seconds. Rejoin Fumetrix-Wake if the page disconnects.");
  }

  const char* stateLabel() const {
    if (net_ == Net::CONNECTED && stationReady()) return "Connected";
    if (net_ == Net::CONNECTING || net_ == Net::STARTING) return "Connecting";
    return "Setup mode";
  }

  static void jsonString(String& out, const char* value) {
    out += '"';
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(value); *p; ++p) {
      if (*p == '"' || *p == '\\') out += '\\';
      if (*p >= ' ') out += static_cast<char>(*p);
    }
    out += '"';
  }

  void sendInfo() {
    const bool connected = net_ == Net::CONNECTED && stationReady();
    const bool connecting = net_ == Net::STARTING || net_ == Net::CONNECTING;
    const String network = connected ? WiFi.SSID() : String(config_.ssid);
    String info;
    info.reserve(410);
    info += F("{\"state\":");
    jsonString(info, stateLabel());
    info += F(",\"message\":");
    jsonString(info, String(message_).c_str());
    info += F(",\"network\":");
    jsonString(info, network.c_str());
    info += F(",\"ip\":");
    jsonString(info, connected ? WiFi.localIP().toString().c_str() : "");
    info += F(",\"ap\":");
    jsonString(info, apOpen_ ? apName_ : "");
    info += F(",\"token\":");
    jsonString(info, token_.c_str());
    info += F(",\"trying\":");
    info += connecting ? F("true}") : F("false}");
    server_.sendHeader("Cache-Control", "no-store");
    server_.send(200, "application/json", info);
  }

  String status() const {
    String out(message_);
    out += F("\nSTA: ");
    out += net_ == Net::CONNECTED && stationReady() ? F("CONNECTED") : F("NOT CONNECTED");
    if (net_ == Net::CONNECTED && stationReady()) {
      out += F("\nRouter IP: ");
      out += WiFi.localIP().toString();
      out += F("\nNetwork: ");
      out += WiFi.SSID();
    } else if (config_.ssid[0]) {
      out += F("\nTarget network: ");
      out += config_.ssid;
    }
    out += F("\nESP uptime (s): ");
    out += String(millis() / 1000UL);
    out += F("\nESP reset reason: ");
    out += ESP.getResetReason();
    out += F("\nWi-Fi status code: ");
    out += String(static_cast<int>(WiFi.status()));
    if (lastJoinStatus_ >= 0) {
      out += F("\nLast failed join code: ");
      out += String(lastJoinStatus_);
    }
    if (stationReady()) {
      out += F("\nWi-Fi signal (dBm): ");
      out += String(WiFi.RSSI());
    }
    out += F("\nSetup AP: ");
    out += apOpen_ ? apName_ : "off (STA mode)";
    if (apOpen_) out += F("\nSetup page: http://192.168.4.1/wifi");
    return out;
  }
};
