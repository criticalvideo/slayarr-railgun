// Apple's binary property list ("bplist00"), the format every AirPlay message body is in: enough
// of it to write what a sender says and read what a TV answers. Nothing here needs the board:
// test/bplist_test.py builds it on a Mac and checks it against Python's plistlib.
#pragma once
#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

struct Plist {
  enum Kind { NONE, BOOL, INT, REAL, STRING, DATA, ARRAY, DICT } kind = NONE;
  bool b = false;
  int64_t i = 0;
  double d = 0;
  std::string s;                                    // a STRING's text (UTF-8) or a DATA's bytes
  std::vector<Plist> items;                         // an ARRAY's
  std::vector<std::pair<std::string, Plist>> keys;  // a DICT's, in the order set

  Plist() {}
  Plist(bool v) : kind(BOOL), b(v) {}
  Plist(int v) : kind(INT), i(v) {}
  Plist(int64_t v) : kind(INT), i(v) {}
  Plist(double v) : kind(REAL), d(v) {}
  Plist(const char* v) : kind(STRING), s(v) {}
  Plist(const std::string& v) : kind(STRING), s(v) {}
  static Plist data(const std::string& bytes) { Plist p; p.kind = DATA; p.s = bytes; return p; }
  static Plist dict() { Plist p; p.kind = DICT; return p; }
  static Plist array() { Plist p; p.kind = ARRAY; return p; }

  Plist& set(const std::string& key, const Plist& v);  // a DICT's key; returns this
  Plist& add(const Plist& v);                           // an ARRAY's next; returns this
  const Plist& operator[](const char* key) const;       // a DICT's value, or a NONE one
  const Plist& operator[](int n) const;                 // an ARRAY's
  bool has(const char* key) const { return (*this)[key].kind != NONE; }
  double num(double otherwise = 0) const { return kind == INT ? (double)i : kind == REAL ? d : kind == BOOL ? (b ? 1 : 0) : otherwise; }
};

std::string bplist_write(const Plist& top);
bool bplist_read(const std::string& bytes, Plist& out);
