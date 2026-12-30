// A helper for slayarr in a house that has no slayarr server: it joins the Wi-Fi, finds the
// TVs, calls the server (it's behind this house's router, so the server can't call it) and plays
// on them what the server says. slayarr/cast/helper.py is the other end and says what's sent.
// A serial console does the same by hand. Setting it up needs no cable: with no Wi-Fi to join it
// makes a network of its own with a page on it (see "set-up from a phone"). Type `help`.
#include <Arduino.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_mac.h>
#include <esp_ota_ops.h>
#include <esp_wifi.h>
#include <lwip/sockets.h>
#include <map>
#include <mbedtls/bignum.h>
#include <memory>
#include <vector>

#include "airplay.h"
#include "cast.h"
#include "link.h"
#include "nets.h"
#include "setup_page.h"
#include "srp_group.h"

// This program's number. A board asks now and then whether there's a higher one (see "updates").
#define VERSION 9

// Where a newer one is, for this kind of chip. A program for one chip is nothing to another, so each
// has a folder of its own; the S3 was first and has the top one, where the boards already out look.
#if CONFIG_IDF_TARGET_ESP32S3
#define UPDATES "https://slayarr.com/helper/firmware.json"
#else
#define UPDATES "https://slayarr.com/helper/" CONFIG_IDF_TARGET "/firmware.json"
#endif

// A program that has just arrived as an update isn't trusted by the chip until this code says it
// works (trial, below): if it crashes or is restarted before that, the chip starts the old one
// again by itself. Without this the core would trust it the moment it started.
extern "C" bool verifyRollbackLater() { return true; }

// The board has two USB sockets (see platformio.ini). Print to both, read from both.
// The chip's own USB port waits for someone to read what's printed: with nobody there, a line
// held the board up for a second (and the server's orders with it). So a line goes there only
// when there's room for all of it, and is dropped when there isn't: printing never waits.
struct Both : Print {
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* b, size_t n) override {
    Serial0.write(b, n);
    if ((size_t)Serial.availableForWrite() >= n) Serial.write(b, n);
    return n;
  }
} out;

struct Tv {
  String uid, name, kind, model;  // kind: chromecast or airplay
  String features;                // an AirPlay TV's, as it advertises them ("0x..,0x..")
  IPAddress ip;
  uint16_t port;
  uint8_t missed;  // looks in a row it didn't answer: mDNS drops one now and then
};

Preferences prefs;
std::vector<Tv> tvs;
std::map<String, std::unique_ptr<Player>> casts;  // a TV's uid -> what we're playing on it
std::map<String, String> said;                   // and the last state the console showed for it
bool logging = false;
String line;

// The server: where it is, our key to it, what this house is called there.
String server, key, house, boardId;
WiFiClient plain;
WiFiClientSecure secure;
HTTPClient http;
long did = 0;  // the order just done, to say so in the next call
JsonDocument answer;
bool linked = false;
uint32_t retryAt = 0, lookedAt = 0;
String serverSaid;       // why the last call got no answer, in words (for the set-up page)
bool wifiUp = false;     // joined, and mDNS started on it
bool lookNow = false;    // told to look for a newer program (the server's order)
bool restartNow = false; // told to restart (the server's order)
bool apUp = false;       // the board's own set-up network came up when asked

// Set-up from a phone (further down): the board's own network and page, while they're up.
WebServer* web = nullptr;
DNSServer* dns = nullptr;
static void openSetup(uint32_t forMs);
static void closeSetup();

// ---------------------------------------------------------------- Wi-Fi and the TVs

std::vector<Net> nets;  // the Wi-Fi it knows (nets.h)
size_t turn = 0;        // which of them is next, when joining one didn't work

// The list is kept as "nets". "ssid" and "pass" stay the one joined last, as programs before
// version 9 kept it, so a board that goes back to its old program still finds its Wi-Fi.
static void saveNets() {
  prefs.putString("nets", writeNets(nets).c_str());
  prefs.putString("ssid", nets.size() ? nets[0].ssid.c_str() : "");
  prefs.putString("pass", nets.size() ? nets[0].pass.c_str() : "");
}

static void loadNets() {
  nets = readNets(prefs.getString("nets").c_str());
  String ssid = prefs.getString("ssid");  // saved by an older program (or since going back to one)
  if (ssid.length() && (nets.empty() || nets[0].ssid != ssid.c_str())) {
    joinedNet(nets, {ssid.c_str(), prefs.getString("pass").c_str()});
    saveNets();
  }
}

// The known ones in the air, strongest first (netOrder). Takes a few seconds.
static std::vector<Net> inRange() {
  std::vector<std::pair<std::string, int>> seen;
  int n = nets.size() > 1 ? WiFi.scanNetworks() : 0;  // with one there's nothing to choose
  for (int i = 0; i < n; i++) seen.push_back({WiFi.SSID(i).c_str(), WiFi.RSSI(i)});
  WiFi.scanDelete();
  return netOrder(nets, seen);
}

// Try one of the known ones, without waiting for it; the next one each time it's called.
static void rejoin() {
  if (nets.empty()) return;
  WiFi.mode(web ? WIFI_AP_STA : WIFI_STA);
  if (WiFi.status() != WL_CONNECTED) WiFi.disconnect();  // it can't look while it's still trying one
  std::vector<Net> order = inRange();
  const Net& n = order[turn++ % order.size()];
  WiFi.begin(n.ssid.c_str(), n.pass.c_str());
}

volatile int whyNot = 0;      // the chip's reason for the last Wi-Fi it couldn't join or lost
volatile bool onAir = false;  // on the Wi-Fi itself, with or without an address from the router
static void heard(arduino_event_id_t e, arduino_event_info_t i) {
  onAir = e == ARDUINO_EVENT_WIFI_STA_CONNECTED;
  if (onAir) return;
  whyNot = i.wifi_sta_disconnected.reason;
  if (logging) out.printf("[wifi] off: %s, %d dBm\n", WiFi.disconnectReasonName((wifi_err_reason_t)whyNot), i.wifi_sta_disconnected.rssi);
}

