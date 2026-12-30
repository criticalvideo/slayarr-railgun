#include "chachapoly.h"

#include <string.h>

static inline uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
static inline void put32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static inline uint32_t rotl(uint32_t v, int n) { return v << n | v >> (32 - n); }

static void block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64]) {
  uint32_t s[16] = {0x61707865, 0x3320646E, 0x79622D32, 0x6B206574}, x[16];
  for (int i = 0; i < 8; i++) s[4 + i] = le32(key + 4 * i);
  s[12] = counter;
  for (int i = 0; i < 3; i++) s[13 + i] = le32(nonce + 4 * i);
  memcpy(x, s, sizeof x);
#define QR(a, b, c, d) \
  x[a] += x[b]; x[d] = rotl(x[d] ^ x[a], 16); x[c] += x[d]; x[b] = rotl(x[b] ^ x[c], 12); \
  x[a] += x[b]; x[d] = rotl(x[d] ^ x[a], 8);  x[c] += x[d]; x[b] = rotl(x[b] ^ x[c], 7);
  for (int i = 0; i < 10; i++) {
    QR(0, 4, 8, 12) QR(1, 5, 9, 13) QR(2, 6, 10, 14) QR(3, 7, 11, 15)
    QR(0, 5, 10, 15) QR(1, 6, 11, 12) QR(2, 7, 8, 13) QR(3, 4, 9, 14)
  }
#undef QR
  for (int i = 0; i < 16; i++) put32(out + 4 * i, x[i] + s[i]);
}

static void chacha20(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], const uint8_t* in, size_t n, uint8_t* out) {
  uint8_t ks[64];
  for (size_t i = 0; i < n; i += 64) {
    block(key, counter + i / 64, nonce, ks);
    for (size_t j = 0; j < 64 && i + j < n; j++) out[i + j] = in[i + j] ^ ks[j];
  }
}

