#include "bplist.h"

#include <string.h>

static const Plist NOTHING;

Plist& Plist::set(const std::string& key, const Plist& v) {
  kind = DICT;
  for (auto& k : keys)
    if (k.first == key) {
      k.second = v;
      return *this;
    }
  keys.push_back({key, v});
  return *this;
}
Plist& Plist::add(const Plist& v) {
  kind = ARRAY;
  items.push_back(v);
  return *this;
}
const Plist& Plist::operator[](const char* key) const {
  for (auto& k : keys)
    if (k.first == key) return k.second;
  return NOTHING;
}
const Plist& Plist::operator[](int n) const { return n >= 0 && n < (int)items.size() ? items[n] : NOTHING; }

// ---------------------------------------------------------------- writing

static void be(std::string& o, uint64_t v, int bytes) {
  for (int i = bytes - 1; i >= 0; i--) o += char(v >> (8 * i));
}
static int bytesFor(uint64_t v) { return v < 0x100 ? 1 : v < 0x10000 ? 2 : v < 0x100000000ULL ? 4 : 8; }

static void integer(std::string& o, int64_t v) {
  int n = v < 0 ? 8 : bytesFor((uint64_t)v);
  o += char(0x10 | (n == 1 ? 0 : n == 2 ? 1 : n == 4 ? 2 : 3));
  be(o, (uint64_t)v, n);
}
// A type byte with its count: counts of 15 and up follow as an integer.
static void marker(std::string& o, uint8_t type, size_t count) {
  if (count < 15) {
    o += char(type | count);
  } else {
    o += char(type | 15);
    integer(o, count);
  }
}

struct Flat {
  const Plist* p;         // null: a dict's key
  std::string key;
  std::vector<int> refs;  // an array's items, or a dict's keys then its values
};

static int flatten(const Plist& p, std::vector<Flat>& all) {
  int id = all.size();
  all.push_back({&p, "", {}});
  std::vector<int> refs;
  if (p.kind == Plist::ARRAY) {
    for (auto& x : p.items) refs.push_back(flatten(x, all));
  } else if (p.kind == Plist::DICT) {
    for (auto& k : p.keys) {
      refs.push_back(all.size());
      all.push_back({nullptr, k.first, {}});
    }
    for (auto& k : p.keys) refs.push_back(flatten(k.second, all));
  }
  all[id].refs = refs;
  return id;
}

static void text(std::string& o, const std::string& s) {
  bool ascii = true;
  for (unsigned char c : s) ascii = ascii && c < 0x80;
  if (ascii) {
    marker(o, 0x50, s.size());
    o += s;
    return;
  }
  std::string u;  // UTF-16, big-endian
  for (size_t i = 0; i < s.size();) {
    unsigned char c = s[i];
    uint32_t cp;
    int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    cp = n == 1 ? c : c & (0xFF >> (n + 1));
    for (int k = 1; k < n && i + k < s.size(); k++) cp = cp << 6 | (s[i + k] & 0x3F);
    i += n;
    if (cp >= 0x10000) {
      cp -= 0x10000;
      be(u, 0xD800 | cp >> 10, 2);
      be(u, 0xDC00 | (cp & 0x3FF), 2);
    } else {
      be(u, cp, 2);
    }
  }
  marker(o, 0x60, u.size() / 2);
  o += u;
}

std::string bplist_write(const Plist& top) {
  std::vector<Flat> all;
  flatten(top, all);
  int ref = all.size() < 0x100 ? 1 : 2;
  std::string o = "bplist00";
  std::vector<uint64_t> at;
  for (auto& f : all) {
    at.push_back(o.size());
    if (!f.p) {
      text(o, f.key);
      continue;
    }
    const Plist& p = *f.p;
    switch (p.kind) {
      case Plist::NONE: o += char(0x00); break;
      case Plist::BOOL: o += char(p.b ? 0x09 : 0x08); break;
      case Plist::INT: integer(o, p.i); break;
      case Plist::REAL: {
        uint64_t bits;
        memcpy(&bits, &p.d, 8);
        o += char(0x23);
        be(o, bits, 8);
        break;
      }
      case Plist::STRING: text(o, p.s); break;
      case Plist::DATA: marker(o, 0x40, p.s.size()); o += p.s; break;
      case Plist::ARRAY: marker(o, 0xA0, f.refs.size()); for (int r : f.refs) be(o, r, ref); break;
      case Plist::DICT: marker(o, 0xD0, f.refs.size() / 2); for (int r : f.refs) be(o, r, ref); break;
    }
  }
  uint64_t table = o.size();
  int off = bytesFor(table);
  for (uint64_t a : at) be(o, a, off);
  o.append(6, '\0');
  o += char(off);
  o += char(ref);
  be(o, all.size(), 8);
  be(o, 0, 8);
  be(o, table, 8);
  return o;
}

// ---------------------------------------------------------------- reading

