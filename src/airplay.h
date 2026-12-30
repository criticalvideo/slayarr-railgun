// A video handed to an AirPlay TV by its address, from slayarr/cast/airplay.py: the TV fetches it
// itself, so nothing passes through here but small messages. HTTP on the TV's port (7000),
// paired first (hap.cpp), and from then on every byte sealed in frames of up to 1024: a 2-byte
// length, the sealed bytes, a 16-byte tag.
//
// TVs from other makers than Apple (Roku, Vizio, LG, Samsung) take a video through a play queue,
// the way a Mac hands them one from Safari, and that's what AirTv speaks:
//   SETUP                 the session; the answer has an eventPort
//   (connect to it)       sealed with "Events-Salt" keys: the TV's reports come here, each a
//                         request we answer 200
//   RECORD, SETUP         a remote control stream; the answer has its streamID
//   POST /command         on that stream: insertPlayQueueItem, setRate, seek, playbackInfo
//   POST /feedback        every 2 s, or the TV ends the session
// There's no stop: the TV leaves its player when the connections close.
// Not here yet: Apple's own receivers (/play, and for a Mac a pairing with a code and kept keys).
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <map>

#include "bplist.h"
#include "hap.h"
#include "player.h"

// A socket whose bytes, once it has keys, go both ways as sealed frames.
struct Sealed {
  WiFiClient sock;
  bool sealed = false, closed = false;
  uint8_t wkey[32], rkey[32];
  uint64_t wn = 0, rn = 0;
  Bytes raw, plain;  // read and not yet opened; opened and not yet taken

  void keys(const Bytes& write, const Bytes& read);
  bool send(const Bytes& data);
  // Read what's there, waiting up to timeoutMs for some. True when `plain` grew. `closed` is set
  // when the TV has gone, or sent something that doesn't open.
  bool more(uint32_t timeoutMs);
  void close();
};

// One HTTP-shaped message off the front of `plain`, if a whole one is there.
bool takeMessage(Bytes& plain, String& first, String& head, Bytes& body);

class AirConn {
 public:
  bool open(IPAddress host, uint16_t port, bool pair);  // pair: with the fixed code (feature bit 48)
  // One request and its answer: the HTTP status, 0 if the connection failed. rtsp: the play
  // queue's messages, the same shape under RTSP's name and numbered.
  int request(const char* method, const String& path, const Bytes& body = "", const char* contentType = nullptr,
              const std::map<String, String>& headers = {}, bool rtsp = false);
  void close();
  bool connected() { return io.sock.connected(); }

  Bytes answer;    // the last answer's body
  Bytes secret;    // the pairing's shared key (the event channel's keys come from it too); empty: not paired
  String error;
  String session;  // X-Apple-Session-ID
  uint32_t pairMs = 0;

 private:
  Sealed io;
  IPAddress host;
  uint16_t port = 7000;
  uint32_t cseq = 0;
  bool pairSetup();
};

class AirTv : public Player {
 public:
  // False with `error` set when it couldn't. Returns once the TV has taken it (a few seconds);
  // the picture comes a little after, and `state` says when.
  bool play(IPAddress host, uint16_t port, const String& url, float start, const String& title);
  void control(const String& op, float value = 0) override;
  void settle(uint32_t ms) override;
  void stop() override;
  void loop() override;
  bool connected() override { return alive && conn.connected(); }

 private:
  AirConn conn;
  Sealed events;       // where the TV reports
  String uri, item;    // the session's RTSP name, and our video's id in the queue
  String streamId;
  bool alive = false, played = false;
  float loud = 0.3;    // the last volume that wasn't mute, to come back to
  uint32_t askedAt = 0, asks = 0, heard = 0;

  int command(const Plist& c);
  void report(const Plist& c);
  void pump();
  void over(const char* how, const String& why = "");
  bool fail(const String& why);
  void readVolume();
  void setVolume(float level);
};