// Poly1305 in five 26-bit limbs (the usual 32-bit way). Every block here is a full 16 bytes: the
// seal pads what it signs, so there's no short last block to handle.
struct Poly {
  uint32_t r[5], h[5] = {0, 0, 0, 0, 0}, pad[4];
  explicit Poly(const uint8_t key[32]) {
    r[0] = le32(key) & 0x3ffffff;
    r[1] = (le32(key + 3) >> 2) & 0x3ffff03;
    r[2] = (le32(key + 6) >> 4) & 0x3ffc0ff;
    r[3] = (le32(key + 9) >> 6) & 0x3f03fff;
    r[4] = (le32(key + 12) >> 8) & 0x00fffff;
    for (int i = 0; i < 4; i++) pad[i] = le32(key + 16 + 4 * i);
  }
  void blocks(const uint8_t* m, size_t n) {  // n a multiple of 16
    const uint32_t s1 = r[1] * 5, s2 = r[2] * 5, s3 = r[3] * 5, s4 = r[4] * 5;
    uint32_t h0 = h[0], h1 = h[1], h2 = h[2], h3 = h[3], h4 = h[4];
    for (; n >= 16; m += 16, n -= 16) {
      h0 += le32(m) & 0x3ffffff;
      h1 += (le32(m + 3) >> 2) & 0x3ffffff;
      h2 += (le32(m + 6) >> 4) & 0x3ffffff;
      h3 += (le32(m + 9) >> 6) & 0x3ffffff;
      h4 += (le32(m + 12) >> 8) | (1u << 24);
      uint64_t d0 = (uint64_t)h0 * r[0] + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
      uint64_t d1 = (uint64_t)h0 * r[1] + (uint64_t)h1 * r[0] + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
      uint64_t d2 = (uint64_t)h0 * r[2] + (uint64_t)h1 * r[1] + (uint64_t)h2 * r[0] + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
      uint64_t d3 = (uint64_t)h0 * r[3] + (uint64_t)h1 * r[2] + (uint64_t)h2 * r[1] + (uint64_t)h3 * r[0] + (uint64_t)h4 * s4;
      uint64_t d4 = (uint64_t)h0 * r[4] + (uint64_t)h1 * r[3] + (uint64_t)h2 * r[2] + (uint64_t)h3 * r[1] + (uint64_t)h4 * r[0];
      uint32_t c = d0 >> 26; h0 = d0 & 0x3ffffff;
      d1 += c; c = d1 >> 26; h1 = d1 & 0x3ffffff;
      d2 += c; c = d2 >> 26; h2 = d2 & 0x3ffffff;
      d3 += c; c = d3 >> 26; h3 = d3 & 0x3ffffff;
      d4 += c; c = d4 >> 26; h4 = d4 & 0x3ffffff;
      h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffff;
      h1 += c;
    }
    h[0] = h0; h[1] = h1; h[2] = h2; h[3] = h3; h[4] = h4;
  }
  void finish(uint8_t tag[16]) {
    uint32_t h0 = h[0], h1 = h[1], h2 = h[2], h3 = h[3], h4 = h[4], c;
    c = h1 >> 26; h1 &= 0x3ffffff; h2 += c;
    c = h2 >> 26; h2 &= 0x3ffffff; h3 += c;
    c = h3 >> 26; h3 &= 0x3ffffff; h4 += c;
    c = h4 >> 26; h4 &= 0x3ffffff; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
    uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffff;  // h - p, kept if it didn't go negative
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffff;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffff;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffff;
    uint32_t g4 = h4 + c - (1u << 26);
    uint32_t mask = (g4 >> 31) - 1;
    h0 = (h0 & ~mask) | (g0 & mask); h1 = (h1 & ~mask) | (g1 & mask); h2 = (h2 & ~mask) | (g2 & mask);
    h3 = (h3 & ~mask) | (g3 & mask); h4 = (h4 & ~mask) | (g4 & mask);
    h0 = h0 | (h1 << 26); h1 = (h1 >> 6) | (h2 << 20); h2 = (h2 >> 12) | (h3 << 14); h3 = (h3 >> 18) | (h4 << 8);
    uint64_t f = (uint64_t)h0 + pad[0]; put32(tag, (uint32_t)f);
    f = (uint64_t)h1 + pad[1] + (f >> 32); put32(tag + 4, (uint32_t)f);
    f = (uint64_t)h2 + pad[2] + (f >> 32); put32(tag + 8, (uint32_t)f);
    f = (uint64_t)h3 + pad[3] + (f >> 32); put32(tag + 12, (uint32_t)f);
  }
};

// The tag over: aad, zeros to 16, the sealed text, zeros to 16, both lengths as 8 bytes each.
static void tagOf(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aadLen, const uint8_t* ct, size_t n, uint8_t tag[16]) {
  uint8_t otk[64], last[16];
  block(key, 0, nonce, otk);
  Poly p(otk);
  auto padded = [&](const uint8_t* m, size_t len) {
    p.blocks(m, len & ~size_t(15));
    if (len & 15) {
      memset(last, 0, 16);
      memcpy(last, m + (len & ~size_t(15)), len & 15);
      p.blocks(last, 16);
    }
  };
  padded(aad, aadLen);
  padded(ct, n);
  memset(last, 0, 16);
  put32(last, (uint32_t)aadLen);
  put32(last + 8, (uint32_t)n);
  p.blocks(last, 16);
  p.finish(tag);
}

void cp_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aadLen, const uint8_t* in, size_t n, uint8_t* out) {
  chacha20(key, 1, nonce, in, n, out);
  tagOf(key, nonce, aad, aadLen, out, n, out + n);
}

bool cp_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aadLen, const uint8_t* in, size_t n, uint8_t* out) {
  uint8_t tag[16], diff = 0;
  tagOf(key, nonce, aad, aadLen, in, n, tag);
  for (int i = 0; i < 16; i++) diff |= tag[i] ^ in[n + i];
  if (diff) return false;
  chacha20(key, 1, nonce, in, n, out);
  return true;
}
