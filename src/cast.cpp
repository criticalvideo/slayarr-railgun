#include "cast.h"

static const char* APP = "CC1AD845";
static const char* NS_CONN = "urn:x-cast:com.google.cast.tp.connection";
static const char* NS_BEAT = "urn:x-cast:com.google.cast.tp.heartbeat";
static const char* NS_RECV = "urn:x-cast:com.google.cast.receiver";
static const char* NS_MEDIA = "urn:x-cast:com.google.cast.media";
static const char* SENDER = "sender-esp32";

// ---------------------------------------------------------------- the CastMessage protobuf

static void varint(std::string& o, uint32_t n) {
  do {
    uint8_t b = n & 0x7F;
    n >>= 7;
    o.push_back(b | (n ? 0x80 : 0));
  } while (n);
}

static void field(std::string& o, int num, const char* s, size_t len) {
  o.push_back(num << 3 | 2);
  varint(o, len);
  o.append(s, len);
}

void Cast::send(const char* ns, const String& dst, JsonDocument& payload) {
  String json;
  serializeJson(payload, json);
  if (log && strcmp(ns, NS_BEAT)) log->printf("> %s %s\n", dst.c_str(), json.c_str());
  std::string m("\x08\x00", 2);  // protocol version 0
  field(m, 2, SENDER, strlen(SENDER));
  field(m, 3, dst.c_str(), dst.length());
  field(m, 4, ns, strlen(ns));
  m.append("\x28\x00", 2);  // the payload is a string
  field(m, 6, json.c_str(), json.length());
  uint32_t n = m.size();
  uint8_t len[4] = {uint8_t(n >> 24), uint8_t(n >> 16), uint8_t(n >> 8), uint8_t(n)};
  m.insert(0, (const char*)len, 4);
  tls.write((const uint8_t*)m.data(), m.size());
}

// One whole message off the wire, if there is one. True when it handled one.
bool Cast::pump() {
  if (!tls.connected()) {
    if (state != "idle" && state != "error" && state != "ended") fail("lost the connection to the Chromecast");
    return false;
  }
  if (millis() - lastPing > 5000) {
    lastPing = millis();
    JsonDocument p;
    p["type"] = "PING";
    send(NS_BEAT, "receiver-0", p);
  }
  while (tls.available()) {
    uint8_t tmp[1024];
    int n = tls.read(tmp, sizeof tmp);
    if (n <= 0) break;
    buf.append((const char*)tmp, n);
  }
  if (buf.size() < 4) return false;
  const uint8_t* b = (const uint8_t*)buf.data();
  uint32_t n = uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
  if (n > 256 * 1024) {  // not a Cast message: don't wait for a megabyte that isn't coming
    close();
    return false;
  }
  if (buf.size() < 4 + n) return false;

  String ns, src, json;
  size_t i = 4, end = 4 + n;
  auto rd = [&]() {
    uint32_t v = 0;
    for (int shift = 0; i < end; shift += 7) {
      uint8_t c = b[i++];
      v |= uint32_t(c & 0x7F) << shift;
      if (!(c & 0x80)) break;
    }
    return v;
  };
  while (i < end) {
    uint32_t key = rd();
    if ((key & 7) == 0) {
      rd();
    } else if ((key & 7) == 2) {
      uint32_t len = rd();
      if (i + len > end) break;
      String s;
      s.concat((const char*)b + i, len);
      i += len;
      if (key >> 3 == 2) src = s;
      else if (key >> 3 == 4) ns = s;
      else if (key >> 3 == 6) json = s;
    } else {
      break;
    }
  }
  buf.erase(0, end);

  JsonDocument msg;
  if (deserializeJson(msg, json)) return true;
  if (log && ns != NS_BEAT) log->printf("< %s %s\n", src.c_str(), json.c_str());
  got(ns, src, msg);
  return true;
}

void Cast::got(const String& ns, const String& src, JsonDocument& msg) {
  String t = msg["type"] | "";
  if (ns == NS_BEAT) {
    if (t == "PING") {
      JsonDocument p;
      p["type"] = "PONG";
      send(NS_BEAT, src, p);
    }
    return;
  }
  if (ns == NS_CONN && t == "CLOSE" && src == transport) {  // another sender took the TV, or the app quit
    transport = "";
    mediaSession = -1;
    state = "idle";
    return;
  }
  if (t == "RECEIVER_STATUS") {
    JsonVariant level = msg["status"]["volume"]["level"];
    if (!level.isNull()) volume = level.as<float>();
    muted = msg["status"]["volume"]["muted"] | muted;
    heard++;
    // Our player isn't among the TV's apps any more (it quits one left paused for long, or
    // someone started another app): nothing of ours is on. The next play launches it again.
    bool ours = false;
    JsonArray apps = msg["status"]["applications"];
    for (JsonObject a : apps) ours = ours || String(a["appId"] | "") == APP;
    if (!ours && transport.length() && state != "loading" && !waiting) {
      transport = "";
      mediaSession = -1;
      state = "idle";
    }
  } else if (t == "MEDIA_STATUS") {
    JsonArray all = msg["status"];
    for (JsonObject s : all) media(s);
    heard++;
  } else if (t == "LOAD_FAILED" || t == "LOAD_CANCELLED" || t == "INVALID_REQUEST") {
    state = "error";
    error = "the Chromecast couldn't play it (" + t + ")";
  }
  if (waiting && (msg["requestId"] | 0) == waiting) {
    reply.set(msg);
    waiting = 0;
  }
}