struct Reader {
  const std::string& b;
  uint64_t count = 0, table = 0;
  int off = 0, ref = 0;
  explicit Reader(const std::string& bytes) : b(bytes) {}
  bool ok(uint64_t at, uint64_t n) const { return at <= b.size() && n <= b.size() - at; }
  uint64_t be(uint64_t at, int n) const {
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v = v << 8 | (uint8_t)b[at + i];
    return v;
  }
  // The count after a type byte at `at`: the low 4 bits, or an integer that follows. Moves `at` past it.
  bool counted(uint64_t& at, uint64_t& n) const {
    n = (uint8_t)b[at] & 15;
    at++;
    if (n < 15) return true;
    if (!ok(at, 1) || ((uint8_t)b[at] & 0xF0) != 0x10) return false;
    int len = 1 << ((uint8_t)b[at] & 15);
    if (len > 8 || !ok(at + 1, len)) return false;
    n = be(at + 1, len);
    at += 1 + len;
    return true;
  }
  bool object(uint64_t id, Plist& out, int depth) const {
    if (id >= count || depth > 24) return false;
    uint64_t at = be(table + id * off, off), n;
    if (!ok(at, 1)) return false;
    uint8_t m = b[at], type = m & 0xF0;
    out = Plist();
    if (m == 0x00) return true;
    if (m == 0x08 || m == 0x09) { out = Plist(m == 0x09); return true; }
    if (type == 0x10) {
      int len = 1 << (m & 15);
      if (len > 16 || !ok(at + 1, len)) return false;
      out = Plist((int64_t)be(at + 1 + (len > 8 ? len - 8 : 0), len > 8 ? 8 : len));
      return true;
    }
    if (type == 0x20 || m == 0x33) {  // a real, or a date (seconds, as a real)
      int len = m == 0x33 ? 8 : 1 << (m & 15);
      if ((len != 4 && len != 8) || !ok(at + 1, len)) return false;
      uint64_t bits = be(at + 1, len);
      double d;
      if (len == 8) memcpy(&d, &bits, 8);
      else { uint32_t b32 = bits; float f; memcpy(&f, &b32, 4); d = f; }
      out = Plist(d);
      return true;
    }
    if (type == 0x80) {  // a UID: read as a number
      int len = (m & 15) + 1;
      if (!ok(at + 1, len)) return false;
      out = Plist((int64_t)be(at + 1, len));
      return true;
    }
    if (!counted(at, n)) return false;
    if (type == 0x40 || type == 0x50) {
      if (!ok(at, n)) return false;
      out = type == 0x40 ? Plist::data(b.substr(at, n)) : Plist(b.substr(at, n));
      return true;
    }
    if (type == 0x60) {  // UTF-16 to UTF-8
      if (n > b.size() || !ok(at, n * 2)) return false;
      std::string s;
      for (uint64_t i = 0; i < n; i++) {
        uint32_t cp = be(at + 2 * i, 2);
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < n) cp = 0x10000 + ((cp - 0xD800) << 10) + (be(at + 2 * ++i, 2) - 0xDC00);
        if (cp < 0x80) s += char(cp);
        else if (cp < 0x800) { s += char(0xC0 | cp >> 6); s += char(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { s += char(0xE0 | cp >> 12); s += char(0x80 | ((cp >> 6) & 0x3F)); s += char(0x80 | (cp & 0x3F)); }
        else { s += char(0xF0 | cp >> 18); s += char(0x80 | ((cp >> 12) & 0x3F)); s += char(0x80 | ((cp >> 6) & 0x3F)); s += char(0x80 | (cp & 0x3F)); }
      }
      out = Plist(s);
      return true;
    }
    if (type == 0xA0 || type == 0xC0) {
      if (n > b.size() || !ok(at, n * ref)) return false;
      out = Plist::array();
      for (uint64_t i = 0; i < n; i++) {
        Plist x;
        if (!object(be(at + i * ref, ref), x, depth + 1)) return false;
        out.items.push_back(x);
      }
      return true;
    }
    if (type == 0xD0) {
      if (n > b.size() || !ok(at, 2 * n * ref)) return false;
      out = Plist::dict();
      for (uint64_t i = 0; i < n; i++) {
        Plist k, v;
        if (!object(be(at + i * ref, ref), k, depth + 1) || !object(be(at + (n + i) * ref, ref), v, depth + 1)) return false;
        out.keys.push_back({k.s, v});
      }
      return true;
    }
    return false;
  }
};

bool bplist_read(const std::string& bytes, Plist& out) {
  out = Plist();
  if (bytes.size() < 40 || bytes.compare(0, 6, "bplist") != 0) return false;
  Reader r(bytes);
  uint64_t t = bytes.size() - 32;
  r.off = (uint8_t)bytes[t + 6];
  r.ref = (uint8_t)bytes[t + 7];
  r.count = r.be(t + 8, 8);
  uint64_t top = r.be(t + 16, 8);
  r.table = r.be(t + 24, 8);
  if (r.off < 1 || r.off > 8 || r.ref < 1 || r.ref > 8 || r.count > bytes.size() || !r.ok(r.table, r.count * r.off)) return false;
  return r.object(top, out, 0);
}
