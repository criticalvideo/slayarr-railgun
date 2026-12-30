// What's playing on one TV, whichever way it's spoken to: a Chromecast (cast.cpp) or an AirPlay
// TV (airplay.cpp). The console and the server's orders go through this.
#pragma once
#include <Arduino.h>

struct Player {
  String state = "idle";  // idle, loading, playing, paused, buffering, ended, error
  String error;
  float time = 0, duration = 0, volume = -1;
  bool muted = false;
  Print* log = nullptr;  // every message in and out, when set
  uint32_t at = 0;       // when `time` was said

  virtual ~Player() {}
  virtual void control(const String& op, float value = 0) = 0;  // play, pause, seek, volume, mute
  virtual void settle(uint32_t ms) = 0;  // wait that long at most for the TV's next word
  virtual void stop() = 0;               // leave the TV to its own screen and let go of it
  virtual void loop() = 0;               // call often: reads what the TV says, keeps it alive
  virtual bool connected() = 0;
  // Where it's at: the TV only says now and then.
  float now() { return state == "playing" ? time + (millis() - at) / 1000.0f : time; }
};