void Cast::media(JsonObject s) {
  if (!s["mediaSessionId"].isNull()) mediaSession = s["mediaSessionId"].as<long>();
  String ps = s["playerState"] | "";
  if (ps == "IDLE") {
    String reason = s["idleReason"] | "";
    if (reason == "ERROR") {
      state = "error";
      error = "the Chromecast stopped with an error";
    } else if (reason == "FINISHED") {
      state = "ended";
    } else if (reason == "CANCELLED" || reason == "INTERRUPTED") {
      state = "idle";
    }
    return;
  }
  state = ps == "PLAYING" ? "playing" : ps == "PAUSED" ? "paused" : ps == "BUFFERING" ? "buffering" : "loading";
  time = s["currentTime"] | time;
  at = millis();
  float d = s["media"]["duration"] | 0.0f;
  if (d > 0) duration = d;
}

// Send with a requestId and wait for the reply that carries it.
bool Cast::ask(const char* ns, const String& dst, JsonDocument& payload, uint32_t timeoutMs) {
  int rid = ++req;
  payload["requestId"] = rid;
  waiting = rid;
  reply.clear();
  send(ns, dst, payload);
  uint32_t t0 = millis();
  while (waiting && millis() - t0 < timeoutMs && tls.connected())
    if (!pump()) delay(5);
  bool ok = !waiting;
  waiting = 0;
  return ok;
}

// The media player among the apps in the last reply.
bool Cast::findApp() {
  JsonArray apps = reply["status"]["applications"];
  for (JsonObject a : apps) {
    if (String(a["appId"] | "") == APP) {
      transport = a["transportId"] | "";
      appSession = a["sessionId"] | "";
      return transport.length() > 0;
    }
  }
  return false;
}

bool Cast::fail(const String& why) {
  close();
  state = "error";
  error = why;
  return false;
}

void Cast::close() {
  tls.stop();
  buf.clear();
  transport = "";
  mediaSession = -1;
}

// ---------------------------------------------------------------- what the console asks for

bool Cast::play(IPAddress host, uint16_t port, const String& url, const String& type, bool live, const String& title,
                float start, bool fmp4) {
  state = "loading";
  error = "";
  time = duration = 0;
  if (!tls.connected()) {
    close();
    tls.setInsecure();  // the TV's certificate vouches for nothing: it's on the home network, with no name
    if (!tls.connect(host, port, 8000)) {
      char why[120] = "";
      tls.lastError(why, sizeof why);
      return fail("couldn't connect to " + host.toString() + (why[0] ? String(": ") + why : String()));
    }
    JsonDocument c;
    c["type"] = "CONNECT";
    send(NS_CONN, "receiver-0", c);
    lastPing = millis();
  }
  if (!transport.length()) {
    JsonDocument q;
    q["type"] = "GET_STATUS";
    if (!ask(NS_RECV, "receiver-0", q, 15000)) return fail("no answer to GET_STATUS");
    if (!findApp()) {
      JsonDocument l;
      l["type"] = "LAUNCH";
      l["appId"] = APP;
      if (!ask(NS_RECV, "receiver-0", l, 25000) || !findApp()) return fail("the Chromecast didn't start its player");
    }
    JsonDocument c;
    c["type"] = "CONNECT";
    send(NS_CONN, transport, c);
  }
  JsonDocument l;
  l["type"] = "LOAD";
  l["autoplay"] = true;
  l["currentTime"] = live ? 0 : start;
  JsonObject m = l["media"].to<JsonObject>();
  m["contentId"] = url;
  m["contentType"] = type;
  m["streamType"] = live ? "LIVE" : "BUFFERED";
  m["metadata"]["metadataType"] = 0;
  m["metadata"]["title"] = title;
  if (fmp4) {  // HLS made of fMP4 segments: the receiver assumes TS unless told
    m["hlsSegmentFormat"] = "fmp4";
    m["hlsVideoSegmentFormat"] = "fmp4";
  }
  if (!ask(NS_MEDIA, transport, l, 30000)) return fail("no answer to LOAD");
  return state != "error";
}

void Cast::control(const String& op, float value) {
  if (!tls.connected()) return;
  JsonDocument m;
  m["requestId"] = 0;
  if (op == "volume") {
    m["type"] = "SET_VOLUME";
    m["volume"]["level"] = constrain(value, 0.0f, 1.0f);
    send(NS_RECV, "receiver-0", m);
  } else if (op == "mute") {
    m["type"] = "SET_VOLUME";
    m["volume"]["muted"] = value != 0;
    send(NS_RECV, "receiver-0", m);
  } else if (transport.length() && mediaSession >= 0) {
    m["type"] = op == "play" ? "PLAY" : op == "pause" ? "PAUSE" : "SEEK";
    m["mediaSessionId"] = mediaSession;
    if (op == "seek") m["currentTime"] = value;
    send(NS_MEDIA, transport, m);
  }
}

void Cast::stop() {
  if (tls.connected() && appSession.length()) {
    JsonDocument m;
    m["type"] = "STOP";
    m["sessionId"] = appSession;
    m["requestId"] = 0;
    send(NS_RECV, "receiver-0", m);
    delay(100);
  }
  close();
  state = "idle";
  time = duration = 0;
}

void Cast::settle(uint32_t ms) {
  uint32_t before = heard, t0 = millis();
  while (heard == before && millis() - t0 < ms && tls.connected())
    if (!pump()) delay(5);
}

void Cast::loop() {
  while (pump()) {}
}
