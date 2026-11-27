#pragma once
#include <ESP8266WebServer.h>

// LAN and internet requests share the same validation and Arduino handlers.
class DeviceRequest {
 public:
  explicit DeviceRequest(ESP8266WebServer& local) : server(&local) {}
  DeviceRequest(const String& query, const String& key) : query(query), key(key) {}

  bool isLocal() const { return server != nullptr; }

  String arg(const char* name) const {
    if (server) return server->arg(name);
    for (int start = 0; start < (int)query.length();) {
      int end = query.indexOf('&', start);
      if (end < 0) end = query.length();
      const int equals = query.indexOf('=', start);
      if (equals >= start && equals < end && query.substring(start, equals) == name) {
        return query.substring(equals + 1, end);
      }
      start = end + 1;
    }
    return "";
  }

  String header(const char* name) const {
    if (server) return server->header(name);
    return !strcmp(name, "X-Fumetrix-SD-Key") ? key : String();
  }

  void send(int code, const char* contentType, const String& body) {
    result = code;
    if (server) server->send(code, contentType, body);
  }

  int result = 404;

 private:
  ESP8266WebServer* server = nullptr;
  String query;
  String key;
};

using DeviceHandler = void (*)(DeviceRequest&);
