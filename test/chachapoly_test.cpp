// Built on a Mac by test/chachapoly_test.py: seals what it's given, as hex, for hap.py to compare.
// usage: chachapoly_test KEY NONCE AAD PLAINTEXT   (hex; "-" for empty) -> sealed hex, then "ok" if it opens again
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include "../src/chachapoly.h"

static std::vector<uint8_t> unhex(const char* s) {
  std::vector<uint8_t> out;
  if (!strcmp(s, "-")) return out;
  for (size_t i = 0; s[i] && s[i + 1]; i += 2) {
    unsigned v;
    sscanf(s + i, "%2x", &v);
    out.push_back(v);
  }
  return out;
}

int main(int argc, char** argv) {
  if (argc != 5) return 2;
  auto key = unhex(argv[1]), nonce = unhex(argv[2]), aad = unhex(argv[3]), pt = unhex(argv[4]);
  std::vector<uint8_t> out(pt.size() + 16), back(pt.size() + 1);
  cp_seal(key.data(), nonce.data(), aad.data(), aad.size(), pt.data(), pt.size(), out.data());
  for (uint8_t b : out) printf("%02x", b);
  bool ok = cp_open(key.data(), nonce.data(), aad.data(), aad.size(), out.data(), pt.size(), back.data()) && !memcmp(back.data(), pt.data(), pt.size());
  out[out.size() / 2] ^= 1;  // and one changed bit is refused
  bool refused = !cp_open(key.data(), nonce.data(), aad.data(), aad.size(), out.data(), pt.size(), back.data());
  printf(" %s\n", ok && refused ? "ok" : "BAD");
  return 0;
}