// A router can keep offering an address something else in the house already has (seen 2026-12-29).
// The chip notices and turns it down, the router offers the same one again, and the board is on the
// Wi-Fi with no address for good. A router keeps addresses by MAC, so under another one it's given
// another: the board's own with the "made up locally" bit. True when it switched; the caller joins again.
bool otherMac = false;
static bool wearMac(bool other) {
  uint8_t m[6];
  esp_read_mac(m, ESP_MAC_WIFI_STA);
  if (other) m[0] |= 2;
  esp_err_t rc = esp_wifi_set_mac(WIFI_IF_STA, m);
  if (rc != ESP_OK) out.printf("[wifi] can't change its MAC: %s\n", esp_err_to_name(rc));
  else otherMac = other;
  return rc == ESP_OK;
}
static bool noAddress() {
  if (!onAir || WiFi.status() == WL_CONNECTED) return false;
  out.println("\n[wifi] on it, but the router gives no address it can use: asking as another device");
  WiFi.disconnect();
  delay(100);
  if (!wearMac(!otherMac)) return false;
  prefs.putBool("mac2", otherMac);
  return true;
}

static bool joinOne(const Net& net) {
  out.printf("Joining %s", net.ssid.c_str());
  WiFi.setSleep(false);  // on USB power: answer at once instead of dozing between beacons
  WiFi.setAutoReconnect(true);
  WiFi.begin(net.ssid.c_str(), net.pass.c_str());
  for (int i = 0; i < 50 && WiFi.status() != WL_CONNECTED; i++) {
    if (i == 24 && noAddress()) WiFi.begin(net.ssid.c_str(), net.pass.c_str());
    delay(500);
    out.print(".");
  }
  if (WiFi.status() != WL_CONNECTED) {
    out.printf(" couldn't: %s (the board is 2.4 GHz only)\n", onAir ? "the router gave it no address" : WiFi.disconnectReasonName((wifi_err_reason_t)whyNot));
    WiFi.disconnect();
    return false;
  }
  out.printf(" ok, %s, %d dBm\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
  joinedNet(nets, net);
  saveNets();
  MDNS.begin("esp32-sender");
  wifiUp = true;
  return true;
}

static bool joinWifi() {
  if (nets.empty()) {
    out.println("No Wi-Fi saved yet: wifi <name> <password>");
    return false;
  }
  WiFi.mode(web ? WIFI_AP_STA : WIFI_STA);
  for (const Net& n : inRange())
    if (joinOne(n)) return true;
  return false;
}

static bool active() {
  for (auto& c : casts)
    if (c.second->connected()) return true;
  return false;
}

// Look for TVs (about 6 s). One that doesn't answer three looks running is gone.
static void look(bool show) {
  uint32_t t0 = millis();
  for (auto& t : tvs) t.missed++;
  auto found = [&](Tv tv) {
    if (!tv.uid.length()) tv.uid = tv.name;
    for (auto& t : tvs)
      if (t.uid == tv.uid && t.kind == tv.kind) {
        t = tv;
        return;
      }
    tvs.push_back(tv);
  };
  int n = MDNS.queryService("googlecast", "tcp");
  for (int i = 0; i < n; i++) {
    String fn = MDNS.txt(i, "fn");  // the name on the TV's screen
    found({MDNS.txt(i, "id"), fn.length() ? fn : MDNS.hostname(i), "chromecast", MDNS.txt(i, "md"), "", MDNS.address(i), MDNS.port(i), 0});
  }
  n = MDNS.queryService("airplay", "tcp");
  for (int i = 0; i < n; i++)
    found({MDNS.txt(i, "deviceid"), MDNS.instanceName(i), "airplay", MDNS.txt(i, "model"), MDNS.txt(i, "features"), MDNS.address(i), MDNS.port(i), 0});
  // A Chromecast named by hand (tv <ip[:port]> <name>), for one mDNS can't find.
  String byHand = prefs.getString("tv");
  int sp = byHand.indexOf(' '), colon = byHand.indexOf(':');
  IPAddress ip;
  if (sp > 0 && ip.fromString(byHand.substring(0, colon > 0 && colon < sp ? colon : sp))) {
    uint16_t port = colon > 0 && colon < sp ? byHand.substring(colon + 1, sp).toInt() : 8009;
    bool there = false;  // found by itself this time, or before: not twice in the list
    for (auto& t : tvs) there = there || (t.kind == "chromecast" && t.ip == ip && t.port == port && t.uid != byHand.substring(0, sp));
    if (!there) found({byHand.substring(0, sp), byHand.substring(sp + 1), "chromecast", "", "", ip, port, 0});
  }
  for (size_t i = tvs.size(); i-- > 0;)
    if (tvs[i].missed >= 3 && !casts.count(tvs[i].uid)) tvs.erase(tvs.begin() + i);
  lookedAt = millis();
  if (!show) return;
  for (size_t i = 0; i < tvs.size(); i++)
    out.printf("%2d  %-10s %-28s %s:%d\n", (int)i + 1, tvs[i].kind.c_str(), tvs[i].name.c_str(), tvs[i].ip.toString().c_str(), tvs[i].port);
  out.printf("%d found in %lu ms\n", (int)tvs.size(), millis() - t0);
}

// What plays on a TV: a Chromecast's or an AirPlay TV's, made the first time it's needed.
template <class T>
static T& playerOn(const String& uid) {
  auto& c = casts[uid];
  if (!c) c.reset(new T());
  c->log = logging ? &out : nullptr;
  return static_cast<T&>(*c);
}

static String stateLine(Player& c) {
  char b[160];
  if (c.state == "error") snprintf(b, sizeof b, "error: %s", c.error.c_str());
  else if (c.state == "idle") snprintf(b, sizeof b, "idle");
  else snprintf(b, sizeof b, "%s  %.0f / %.0f s  volume %.2f", c.state.c_str(), c.now(), c.duration, c.volume);
  return b;
}

// ---------------------------------------------------------------- the server

static void stateOf(Player& c, JsonObject o) {
  o["state"] = c.state;
  o["time"] = c.now();
  o["duration"] = c.duration;
  if (c.volume >= 0) o["volume"] = c.volume;
  o["muted"] = c.muted;
  if (c.state == "error") o["error"] = c.error;
}

// Do what the server said, and keep the TV's word on it for the next call.
static void obey(JsonDocument& o) {
  String op = o["op"] | "", uid = o["tv"] | "";
  did = o["n"] | 0;
  answer.clear();
  if (op == "scan") {
    look(false);
    return;
  }
  // Orders about the board itself, from the owner's list of railguns (no TV in them).
  if (op == "update") {  // look for a newer program now (and try again one that failed before)
    out.println("[server] look for an update");
    lookNow = true;
    return;
  }
  if (op == "name") {  // what this house is called
    String v = o["v"] | "";
    v.trim();
    if (v.length()) {
      house = v.substring(0, 40);
      prefs.putString("name", house);
      out.printf("[server] this house is \"%s\"\n", house.c_str());
    }
    return;
  }
  if (op == "setup") {  // the set-up network and page, for 10 minutes
    out.println("[server] open the set-up page");
    openSetup(600000);
    return;
  }
  if (op == "restart") {  // once the server has heard that it will
    out.println("[server] restart");
    restartNow = true;
    return;
  }
  Tv* tv = nullptr;
  for (auto& t : tvs)
    if (t.uid == uid) tv = &t;
  if (!tv) {
    answer["state"] = "error";
    answer["error"] = "that TV isn't on the Wi-Fi any more";
    return;
  }
  out.printf("[server] %s on %s\n", op.c_str(), tv->name.c_str());
  bool air = tv->kind == "airplay";
  Player& c = air ? (Player&)playerOn<AirTv>(uid) : (Player&)playerOn<Cast>(uid);
  if (op == "load" && air) {  // a URL to play; "play" is go on
    static_cast<AirTv&>(c).play(tv->ip, tv->port, o["url"] | "", o["t"] | 0.0f, o["title"] | "");
  } else if (op == "load") {
    static_cast<Cast&>(c).play(tv->ip, tv->port, o["url"] | "", o["type"] | "video/mp4", o["live"] | false, o["title"] | "", o["t"] | 0.0f, o["fmp4"] | false);
  } else if (op == "stop") {
    c.stop();
  } else {
    c.control(op, o["v"].is<bool>() ? (o["v"].as<bool>() ? 1.0f : 0.0f) : (o["v"] | 0.0f));
    c.settle(1500);
  }
  stateOf(c, answer.to<JsonObject>());
}

// The call to the server is held open there until it has an order (up to 10 s), and a TV can't
// be left alone that long: an AirPlay TV waits for an answer to each thing it reports, and one
// kept waiting 2 s a time took 13 s to start a film. So the call is made on a thread of its own.
// The main loop hands it what to say and takes what came back, one at a time:
// 0 nothing out (the loop's turn), 1 being asked (the thread's), 2 answered (the loop's).
volatile int calling = 0;
String callUrl, callBody, callAnswer;
int callCode = 0;
uint32_t callMs = 0, callAt = 0, callWait = 0;  // how long it took; when it went; how long the server holds it
volatile bool callNew = false; // it needed a new connection (the kept one had closed)
volatile bool callCut = false; // the loop cut it short (watchCall)
char callWhy[120] = "";  // what TLS said went wrong, if it was that

// How long a call may take before it's cut. A healthy one comes back 0.1 to 0.4 s after the
// server's hold. In a night of measuring,
// the stalls were all on a kept connection that had died without a word, while a new one got
// through at once; and lwIP waits twice as long each time it sends a lost packet again,
// so a kept call 2 s late is better made again than waited on. A new connection has its TLS
// handshake to make first, so it gets 4 s. The C6 is slower at the maths: 3 s with nothing else to
// do (2 of them checking the certificate), more with a TV on, so there it gets 10.
#if CONFIG_IDF_TARGET_ESP32S3
const uint32_t NEW_CALL = 4000;
#else
const uint32_t NEW_CALL = 10000;
#endif
static uint32_t callLimit() { return callWait + (callNew ? NEW_CALL : 2000); }

static void caller(void*) {
  for (;;) {
    if (calling != 1) {
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    uint32_t t0 = millis();
    http.setReuse(true);
    http.setConnectTimeout(4000);  // a server that's there answers in under a second
    http.setTimeout(20000);
    callAnswer = "";
    if (!http.begin(callUrl.startsWith("https://") ? (NetworkClient&)secure : (NetworkClient&)plain, callUrl)) {
      callCode = -100;
    } else {
      http.addHeader("Content-Type", "application/json");
      http.addHeader("X-Key", key);
      callNew = !http.connected();
      callCode = http.POST(callBody);
      if (callCode == 200) callAnswer = http.getString();
      callWhy[0] = 0;
      if (callCode < 0 && callUrl.startsWith("https://")) secure.lastError(callWhy, sizeof callWhy);
      http.end();
      if (callCode < 0) (callUrl.startsWith("https://") ? (NetworkClient&)secure : (NetworkClient&)plain).stop();  // the next on a new one
    }
    callMs = millis() - t0;
    calling = 2;
  }
}

// What we know, for the server; and what it answered the last time: an order, or nothing.
static void call() {
  if (calling == 2) {
    calling = 0;
    if (logging) out.printf("[call] %lu ms, HTTP %d, did %ld\n", callMs, callCode, did);
    if (callCut || callMs > callLimit())  // what it was doing, to find out where calls stall
      out.printf("[server] a call took %lu ms: %s, on a %s connection, Wi-Fi %d dBm%s\n", callMs,
                 callCode == 200 ? "answered" : http.errorToString(callCode).c_str(), callNew ? "new" : "kept", WiFi.RSSI(),
                 callCut ? ". Cut: calling again" : "");
    if (callCode != 200 && callCut && linked) {
      retryAt = millis();  // at once, on a new connection: an order may be waiting on it
      return;
    }
    if (callCode != 200) {
      if (linked || !retryAt) out.printf("[server] no answer (%s)\n", callCode >= 0 ? String(callCode).c_str() : callWhy[0] ? callWhy : http.errorToString(callCode).c_str());
      serverSaid = callCode == 401 || callCode == 403 ? String("that server doesn't know this railgun's key (was it removed?)")
                   : callCode == 404 || callCode == 502 ? "that address answers, but has no cast server for railguns (HTTP " + String(callCode) + ")"
                   : callCode >= 0 ? "that server answered HTTP " + String(callCode)
                   : callWhy[0] ? String("couldn't reach it safely: ") + callWhy
                   : "couldn't reach it: " + http.errorToString(callCode);
      linked = false;
      retryAt = millis() + 5000;
      return;
    }
    did = 0;
    JsonDocument order;
    deserializeJson(order, callAnswer);
    if (!linked) out.printf("[server] linked as %s\n", house.c_str());
    linked = true;
    serverSaid = "";
    if (order["n"] | 0) obey(order);
  }
  if (calling || !server.length() || WiFi.status() != WL_CONNECTED || millis() < retryAt) return;
  JsonDocument r;
  r["name"] = house;
  r["v"] = VERSION;
  if (web) r["setup"] = apUp;  // its own set-up network is up (false: asked for, and the chip wouldn't)
  int wait = active() ? 2 : 10;  // short while a TV is on: the server's view of it is only as fresh as the last call
  r["wait"] = wait;
  JsonArray list = r["tvs"].to<JsonArray>();
  for (auto& t : tvs) {
    JsonObject o = list.add<JsonObject>();
    o["uid"] = t.uid;
    o["name"] = t.name;
    o["kind"] = t.kind;
    o["model"] = t.model;
    if (t.features.length()) o["features"] = t.features;
  }
  JsonObject states = r["states"].to<JsonObject>();
  for (auto& c : casts) stateOf(*c.second, states[c.first].to<JsonObject>());
  if (did) {
    r["did"] = did;
    r["answer"] = answer;
  }
  callBody = "";
  serializeJson(r, callBody);
  callUrl = server + "/helper?id=" + boardId;
  callAt = millis();
  callWait = wait * 1000;
  callCut = false;
  calling = 1;
}

// A call that takes far longer than the server holds one is stuck on the way. Seen on 2026-12-01:
// calls that took up to a minute, the answer held up somewhere between the server and the board
// (a lost packet sent again, then again, waiting longer each time), and the orders behind it
// (play, pause) waited too until the page gave up on them. So it's cut from here: shutting its
// socket makes the calling thread's stuck read or write give up at once (lwIP's sockets may be
// used from two tasks), and the next call goes out on a new connection, which starts afresh.
static void watchCall() {
  if (calling != 1 || callCut || millis() - callAt < callLimit()) return;
  int fd = callUrl.startsWith("https://") ? secure.fd() : plain.fd();
  if (fd < 0) return;  // still finding the server's address: nothing to cut yet
  callCut = true;
  shutdown(fd, SHUT_RDWR);
}

// ---------------------------------------------------------------- updates

// A board in someone else's house has no cable to it, so it fetches its own program: a small file
// says the newest version, where it is and its MD5 (release.py writes it). Both come over https
// from a server checked like slayarr's, and the program is only kept if every byte matches.
// The board has room for two programs and writes the new one beside the old. Then the new one is
// on trial: it has to reach the slayarr server within 5 minutes of starting, as the old one just
// had. If it can't, the board goes back to the old one and never fetches that version again.
String updates;        // where the small file is ("" for no updates)
int trying = 0;        // this program's version, while it's on trial
uint32_t askAt = 60000;  // a minute after starting, then every 6 hours

static void update(bool asked) {
  askAt = millis() + 6 * 3600 * 1000UL;
  if (!updates.startsWith("https://")) {
    if (asked) out.println("No updates: update <https address of firmware.json>");
    return;
  }
  NetworkClientSecure c;
  c.useBuiltinCACertBundle();
  HTTPClient h;
  h.setConnectTimeout(8000);
  h.setTimeout(15000);
  JsonDocument m;
  int code = h.begin(c, updates) ? h.GET() : -100;
  if (code == 200) deserializeJson(m, h.getString());
  h.end();
  int v = m["version"] | 0;
  String url = m["url"] | "", md5 = m["md5"] | "";
  if (code != 200 || !v) {
    if (asked) out.printf("[update] nothing readable at %s (%d)\n", updates.c_str(), code);
    return;
  }
  String chip = m["chip"] | "esp32s3";  // files from before there were two kinds don't say
  if (chip != CONFIG_IDF_TARGET) {
    out.printf("[update] that program is for an %s and this is an %s: left alone\n", chip.c_str(), CONFIG_IDF_TARGET);
    return;
  }
  if (v <= VERSION || (!asked && v == prefs.getInt("bad"))) {
    if (asked) out.printf("[update] this is version %d, the newest is %d\n", VERSION, v);
    return;
  }
  if (!url.startsWith("https://") || md5.length() != 32) {
    out.printf("[update] version %d has no https address or no MD5: left alone\n", v);
    return;
  }
  out.printf("[update] fetching version %d\n", v);
  uint32_t t0 = millis();
  code = h.begin(c, url) ? h.GET() : -100;
  int size = h.getSize();
  bool ok = code == 200 && size > 0 && Update.begin(size) && Update.setMD5(md5.c_str());
  ok = ok && Update.writeStream(*h.getStreamPtr()) == (size_t)size && Update.end();
  h.end();
  if (!ok) {
    out.printf("[update] not taken: %s\n", code != 200 ? ("HTTP " + String(code)).c_str() : size <= 0 ? "no length given" : Update.errorString());
    Update.abort();
    return;
  }
  prefs.putInt("trying", v);
  out.printf("[update] %d bytes in %lu ms, all as they should be. Restarting into version %d.\n", size, millis() - t0, v);
  delay(300);
  ESP.restart();
}

// A program on trial is kept once it has reached the server (or there's none to reach).
static void trial() {
  if (!trying) return;
  if (linked || !server.length()) {
    esp_ota_mark_app_valid_cancel_rollback();  // the chip trusts it from here on
    out.printf("[update] version %d works: kept\n", VERSION);
  } else if (millis() > 300000) {
    prefs.putInt("bad", trying);
    prefs.remove("trying");
    out.printf("[update] version %d couldn't reach the server in 5 minutes: going back\n", VERSION);
    delay(300);
    esp_ota_mark_app_invalid_rollback_and_reboot();  // restarts into the old one; comes back only if it can't
    if (Update.canRollBack() && Update.rollBack()) ESP.restart();
    out.println("[update] the old program is gone: staying");
  } else {
    return;
  }
  prefs.remove("trying");
  trying = 0;
}

// ---------------------------------------------------------------- set-up from a phone

// A board in a house needs two things: that house's Wi-Fi, and where its slayarr server is. With
// no cable to it, it asks for them itself: it makes a Wi-Fi network of its own, railgun-XXXX (the
// last four of its id, open), and whoever joins it gets a page (setup_page.h; a phone opens it by
// itself, as it would a hotel's sign-in page, because every name asked for here answers with the
// board). The page picks the Wi-Fi from the ones the board sees, takes its password and the link
// slayarr's Settings > Railguns made (link.h), and is told how joining goes.
//
// The network is up when the board starts with no Wi-Fi it can join, until it has joined one
// and reached its server; and for 10 minutes when the server's owner asks for it (or `setup` is
// typed), to move the board to another Wi-Fi or server. It closes a minute after a set-up that
// worked. While it's up the board tries the Wi-Fi it knows once a minute, so a router that was
// only slow to start doesn't leave it waiting for someone. Once a minute and no more, and not
// while a phone is on the board's network: the chip has one radio, and while it hunts for a
// Wi-Fi it can't find, its own network stutters and a phone can't load the page (so the chip's
// own "keep trying" is off while this network is up, and back on once it has joined).
uint32_t setupUntil = 0;  // when a timed one closes (0: it's the kind that waits for Wi-Fi)
uint32_t doneAt = 0;      // a minute after it worked
uint32_t joinAt = 0;      // when the page's Wi-Fi was first tried
uint32_t againAt = 0;     // when the Wi-Fi it knows is tried again
bool setupSaved = false;  // the page changed something
bool newWifi = false, newLink = false;  // asked for by the page, taken up by the loop
Link pasted;
// A new link is only tried, and written down once it has worked (a board with none keeps what it's
// given at once): a link that never answers is dropped when the network closes. A new Wi-Fi is
// added to the ones it knows even if it can't be joined yet, so one for another house can be
// given from this one; a known one's password is replaced only once the new one has worked.
String trySsid, tryPass;
bool wifiTrial = false, linkTrial = false;
bool macTried = false;   // whether it has been tried as another device too (noAddress)
bool tryFailed = false;  // the page's Wi-Fi didn't join (said until Connect is pressed again)

static void keepLink() {
  prefs.putString("server", server);
  prefs.putString("key", key);
  prefs.putString("name", house);
}

static String apName() { return "railgun-" + boardId.substring(boardId.length() - 4); }
static bool past(uint32_t t) { return (int32_t)(millis() - t) >= 0; }

static void sendJson(JsonDocument& d) {
  String body;
  serializeJson(d, body);
  web->sendHeader("Cache-Control", "no-store");
  web->send(200, "application/json", body);
}

static void sendError(const String& why) {
  JsonDocument d;
  d["error"] = why;
  sendJson(d);
}

// The networks the board sees, strongest first, each name once. Looking takes a few seconds and
// is done in the background: the page asks again until the list is there.
static void pageScan() {
  int n = WiFi.scanComplete();
  JsonDocument d;
  if (n < 0) {
    if (n == WIFI_SCAN_FAILED) WiFi.scanNetworks(true);
    d["scanning"] = true;
    return sendJson(d);
  }
  JsonArray list = d["nets"].to<JsonArray>();
  std::vector<String> seen;
  for (int i = 0; i < n && seen.size() < 20; i++) {
    String ssid = WiFi.SSID(i);
    bool had = !ssid.length();
    for (auto& s : seen) had = had || s == ssid;
    if (had) continue;
    seen.push_back(ssid);
    JsonObject o = list.add<JsonObject>();
    o["ssid"] = ssid;
    o["rssi"] = WiFi.RSSI(i);
    o["open"] = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
  }
  WiFi.scanDelete();
  sendJson(d);
}

// What the board is set to (never the password or the key), and how joining is going.
static void pageState() {
  String saved = prefs.getString("ssid");
  String ssid = joinAt ? trySsid : WiFi.status() == WL_CONNECTED ? WiFi.SSID() : saved;  // the one Connect was pressed for, once it was
  JsonDocument d;
  d["ap"] = apName();
  d["v"] = VERSION;
  d["ssid"] = ssid;
  if (WiFi.status() == WL_CONNECTED) d["on"] = WiFi.SSID();  // the Wi-Fi it's on now (the old one, after a new one failed)
  d["name"] = house;
  String host = server;
  int at = host.indexOf("://");
  if (at >= 0) host = host.substring(at + 3);
  if (host.endsWith("/cast")) host.remove(host.length() - 5);
  d["host"] = host;
  d["has"]["wifi"] = saved.length() > 0;
  d["known"] = nets.size();
  d["has"]["link"] = server.length() > 0;
  bool joining = newWifi || wifiTrial || (joinAt && !past(joinAt + 25000) && WiFi.status() != WL_CONNECTED);
  d["wifi"] = joining ? "joining" : tryFailed ? "failed" : WiFi.status() == WL_CONNECTED ? "ok" : ssid.length() ? "failed" : "none";
  d["server"] = !server.length() && !newLink ? "none" : linked && !newLink ? "linked" : serverSaid.length() && !newLink ? serverSaid.c_str() : "calling it…";
  sendJson(d);
}

// Connect: a Wi-Fi, a link, or both. What's left empty stays as it was. It's written down here
// and taken up by the loop (setupTick), which knows when the call to the server isn't using it.
static void pageSave() {
  String ssid = web->arg("ssid"), pass = web->arg("pass"), link = web->arg("link");
  ssid.trim();
  link.trim();
  Link l;
  if (link.length()) {
    std::string why = readLink(std::string(link.c_str()), l);
    if (why.size()) return sendError(why.c_str());
  }
  if (!ssid.length() && nets.empty()) return sendError("Pick this house's Wi-Fi first.");
  if (!ssid.length() && !link.length()) return sendError("Nothing to change: pick a network or paste a link.");
  if (ssid.length() > 32 || pass.length() > 64) return sendError("That name or password is too long to be a Wi-Fi's.");
  if (link.length()) {
    pasted = l;
    newLink = true;
  }
  if (ssid.length()) {
    trySsid = ssid;
    tryPass = pass;
    newWifi = true;
  }
  tryFailed = false;
  setupSaved = true;
  doneAt = 0;
  out.printf("[setup] to try:%s%s\n", ssid.length() ? " a Wi-Fi" : "", link.length() ? " a link" : "");
  JsonDocument d;
  d["ok"] = true;
  sendJson(d);
}

static void openSetup(uint32_t forMs) {
  setupUntil = forMs ? millis() + forMs : 0;
  if (forMs && !setupUntil) setupUntil = 1;
  doneAt = 0;
  setupSaved = false;
  if (web) return;
  WiFi.mode(WIFI_AP_STA);
  if (WiFi.status() != WL_CONNECTED) {  // not hunting for a Wi-Fi under the page (setupTick tries it each minute)
    WiFi.setAutoReconnect(false);
    WiFi.disconnect();
  }
  apUp = WiFi.softAP(apName().c_str());
  delay(200);
  dns = new DNSServer();
  dns->start(53, "*", WiFi.softAPIP());
  web = new WebServer(80);
  web->on("/", []() {
    web->sendHeader("Cache-Control", "no-store");
    web->send_P(200, "text/html; charset=utf-8", SETUP_PAGE);
  });
  web->on("/scan", pageScan);
  web->on("/state", pageState);
  web->on("/save", HTTP_POST, pageSave);
  // Anything else is a phone asking "is this the internet?": sent to the page, it shows it.
  web->onNotFound([]() {
    web->sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/");
    web->send(302, "text/plain", "");
  });
  web->begin();
  againAt = millis() + 60000;
  out.printf("[setup] this board's own Wi-Fi is up: join \"%s\" and its page opens (http://%s)%s\n", apName().c_str(), WiFi.softAPIP().toString().c_str(),
             forMs ? ", for 10 minutes" : "");
}

static void closeSetup() {
  if (!web) return;
  if (linkTrial) {  // the pasted link never answered: the one it had
    while (calling == 1) delay(10);
    server = prefs.getString("server");
    key = prefs.getString("key");
    house = prefs.getString("name", "away");
    linkTrial = linked = false;
    retryAt = 0;
    out.println("[setup] the new link never answered: back to the old one");
  }
  wifiTrial = false;
  web->stop();
  dns->stop();
  delete web;
  delete dns;
  web = nullptr;
  dns = nullptr;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  if (WiFi.status() != WL_CONNECTED) rejoin();
  setupUntil = doneAt = 0;
  out.println("[setup] the board's own Wi-Fi is closed");
}

static void setupTick() {
  if (!web) return;
  dns->processNextRequest();
  web->handleClient();
  if (newLink && calling != 1) {  // not under a call that's reading the old ones
    linkTrial = prefs.getString("server").length() > 0;  // something to go back to
    server = pasted.server.c_str();
    key = pasted.key.c_str();
    if (pasted.house.size()) house = pasted.house.c_str();
    linked = false;
    retryAt = 0;
    serverSaid = "";
    newLink = false;
    if (!linkTrial) keepLink();
  }
  if (linkTrial && linked && !newLink) {  // the new server answered: it's this board's now
    linkTrial = false;
    keepLink();
    out.println("[setup] the new link works: kept");
  }
  if (newWifi) {
    newWifi = false;
    wifiUp = false;
    joinAt = millis() | 1;
    againAt = millis() + 60000;
    wifiTrial = true;
    macTried = false;
    addNet(nets, {trySsid.c_str(), tryPass.c_str()});
    saveNets();
    WiFi.setAutoReconnect(false);  // one try: a wrong password mustn't have the radio hunting under the page
    WiFi.disconnect();
    WiFi.setSleep(false);
    WiFi.begin(trySsid.c_str(), tryPass.c_str());
  } else if (wifiTrial && WiFi.status() == WL_CONNECTED && WiFi.SSID() == trySsid) {
    wifiTrial = false;
    joinedNet(nets, {trySsid.c_str(), tryPass.c_str()});
    saveNets();
    out.println("[setup] the new Wi-Fi works: kept");
  } else if (wifiTrial && !macTried && past(joinAt + 12000)) {
    macTried = true;
    if (noAddress()) WiFi.begin(trySsid.c_str(), tryPass.c_str());
  } else if (joinAt && !tryFailed && past(joinAt + 25000) && WiFi.status() != WL_CONNECTED) {
    tryFailed = true;
    out.printf("[setup] couldn't join %s\n", trySsid.c_str());
    wifiTrial = false;
    againAt = millis() + 60000;
    rejoin();  // back to one that's here
  }
  // The Wi-Fi it knows, tried again each minute while nobody is on the page's network.
  if (WiFi.status() != WL_CONNECTED && past(againAt) && !wifiTrial && !WiFi.softAPgetStationNum() && nets.size()) {
    againAt = millis() + 60000;
    rejoin();
  }
  bool works = WiFi.status() == WL_CONNECTED && linked;
  if (!works) doneAt = 0;
  else if (!doneAt && (setupSaved || !setupUntil)) doneAt = (millis() + 60000) | 1;
  if ((doneAt && past(doneAt)) || (setupUntil && past(setupUntil))) closeSetup();
}

// ---------------------------------------------------------------- the console

// AirPlay 2 pairing is SRP over a 3072-bit prime: two of these per side. If this is slow, pairing is.
static void bench() {
  mbedtls_mpi N, g, a, A;
  mbedtls_mpi_init(&N);
  mbedtls_mpi_init(&g);
  mbedtls_mpi_init(&a);
  mbedtls_mpi_init(&A);
  mbedtls_mpi_read_string(&N, 16, SRP_N_HEX);
  mbedtls_mpi_lset(&g, SRP_G);
  uint8_t secret[32];
  esp_fill_random(secret, sizeof secret);
  mbedtls_mpi_read_binary(&a, secret, sizeof secret);
  uint32_t t0 = millis();
  int rc = mbedtls_mpi_exp_mod(&A, &g, &a, &N, nullptr);
  out.printf("g^a mod N, 256-bit a: %lu ms (rc %d)\n", millis() - t0, rc);
  mbedtls_mpi_copy(&a, &N);  // the worst case: an exponent as long as the prime
  mbedtls_mpi_shift_r(&a, 1);
  t0 = millis();
  rc = mbedtls_mpi_exp_mod(&A, &g, &a, &N, nullptr);
  out.printf("g^a mod N, 3071-bit a: %lu ms (rc %d)\n", millis() - t0, rc);
  out.printf("free heap %u, free PSRAM %u\n", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram());
  mbedtls_mpi_free(&N);
  mbedtls_mpi_free(&g);
  mbedtls_mpi_free(&a);
  mbedtls_mpi_free(&A);
}

// The next word of s, or a "quoted one", taken off the front.
static String word(String& s) {
  s.trim();
  int end;
  String w;
  if (s.startsWith("\"") && (end = s.indexOf('"', 1)) > 0) {
    w = s.substring(1, end);
    s = s.substring(end + 1);
  } else {
    end = s.indexOf(' ');
    w = end < 0 ? s : s.substring(0, end);
    s = end < 0 ? "" : s.substring(end + 1);
  }
  s.trim();
  return w;
}

static void status() {
  out.printf("version %d, wifi %s, server %s, heap %u\n", VERSION, WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString().c_str() : "off",
             !server.length() ? "not set" : linked ? "linked" : "not answering", (unsigned)ESP.getFreeHeap());
  for (auto& c : casts) out.printf("%s: %s\n", c.first.c_str(), stateLine(*c.second).c_str());
}

// The one session the console's pause, seek and the rest mean: the only one, or the first.
static Player* mine() {
  return casts.empty() ? nullptr : casts.begin()->second.get();
}

static void run(String s) {
  String cmd = word(s);
  if (cmd == "wifi") {
    // wifi: the names it knows. wifi <name> <password>: add one and join it. wifi forget <name>
    String ssid = word(s);
    if (!ssid.length()) {
      for (auto& n : nets) out.println(n.ssid.c_str());
    } else if (ssid == "forget") {
      out.println(forgetNet(nets, word(s).c_str()) ? "Forgotten." : "It doesn't know that one.");
      saveNets();
    } else {
      Net n = {ssid.c_str(), (s.startsWith("\"") ? word(s) : s).c_str()};
      addNet(nets, n);
      saveNets();
      WiFi.mode(web ? WIFI_AP_STA : WIFI_STA);
      if (joinOne(n)) look(true);
    }
  } else if (cmd == "server") {
    // server <address of the cast server> <key>, or server off
    while (calling == 1) delay(10);  // not under a call that's using them
    server = word(s);
    if (server == "off") server = "";
    while (server.endsWith("/")) server.remove(server.length() - 1);
    key = word(s);
    prefs.putString("server", server);
    prefs.putString("key", key);
    linked = false;
    retryAt = 0;
    out.println(server.length() ? "Calling it." : "No server.");
  } else if (cmd == "name") {
    house = s.length() ? s : house;
    prefs.putString("name", house);
    out.printf("This house is \"%s\"\n", house.c_str());
  } else if (cmd == "tv") {
    prefs.putString("tv", s == "off" ? "" : s);
    look(true);
  } else if (cmd == "scan") {
    look(true);
  } else if (cmd == "cast") {
    // cast <number from scan | ip[:port]> <url> [content type]
    String who = word(s), url = word(s), type = word(s);
    IPAddress ip;
    uint16_t port = 8009;
    String name = who, uid = who;
    int n = who.toInt();
    if (who.indexOf('.') < 0 && n >= 1 && n <= (int)tvs.size() && tvs[n - 1].kind == "chromecast") {
      ip = tvs[n - 1].ip, port = tvs[n - 1].port, name = tvs[n - 1].name, uid = tvs[n - 1].uid;
    } else {
      int colon = who.indexOf(':');
      if (colon > 0) port = who.substring(colon + 1).toInt(), who = who.substring(0, colon);
      if (!ip.fromString(who)) {
        out.println("cast <number of a chromecast from scan | ip[:port]> <url> [content type]");
        return;
      }
    }
    if (!type.length()) type = url.indexOf(".m3u8") > 0 ? "application/x-mpegURL" : "video/mp4";
    out.printf("Casting to %s...\n", name.c_str());
    uint32_t t0 = millis();
    Cast& c = playerOn<Cast>(uid);
    c.play(ip, port, url, type, false, "esp32");
    out.printf("%lu ms: %s\n", millis() - t0, stateLine(c).c_str());
  } else if (cmd == "air") {
    // air <number of an AirPlay TV from scan | ip[:port]> <url> [seconds to start at]
    String who = word(s), url = word(s);
    IPAddress ip;
    uint16_t port = 7000;
    String name = who, uid = who;
    int n = who.toInt();
    if (who.indexOf('.') < 0 && n >= 1 && n <= (int)tvs.size() && tvs[n - 1].kind == "airplay") {
      ip = tvs[n - 1].ip, port = tvs[n - 1].port, name = tvs[n - 1].name, uid = tvs[n - 1].uid;
    } else {
      int colon = who.indexOf(':');
      if (colon > 0) port = who.substring(colon + 1).toInt(), who = who.substring(0, colon);
      if (!ip.fromString(who) || !url.length()) {
        out.println("air <number of an airplay TV from scan | ip[:port]> <url> [seconds to start at]");
        return;
      }
    }
    out.printf("AirPlaying to %s...\n", name.c_str());
    uint32_t t0 = millis();
    AirTv& c = playerOn<AirTv>(uid);
    c.play(ip, port, url, s.toFloat(), "esp32");
    out.printf("%lu ms: %s\n", millis() - t0, stateLine(c).c_str());
  } else if (cmd == "pause" || cmd == "play") {
    if (mine()) mine()->control(cmd);
  } else if (cmd == "seek") {
    if (mine()) mine()->control("seek", s.toFloat());
  } else if (cmd == "vol") {
    if (mine()) mine()->control("volume", s.toFloat());
  } else if (cmd == "stop") {
    if (mine()) mine()->stop();
  } else if (cmd == "status") {
    status();
  } else if (cmd == "log") {
    logging = !logging;
    for (auto& c : casts) c.second->log = logging ? &out : nullptr;
    out.printf("Cast messages %s\n", logging ? "shown" : "hidden");
  } else if (cmd == "update") {
    // update: look now (and try again a version that failed before). update <address>: where to look.
    if (s.length()) {
      updates = s == "off" ? "" : s;
      prefs.putString("updates", updates);
    }
    update(true);
  } else if (cmd == "setup") {  // the board's own Wi-Fi and set-up page, for 10 minutes (setup off: closed)
    if (s == "off") closeSetup();
    else openSetup(600000);
  } else if (cmd == "tcp") {  // tcp <ip> <port>: can the board reach it at all?
    IPAddress ip;
    ip.fromString(word(s));
    WiFiClient c;
    uint32_t t0 = millis();
    bool ok = c.connect(ip, s.toInt(), 8000);
    out.printf("%s in %lu ms\n", ok ? "connected" : "couldn't connect", millis() - t0);
    c.stop();
  } else if (cmd == "tls") {  // tls <host>: would the board trust it as a server? Sends nothing.
    String host = word(s);
    NetworkClientSecure c;
    c.useBuiltinCACertBundle();
    uint32_t t0 = millis();
    bool ok = c.connect(host.c_str(), 443, 8000);
    char why[120] = "";
    if (!ok) c.lastError(why, sizeof why);
    out.printf("%s in %lu ms%s%s\n", ok ? "trusted" : "not trusted", millis() - t0, why[0] ? ": " : "", why);
    c.stop();
  } else if (cmd == "pair") {
    // pair <number of an AirPlay TV from scan | ip[:port]>: pair with it and read its /info sealed.
    // Nothing plays and nothing shows on the TV.
    String who = word(s);
    IPAddress ip;
    uint16_t port = 7000;
    int n = who.toInt();
    if (who.indexOf('.') < 0 && n >= 1 && n <= (int)tvs.size() && tvs[n - 1].kind == "airplay") {
      ip = tvs[n - 1].ip, port = tvs[n - 1].port;
    } else {
      int colon = who.indexOf(':');
      if (colon > 0) port = who.substring(colon + 1).toInt(), who = who.substring(0, colon);
      if (!ip.fromString(who)) {
        out.println("pair <number of an airplay TV from scan | ip[:port]>");
        return;
      }
    }
    AirConn c;
    uint32_t t0 = millis();
    if (!c.open(ip, port, true)) {
      out.printf("couldn't pair: %s (%lu ms)\n", c.error.c_str(), millis() - t0);
      return;
    }
    out.printf("paired in %lu ms (%lu ms with connecting)\n", c.pairMs, millis() - t0);
    t0 = millis();
    int code = c.request("GET", "/info");
    out.printf("sealed GET /info: HTTP %d, %u bytes, %lu ms%s\n", code, (unsigned)c.answer.size(), millis() - t0, code ? "" : (" (" + c.error + ")").c_str());
    c.close();
  } else if (cmd == "bench") {
    bench();
  } else if (cmd.length()) {
    out.println(
        "wifi <name> <password>   join a network (kept across restarts; \"quote\" a name with spaces)\n"
        "server <address> <key>   the slayarr cast server to take orders from (server off: none)\n"
        "name <text>              what this house is called in slayarr's list of TVs\n"
        "scan                     the Chromecasts and AirPlay TVs on the Wi-Fi\n"
        "tv <ip[:port]> <name>    a Chromecast the scan can't find, by its address (tv off: none)\n"
        "cast <n|ip[:port]> <url> [type]   play a URL on a Chromecast\n"
        "air <n|ip[:port]> <url> [start]   play a URL (HLS) on an AirPlay TV, from that many seconds\n"
        "pause, play, seek <s>, vol <0-1>, stop, status\n"
        "log                      show every Cast message in and out\n"
        "pair <n|ip[:port]>       pair with an AirPlay TV and read its /info (nothing shows on it)\n"
        "update                   fetch a newer program now, if there is one (it looks every 6 hours)\n"
        "update <https address>   where to look for one: its firmware.json (update off: never)\n"
        "setup                    open the board's own Wi-Fi and set-up page for 10 minutes (setup off)\n"
        "tcp <ip> <port>          can the board reach it at all?\n"
        "tls <host>               would the board trust it as a server? (sends nothing)\n"
        "bench                    time the maths AirPlay pairing needs\n"
        "");
  }
}

void setup() {
  Serial0.begin(115200);
  Serial.setTxBufferSize(8192);  // room for a long Cast message in the log
  Serial.setTxTimeoutMs(0);
  Serial.begin();
  delay(1500);
  char id[20];
#if CONFIG_IDF_TARGET_ESP32S3  // back to front, as the boards already out are known to their servers
  snprintf(id, sizeof id, "esp%012llx", (unsigned long long)ESP.getEfuseMac());
#else  // ends in what's different from one board to the next, and so does its network's name (apName)
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  snprintf(id, sizeof id, "esp%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
#endif
  boardId = id;
  out.printf("\nesp32-cast-sender %s, version %d, " CONFIG_IDF_TARGET ". %u MB flash, %u MB PSRAM. Type help.\n", id, VERSION, (unsigned)(ESP.getFlashChipSize() >> 20),
             (unsigned)(ESP.getPsramSize() >> 20));
  prefs.begin("sender");
  server = prefs.getString("server");
  key = prefs.getString("key");
  house = prefs.getString("name", "away");
  updates = prefs.getString("updates", UPDATES);
  loadNets();
  trying = prefs.getInt("trying");
  if (trying && trying != VERSION) {  // it was fetched and never started: this is still the old one
    prefs.putInt("bad", trying);
    prefs.remove("trying");
    trying = 0;
  }
  if (trying) out.printf("Version %d is new: on trial until it reaches the server.\n", VERSION);
  else esp_ota_mark_app_valid_cancel_rollback();  // not on trial: nothing for the chip to wait for
  // The server is checked as a browser would: its certificate has to be for its name and signed
  // by one of the authorities in the bundle the core carries. (The TVs' own certificates vouch
  // for nothing, and aren't checked: cast.cpp.)
  secure.useBuiltinCACertBundle();
  secure.setHandshakeTimeout(NEW_CALL / 1000 + 1);  // the core's own is 120 s: a server that won't finish one is tried again
  WiFi.onEvent(heard, ARDUINO_EVENT_WIFI_STA_CONNECTED);
  WiFi.onEvent(heard, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.mode(WIFI_STA);
  if (prefs.getBool("mac2")) wearMac(true);
#if SOC_WIFI_HE_SUPPORT
  // Wi-Fi 6 off, on a chip that has it: these messages are tiny and gain nothing from it. Of 14 starts
  // each way on one house's Wi-Fi (2026-12-29), 3 with it lost most tries to reach the router, none
  // without. That's a hint, not proof, and both ways dropped a try now and then.
  esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);
#endif
  if (joinWifi()) look(false);
  else openSetup(0);  // no Wi-Fi to join: ask for one (and keep trying the one it knows)
  xTaskCreate(caller, "caller", 12288, nullptr, 1, nullptr);
}

void loop() {
  for (Stream* in : {(Stream*)&Serial, (Stream*)&Serial0}) {
    while (in->available()) {
      char c = in->read();
      if (c == '\n' || c == '\r') {
        if (line.length()) run(line);
        line = "";
      } else {
        line += c;
      }
    }
  }
  for (auto it = casts.begin(); it != casts.end();) {
    Player& c = *it->second;
    c.loop();
    String now = c.state == "error" ? c.error : c.state;
    if (said[it->first] != now) {  // say when a TV changes its mind
      said[it->first] = now;
      out.printf("[tv] %s\n", stateLine(c).c_str());
    }
    // Done with it and told the server so: let go of the memory its connection took.
    if (!c.connected() && c.state == "idle" && !did) {
      said.erase(it->first);
      it = casts.erase(it);
    } else {
      ++it;
    }
  }
  // Looking takes 6 s with nothing else done, so: seldom, never with an answer owed to the server,
  // and the server asks for a look when someone opens its list of TVs.
  setupTick();
  if (WiFi.status() == WL_CONNECTED && !wifiUp) {  // joined after the start (the set-up page, or a router that was slow)
    wifiUp = true;
    WiFi.setAutoReconnect(true);  // from here the chip keeps it up by itself again
    out.printf("[wifi] joined %s, %s\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
    MDNS.begin("esp32-sender");
    lookedAt = millis() - 300001;  // and look for its TVs now
  }
  if (WiFi.status() == WL_CONNECTED) againAt = millis() + 60000;
  else if (!web && nets.size() > 1 && past(againAt)) {  // gone for a minute: maybe another it knows is here
    againAt = millis() + 60000;
    rejoin();
  }
  if (WiFi.status() == WL_CONNECTED && !active() && !did && millis() - lookedAt > 300000) look(false);
  call();
  watchCall();
  trial();
  if (lookNow && !active() && !did && calling != 2 && WiFi.status() == WL_CONNECTED) {
    lookNow = false;
    update(true);
  }
  if (restartNow && !did && calling != 2) {  // the server has been told the order arrived (did is 0 again)
    out.println("Restarting, as the server asked.");
    delay(300);
    ESP.restart();
  }
  // Fetching takes the board away from everything else for half a minute: only with no TV on,
  // nothing owed to the server, and the server just heard from (so the trial is a fair one).
  if (linked && !trying && !active() && !did && calling != 2 && (int32_t)(millis() - askAt) >= 0) update(false);
  delay(5);
}
