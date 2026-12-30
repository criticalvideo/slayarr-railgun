#include "airplay.h"

#include "chachapoly.h"

static const char* UA = "AirPlay/550.10";
static const char* PLIST = "application/x-apple-binary-plist";
static const char* QUEUE_CLIENT = "A6B27562-B43A-4F2D-B75F-82391E250194";  // what a Mac calls its video queue

static String uuid4() {
  uint8_t b[16];
  esp_fill_random(b, 16);
  char s[40];
  snprintf(s, sizeof s, "%02X%02X%02X%02X-%02X%02X-4%01X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", b[0], b[1], b[2], b[3], b[4], b[5], b[6] & 15, b[7],
           (b[8] & 0x3f) | 0x80, b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
  return s;
}

static void nonceOf(uint64_t n, uint8_t out[12]) {
  memset(out, 0, 4);
  for (int i = 0; i < 8; i++) out[4 + i] = n >> (8 * i);
}

// ---------------------------------------------------------------- a sealed socket

void Sealed::keys(const Bytes& write, const Bytes& read) {
  memcpy(wkey, write.data(), 32);
  memcpy(rkey, read.data(), 32);
  sealed = true;
}

void Sealed::close() {
  sock.stop();
  sealed = closed = false;
  wn = rn = 0;
  raw.clear();
  plain.clear();
}

bool Sealed::send(const Bytes& data) {
  if (!sealed) return sock.write((const uint8_t*)data.data(), data.size()) == data.size();
  Bytes out;
  uint8_t nonce[12], frame[2 + 1024 + 16];
  for (size_t i = 0; i < data.size(); i += 1024) {
    size_t n = min(data.size() - i, (size_t)1024);
    frame[0] = n, frame[1] = n >> 8;
    nonceOf(wn++, nonce);
    cp_seal(wkey, nonce, frame, 2, (const uint8_t*)data.data() + i, n, frame + 2);
    out.append((const char*)frame, 2 + n + 16);
  }
  return sock.write((const uint8_t*)out.data(), out.size()) == out.size();
}

bool Sealed::more(uint32_t timeoutMs) {
  uint32_t t0 = millis();
  bool grew = false;
  for (;;) {
    uint8_t tmp[1500];
    int n = sock.available() ? sock.read(tmp, sizeof tmp) : 0;
    if (n > 0) raw.append((const char*)tmp, n);
    if (!sealed && raw.size()) {
      plain += raw;
      raw.clear();
      grew = true;
    }
    while (sealed && raw.size() >= 2) {
      size_t len = (uint8_t)raw[0] | (uint8_t)raw[1] << 8;
      if (raw.size() < 2 + len + 16) break;
      uint8_t nonce[12];
      Bytes out(len, '\0');
      nonceOf(rn++, nonce);
      if (!cp_open(rkey, nonce, (const uint8_t*)raw.data(), 2, (const uint8_t*)raw.data() + 2, len, (uint8_t*)&out[0])) {
        closed = true;
        return grew;
      }
      plain += out;
      raw.erase(0, 2 + len + 16);
      grew = true;
    }
    if (grew) return true;
    if (n > 0) continue;
    if (!sock.connected()) {
      closed = true;
      return false;
    }
    if (millis() - t0 >= timeoutMs) return false;
    delay(2);
  }
}

bool takeMessage(Bytes& plain, String& first, String& head, Bytes& body) {
  size_t end = plain.find("\r\n\r\n");
  if (end == Bytes::npos) return false;
  head = String(plain.substr(0, end).c_str());
  String lower = head;
  lower.toLowerCase();
  int at = lower.indexOf("content-length:");
  size_t len = at < 0 ? 0 : lower.substring(at + 15).toInt();
  if (plain.size() < end + 4 + len) return false;
  int nl = head.indexOf("\r\n");
  first = nl < 0 ? head : head.substring(0, nl);
  body = plain.substr(end + 4, len);
  plain.erase(0, end + 4 + len);
  return true;
}

// ---------------------------------------------------------------- a paired connection

bool AirConn::open(IPAddress h, uint16_t p, bool pair) {
  close();
  host = h, port = p;
  error = "";
  if (!io.sock.connect(host, port, 8000)) {
    error = "couldn't connect";
    return false;
  }
  io.sock.setNoDelay(true);
  session = uuid4();
  if (pair && !pairSetup()) {
    io.sock.stop();
    return false;
  }
  return true;
}

void AirConn::close() {
  io.close();
  cseq = 0;
  secret.clear();
}

bool AirConn::pairSetup() {
  uint32_t t0 = millis();
  Srp srp;
  auto step = [&](const Bytes& body) {
    int code = request("POST", "/pair-setup", body, "application/octet-stream", {{"X-Apple-HKP", "4"}});
    if (code == 470 || code == 401) error = "it asks for a code to pair, which isn't built yet";
    else if (code != 200) error = code ? "pairing: HTTP " + String(code) : "pairing: " + error;
    return code == 200 ? untlv(answer) : std::map<uint8_t, Bytes>();
  };
  Bytes m;
  tlv(m, TLV_METHOD, Bytes(1, '\0'));
  tlv(m, TLV_STATE, "\x01");
  tlv(m, TLV_FLAGS, "\x10");  // transient: no keys kept
  auto m2 = step(m);
  if (error.length()) return false;
  if (m2.count(TLV_ERROR) || !m2.count(TLV_PUBLIC_KEY) || !m2.count(TLV_SALT)) {
    error = "pairing refused";
    return false;
  }
  Bytes proof = srp.process(m2[TLV_SALT], m2[TLV_PUBLIC_KEY]);
  if (proof.empty()) {
    error = "pairing: a bad key from the TV";
    return false;
  }
  m.clear();
  tlv(m, TLV_STATE, "\x03");
  tlv(m, TLV_PUBLIC_KEY, srp.pub());
  tlv(m, TLV_PROOF, proof);
  auto m4 = step(m);
  if (error.length()) return false;
  if (m4.count(TLV_ERROR) || !srp.verify(m4[TLV_PROOF])) {
    error = "pairing failed: the TV didn't prove it";
    return false;
  }
  secret = srp.key;
  io.keys(hkdf(secret, "Control-Salt", "Control-Write-Encryption-Key"), hkdf(secret, "Control-Salt", "Control-Read-Encryption-Key"));
  pairMs = millis() - t0;
  return true;
}

int AirConn::request(const char* method, const String& path, const Bytes& body, const char* contentType, const std::map<String, String>& headers, bool rtsp) {
  String head = String(method) + " " + path + (rtsp ? " RTSP/1.0\r\n" : " HTTP/1.1\r\n");
  head += "Host: " + host.toString() + ":" + String(port) + "\r\nUser-Agent: " + UA + "\r\nContent-Length: " + String(body.size()) + "\r\nX-Apple-Session-ID: " + session + "\r\n";
  if (contentType) head += String("Content-Type: ") + contentType + "\r\n";
  for (auto& h : headers) head += h.first + ": " + h.second + "\r\n";
  if (rtsp) head += "CSeq: " + String(cseq++) + "\r\nDACP-ID: 0123456789ABCDEF\r\nClient-Instance: 0123456789ABCDEF\r\nActive-Remote: 1\r\n";
  head += "\r\n";
  answer.clear();
  if (!io.send(Bytes(head.c_str(), head.length()) + body)) {
    error = "couldn't send";
    return 0;
  }
  String first, top;
  uint32_t t0 = millis();
  while (!takeMessage(io.plain, first, top, answer)) {
    io.more(500);
    if (io.closed || millis() - t0 > 15000) {
      error = io.closed ? "the TV closed the connection" : "the TV didn't answer";
      return 0;
    }
  }
  int sp = first.indexOf(' ');
  return first.substring(sp + 1, sp + 4).toInt();
}

// ---------------------------------------------------------------- a video on a TV's play queue

static Plist timeOf(float seconds) {
  return Plist::dict().set("flags", 1).set("value", (int64_t)(seconds * 1000)).set("epoch", 0).set("timescale", 1000);
}

// A time the TV sent, in seconds; NAN for none (a live channel's length is "indefinite").
static float secondsOf(const Plist& t) {
  int flags = t["flags"].num();
  if (t.kind != Plist::DICT || !t["timescale"].num() || !(flags & 1) || (flags & 28)) return NAN;
  return t["value"].num() / t["timescale"].num();
}

bool AirTv::fail(const String& why) {
  over("error", why);
  return false;
}

void AirTv::over(const char* how, const String& why) {
  alive = false;
  conn.close();
  events.close();
  state = how;
  error = why;
  heard++;
}

int AirTv::command(const Plist& c) {
  Plist wrap = Plist::dict().set("params", Plist::dict().set("data", Plist::data(bplist_write(c))));
  return conn.request("POST", "/command", bplist_write(wrap), PLIST, {{"X-Apple-StreamID", streamId}}, true);
}

bool AirTv::play(IPAddress host, uint16_t port, const String& url, float start, const String& title) {
  alive = false;
  conn.close();
  events.close();
  state = "loading";
  error = "";
  time = start, duration = 0, at = millis();
  played = false;
  if (!conn.open(host, port, true)) return fail("couldn't reach it: " + conn.error);
  if (log) log->printf("[airplay] paired in %lu ms\n", conn.pairMs);

  uri = "rtsp://" + WiFi.localIP().toString() + "/" + String(esp_random());
  Plist setup = Plist::dict();
  setup.set("deviceID", "AA:BB:CC:DD:EE:FF").set("macAddress", "AA:BB:CC:DD:EE:FF").set("sessionUUID", conn.session.c_str());
  setup.set("name", "slayarr").set("model", "slayarr").set("sourceVersion", "550.10").set("isMultiSelectAirPlay", true);
  setup.set("groupContainsGroupLeader", false).set("senderSupportsRelay", false).set("statsCollectionEnabled", false);
  int code = conn.request("SETUP", uri, bplist_write(setup), PLIST, {}, true);
  if (code != 200) return fail(code ? "the TV refused the session (HTTP " + String(code) + ")" : "couldn't reach it: " + conn.error);
  Plist a;
  bplist_read(conn.answer, a);
  int eventPort = a["eventPort"].num();
  if (!eventPort || !events.sock.connect(host, eventPort, 8000)) return fail("the TV gave no way to hear from it");
  events.sock.setNoDelay(true);
  // Named from the TV's side: what it reads is what we write.
  events.keys(hkdf(conn.secret, "Events-Salt", "Events-Read-Encryption-Key"), hkdf(conn.secret, "Events-Salt", "Events-Write-Encryption-Key"));

  conn.request("RECORD", uri, "", nullptr, {}, true);
  Plist stream = Plist::dict().set("type", 130).set("controlType", 1).set("channelID", (conn.session + "-RCS-2").c_str());
  stream.set("clientUUID", uuid4().c_str()).set("clientTypeUUID", QUEUE_CLIENT);
  code = conn.request("SETUP", uri, bplist_write(Plist::dict().set("streams", Plist::array().add(stream))), PLIST, {}, true);
  if (code != 200) return fail(code ? "the TV has no play queue (HTTP " + String(code) + ")" : "couldn't reach it: " + conn.error);
  bplist_read(conn.answer, a);
  char id[24];
  snprintf(id, sizeof id, "%lld", (long long)a["streams"][0]["streamID"].i);
  streamId = id;

  item = uuid4();
  Plist never = Plist::dict().set("flags", 0).set("value", 0).set("epoch", 0).set("timescale", 0);
  Plist it = Plist::dict();
  it.set("uuid", item.c_str()).set("Content-Location", url.c_str()).set("playbackRestrictions", 0).set("referenceRestrictions", 3);
  it.set("supportsIntegratedTimeline", false).set("allowedCommonMediaClientDataKeys", 0).set("snapTimeToPausePlayback", false);
  it.set("clientBundleID", "red.fission.slayarr");
  if (url.indexOf(".m3u8") >= 0) {  // HLS goes as "streaming", which a live playlist needs
    it.set("mediaType", "streaming").set("timeToPausePlayback", never).set("timeToPauseBuffering", never);
    if (start > 0) it.set("Start-Position", timeOf(start));  // none: a channel starts where the TV likes
  } else {
    it.set("mediaType", "file").set("Start-Position", timeOf(start));
  }
  // actionAtItemEnd 1: hold the last picture, so the end is reported (as iOS and macOS do).
  const Plist steps[] = {Plist::dict().set("type", "insertPlayQueueItem").set("item", it),
                         Plist::dict().set("type", "setProperty").set("property", "actionAtItemEnd").set("value", 1),
                         Plist::dict().set("type", "setRate").set("rate", 1.0)};
  for (auto& c : steps) {
    code = command(c);
    if (code != 200) return fail(code ? "the TV refused it (" + String(c["type"].s.c_str()) + ": HTTP " + String(code) + ")" : "couldn't reach it: " + conn.error);
  }
  alive = true;
  askedAt = 0, asks = 0;
  return true;
}

// What the TV says on the event channel: each a request, answered 200, most a report.
void AirTv::pump() {
  // All that's waiting, not one read's worth: a TV says a lot while it buffers, and with a server
  // set the board only comes by every couple of seconds, so a little at a time fell behind (the
  // server saw "loading" for 13 s on a TV that was playing).
  while (events.more(0)) {}
  String first, head;
  Bytes body;
  while (takeMessage(events.plain, first, head, body)) {
    String lower = head;
    lower.toLowerCase();
    int at = lower.indexOf("cseq:");
    String proto = first.substring(first.lastIndexOf(' ') + 1);
    String reply = proto + " 200 OK\r\nContent-Length: 0\r\nAudio-Latency: 0\r\n";
    if (at >= 0) reply += "CSeq: " + String(lower.substring(at + 5).toInt()) + "\r\n";
    reply += "\r\n";
    events.send(Bytes(reply.c_str(), reply.length()));
    Plist c, inner;
    if (first.indexOf(" /command ") > 0 && bplist_read(body, c)) {
      const Plist& data = c["params"]["data"];
      report(data.kind == Plist::DATA && bplist_read(data.s, inner) ? inner : c);
    }
  }
  if (events.closed && alive) over("idle");  // by the TV: it went back to its own screen
}

void AirTv::report(const Plist& c) {
  String kind = c["type"].s.c_str(), name = c["name"].s.c_str();
  for (const char* key : {"item", "itemCurrent"})  // about another video (one someone else queued): not ours
    if (c[key].kind == Plist::DICT && c[key].has("uuid") && item != c[key]["uuid"].s.c_str()) return;
  if (log) log->printf("[airplay] %s %s\n", kind.c_str(), name.c_str());
  if (kind == "playbackState" || kind == "playbackInfo") {
    const Plist& info = c.has("info") ? c["info"] : c["params"];
    String nowIs = info["playbackState"].s.c_str();
    if (!nowIs.length() && kind == "playbackState") nowIs = name;
    if (nowIs == "stopped") return played ? over("idle") : over("error", "the TV stopped before playing it");
    played = played || nowIs == "playing" || nowIs == "paused";
    if (nowIs.length()) state = nowIs == "playing" || nowIs == "paused" ? nowIs : played ? "buffering" : "loading";
    float pos = secondsOf(info["position"]), dur = secondsOf(info["duration"]);
    if (!isnan(pos)) time = pos, at = millis();
    if (info.has("duration")) duration = isnan(dur) ? 0 : dur;
    heard++;
  } else if (kind == "notification" && name == "itemPlayedToEnd") {
    over("ended");
  } else if (kind == "notification" && name == "itemRemoved") {
    played ? over("idle") : over("error", "the TV dropped it before playing it");
  } else if (kind == "error" || name == "itemFailedToPlayToEnd") {
    over("error", "the TV couldn't play it " + String((long)c["error"]["code"].num()));
  } else if (kind == "unhandledURL" && !played && !c["request"]["FCUP_Response_IsContentKeyRequest"].num()) {
    over("error", "the TV couldn't fetch the video");
  }
}

// Every 2 s: the feedback that keeps the session open, and where the video is.
void AirTv::loop() {
  if (!alive) return;
  pump();
  if (!alive || millis() - askedAt < 2000) return;
  askedAt = millis();
  asks++;
  if (!conn.request("POST", "/feedback", "", nullptr, {}, true) ||
      !command(Plist::dict().set("type", "playbackInfo").set("kind", "request").set("messageID", (int)asks))) {
    fail("lost the connection: " + conn.error);
    return;
  }
  if (asks % 3 == 1) readVolume();  // at the start, then every third time: the TV's own remote moves it too
}

// Volume, the way AirPlay has always carried it: an RTSP parameter in decibels, 0 the loudest,
// -30 the quietest, -144 muted. Here it's 0..1 like a Chromecast's.
void AirTv::readVolume() {
  if (conn.request("GET_PARAMETER", uri, "volume\r\n", "text/parameters", {}, true) != 200) return;
  size_t i = conn.answer.find("volume:");
  if (i == Bytes::npos) return;
  float db = atof(conn.answer.c_str() + i + 7), level = constrain((db + 30) / 30, 0.0f, 1.0f);
  if (db > -100 && level > 0) loud = level;
  volume = level;
  muted = db <= -100;
}

void AirTv::setVolume(float level) {
  level = constrain(level, 0.0f, 1.0f);
  if (level > 0) loud = level;
  char b[40];
  snprintf(b, sizeof b, "volume: %.6f\r\n", level <= 0 ? -144.0 : -30.0 + 30.0 * level);
  conn.request("SET_PARAMETER", uri, b, "text/parameters", {}, true);
  volume = level;
  muted = level <= 0;
  heard++;
}

void AirTv::control(const String& op, float value) {
  if (!alive) return;
  if (op == "play" || op == "pause") {
    command(Plist::dict().set("type", "setRate").set("rate", op == "play" ? 1.0 : 0.0));
  } else if (op == "seek") {
    command(Plist::dict().set("type", "seek").set("kind", "request").set("messageID", (int)(millis() / 1000)).set("item", Plist::dict().set("uuid", item.c_str())).set("time", timeOf(value)));
  } else if (op == "volume") {
    setVolume(value);
  } else if (op == "mute") {
    setVolume(value != 0 ? 0 : loud);
  }
}

// After a control: ask where it's at now, and wait for the TV to say.
void AirTv::settle(uint32_t ms) {
  if (!alive) return;
  uint32_t before = heard, t0 = millis();
  command(Plist::dict().set("type", "playbackInfo").set("kind", "request").set("messageID", (int)++asks));
  while (alive && heard == before && millis() - t0 < ms) {
    pump();
    delay(5);
  }
}

void AirTv::stop() {
  alive = false;
  conn.close();  // the play queue has no stop: closing is it
  events.close();
  state = "idle";
  time = duration = 0;
}
