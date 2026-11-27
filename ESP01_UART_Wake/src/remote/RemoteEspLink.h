#pragma once
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecureBearSSL.h>
#include <time.h>
#include "RemoteTrustRoots.h"

class RemoteEspLink {
 public:
  using Report = String (*)();
  using RunCommand = int (*)(const String& path, const String& key);

  void tick(const char* url, const char* token, Report report, RunCommand runCommand,
            bool wifiReady) {
    if (!wifiReady || WiFi.status() != WL_CONNECTED) {
      if (online) {
        closeConnection();
        online = false;
      }
      statusCode = 0;
      nextPoll = millis();
      return;
    }
    online = true;
    if (!clockStarted) {
      configTime(0, 0, "time.cloudflare.com", "pool.ntp.org");
      clockStarted = true;
    }
    const time_t now = time(nullptr);
    if (now < 1700000000) {
      statusCode = -100;
      return;
    }
    // After applying a command, prioritize returning its acknowledgement.
    if ((int32_t)(millis() - nextPoll) < 0) return;
    if (exchange(url, token, report, runCommand)) {
      // Send acknowledgements promptly while giving the Arduino time to reply.
      const unsigned long idleInterval = http.connected() ? 1000 : 1500;
      nextPoll = millis() + (ack.length() ? 350 : idleInterval);
    } else {
      nextPoll = millis() + (ack.length() ? 1000 : 3000);
    }
  }

  void appendStatus(String& out) const {
    out += F("\nInternet bridge: ");
    if (!statusCode) out += F("waiting for Wi-Fi to settle");
    else if (statusCode == -100) out += F("waiting for network time");
    else if (statusCode == 200 || statusCode == 204) {
      out += F("linked");
      out += String(F("\nLast HTTPS poll: ")) + String(attemptMs) + F(" ms");
    }
    else {
      out += String(F("HTTP/TLS result ")) + String(statusCode);
      if (statusCode == -102) {
        out += String(F("\nCommand reply result: ")) + String(replyResult);
        out += String(F("\nCommand reply bytes: ")) + String(replyBytes);
      }
      if (statusCode < 0 && statusCode != -101 && statusCode != -102) {
        out += String(F("\nHTTPS attempt: ")) + String(attemptMs) + F(" ms");
        out += String(F("\nTLS error: ")) + String(tlsError);
        if (tlsError != 0) out += String(F(" (")) + tlsDetail + ')';
        out += String(F("\nFree heap before HTTPS: ")) + String(heapBefore) + F(" bytes");
      }
    }
  }

 private:
  class CommandBody : public Stream {
   public:
    static constexpr int MAX_BYTES = 256;

    using Print::write;

    // ESP8266 HTTPClient's stream copy waits for write capacity.
    int availableForWrite() override {
      return MAX_BYTES - static_cast<int>(body.length());
    }

    size_t write(uint8_t byte) override {
      if (!availableForWrite() || !byte || !body.concat(static_cast<char>(byte))) {
        setWriteError();
        return 0;
      }
      return 1;
    }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}
    String body;
  };

  void closeConnection() {
    http.setReuse(false);
    http.end();
    tls.stop();
  }

  bool exchange(const char* url, const char* token, Report report, RunCommand runCommand) {
    static BearSSL::X509List roots(FUMETRIX_TRUST_ROOTS);
    if (!tlsConfigured) {
      // Keep the ESP-01S receive buffer small and retain certificate validation.
      tls.setBufferSizes(4096, 1024);
      tls.setTrustAnchors(&roots);
      tls.setSession(&session);
      tls.setTimeout(8000);
      http.setTimeout(8000);
      tlsConfigured = true;
    }
    tls.setX509Time(time(nullptr));
    if (!http.begin(tls, url)) {
      statusCode = -101;
      closeConnection();
      return false;
    }
    // Use an existing TLS connection if the server permits keep-alive.
    http.setReuse(true);
    http.addHeader(F("Content-Type"), F("text/plain; charset=utf-8"));
    http.addHeader(F("Authorization"), String(F("Bearer ")) + token);
    if (ack.length()) {
      http.addHeader(F("X-Fumetrix-Ack-Id"), ack);
      http.addHeader(F("X-Fumetrix-Ack-Code"), String(ackCode));
    }
    heapBefore = ESP.getFreeHeap();
    const unsigned long started = millis();
    statusCode = http.POST(report());
    attemptMs = millis() - started;
    tlsError = statusCode < 0 ? tls.getLastSSLError(tlsDetail, sizeof(tlsDetail)) : 0;
    CommandBody response;
    if (statusCode == 200) {
      replyResult = http.getSize() > CommandBody::MAX_BYTES ? -103 : http.writeToStream(&response);
      replyBytes = response.body.length();
      if (replyResult < 0 || static_cast<unsigned>(replyResult) != replyBytes ||
          response.getWriteError()) {
        statusCode = -102;
      }
    }
    const String& command = response.body;
    if (statusCode != 200 && statusCode != 204) {
      closeConnection();
      return false;
    }
    if (statusCode == 204) {
      http.end();
      ack = "";
      return true;
    }
    const int pathEnd = command.indexOf('\n', 17);
    if (command.length() > 256 || command.indexOf('\n') != 16 || pathEnd <= 17) {
      statusCode = -102;
      closeConnection();
      return false;
    }
    for (int i = 0; i < 16; ++i) {
      if (!command[i] || !strchr("0123456789abcdef", command[i])) {
        statusCode = -102;
        closeConnection();
        return false;
      }
    }
    http.end();
    ack = command.substring(0, 16);
    ackCode = runCommand(command.substring(17, pathEnd), command.substring(pathEnd + 1));
    return true;
  }

  BearSSL::Session session;
  BearSSL::WiFiClientSecure tls;
  HTTPClient http;
  bool tlsConfigured = false;
  bool online = false;
  String ack;
  int ackCode = 404;
  int statusCode = 0;
  uint32_t nextPoll = 0;
  bool clockStarted = false;
  int replyResult = 0;
  unsigned replyBytes = 0;
  int tlsError = 0;
  char tlsDetail[112] = {};
  unsigned long attemptMs = 0;
  uint32_t heapBefore = 0;
};
