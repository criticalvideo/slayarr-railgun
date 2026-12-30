#include "link.h"

static const char* NOT_ONE = "That isn't a railgun's link. In slayarr: Settings > Railguns > Add a railgun, then Copy the link.";

static int hexOf(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// %41 -> A. A % that isn't followed by two hex digits stays as it is.
static std::string unescape(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%' && i + 2 < s.size() && hexOf(s[i + 1]) >= 0 && hexOf(s[i + 2]) >= 0) {
      out += (char)(hexOf(s[i + 1]) * 16 + hexOf(s[i + 2]));
      i += 2;
    } else {
      out += s[i];
    }
  }
  return out;
}

std::string readLink(const std::string& text, Link& out) {
  size_t a = text.find_first_not_of(" \t\r\n"), z = text.find_last_not_of(" \t\r\n");
  if (a == std::string::npos) return NOT_ONE;
  std::string s = text.substr(a, z - a + 1);
  bool https = s.compare(0, 8, "https://") == 0, http = s.compare(0, 7, "http://") == 0;
  size_t hash = s.find('#');
  if ((!https && !http) || hash == std::string::npos) return NOT_ONE;
  size_t host = https ? 8 : 7, slash = s.find('/', host);
  size_t end = slash == std::string::npos || slash > hash ? hash : slash;
  std::string origin = s.substr(0, end);
  if (end <= host || origin.find_first_of(" \t\"<>@") != std::string::npos) return NOT_ONE;
  Link got;
  got.server = origin + "/cast";
  // After the #: name=value pairs with & between, each escaped as a browser escapes them.
  size_t i = hash + 1;
  while (i <= s.size()) {
    size_t amp = s.find('&', i);
    if (amp == std::string::npos) amp = s.size();
    std::string pair = s.substr(i, amp - i);
    size_t eq = pair.find('=');
    if (eq != std::string::npos) {
      std::string name = pair.substr(0, eq), value = unescape(pair.substr(eq + 1));
      if (name == "railgun") got.key = value;
      if (name == "house") got.house = value;
    }
    i = amp + 1;
  }
  if (got.key.size() < 8 || got.key.size() > 200) return NOT_ONE;
  for (unsigned char c : got.key)
    if (c <= ' ' || c >= 127) return NOT_ONE;  // a key is plain letters, digits and marks
  // The name: no control characters, at most 40 bytes, never cut inside a letter (UTF-8).
  std::string house;
  for (unsigned char c : got.house)
    if (c >= ' ' && c != 127) house += (char)c;
  size_t cut = house.size() > 40 ? 40 : house.size();
  while (cut > 0 && cut < house.size() && ((unsigned char)house[cut] & 0xC0) == 0x80) cut--;
  size_t b = house.substr(0, cut).find_first_not_of(' '), e = house.substr(0, cut).find_last_not_of(' ');
  got.house = b == std::string::npos ? "" : house.substr(b, e - b + 1);
  out = got;
  return "";
}
