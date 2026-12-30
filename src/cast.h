// Play a URL on a Chromecast, without Google's SDK. A port of slayarr/cast/chromecast.py:
// TLS to port 8009 (the TV's own certificate, not checked), each message a 4-byte length and a
// protobuf CastMessage whose payload is JSON. Connect to receiver-0, launch Google's Default
// Media Receiver (CC1AD845), connect to the app it starts, LOAD the URL. A ping every 5 s keeps
// the connection.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFiClientSecure.h>
#include <string>

#include "player.h"

class Cast : public Player {
 public:
  // False with `error` set when it couldn't. Blocks until the TV answers the LOAD (up to ~30 s).
  bool play(IPAddress host, uint16_t port, const String& url, const String& type, bool live, const String& title,
            float start = 0, bool fmp4 = false);
  void control(const String& op, float value = 0) override;
  void settle(uint32_t ms) override;
  void stop() override;  // quit the player on the TV and let go of it
  void loop() override;  // reads what the TV says, pings it
  bool connected() override { return tls.connected(); }

 private:
  WiFiClientSecure tls;
  std::string buf;
  String transport, appSession;
  long mediaSession = -1;
  int req = 0, waiting = 0;
  JsonDocument reply;
  uint32_t lastPing = 0, heard = 0;

  void send(const char* ns, const String& dst, JsonDocument& payload);
  bool ask(const char* ns, const String& dst, JsonDocument& payload, uint32_t timeoutMs);
  bool pump();
  void got(const String& ns, const String& src, JsonDocument& msg);
  void media(JsonObject s);
  bool findApp();
  bool fail(const String& why);
  void close();
};
