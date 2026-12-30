#include "hap.h"

#include <Arduino.h>
#include <mbedtls/md.h>
#include <mbedtls/sha512.h>

#include "srp_group.h"

static const size_t N_LEN = 384;

Bytes sha512(std::initializer_list<Bytes> parts) {
  mbedtls_sha512_context c;
  mbedtls_sha512_init(&c);
  mbedtls_sha512_starts(&c, 0);
  for (auto& p : parts) mbedtls_sha512_update(&c, (const uint8_t*)p.data(), p.size());
  Bytes out(64, '\0');
  mbedtls_sha512_finish(&c, (uint8_t*)&out[0]);
  mbedtls_sha512_free(&c);
  return out;
}

static Bytes hmac(const Bytes& key, const Bytes& msg) {
  Bytes out(64, '\0');
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA512), (const uint8_t*)key.data(), key.size(), (const uint8_t*)msg.data(), msg.size(), (uint8_t*)&out[0]);
  return out;
}

Bytes hkdf(const Bytes& ikm, const char* salt, const char* info, size_t length) {
  Bytes prk = hmac(salt, ikm), out, t;
  for (uint8_t i = 1; out.size() < length; i++) {
    t = hmac(prk, t + info + char(i));
    out += t;
  }
  return out.substr(0, length);
}

void tlv(Bytes& out, uint8_t type, const Bytes& value) {
  if (value.empty()) out += Bytes{char(type), 0};
  for (size_t i = 0; i < value.size(); i += 255) {
    size_t n = min(value.size() - i, (size_t)255);
    out += char(type);
    out += char(n);
    out.append(value, i, n);
  }
}

std::map<uint8_t, Bytes> untlv(const Bytes& d) {
  std::map<uint8_t, Bytes> out;
  int last = -1;
  for (size_t i = 0; i + 2 <= d.size();) {
    uint8_t t = d[i], n = d[i + 1];
    Bytes v = d.substr(i + 2, n);
    if (t == last) out[t] += v; else out[t] = v;
    last = t;
    i += 2 + n;
  }
  return out;
}

// A number as its shortest big-endian bytes (one zero byte for zero), as hap.py's _b.
static Bytes shortest(const mbedtls_mpi& n) {
  Bytes out(max((size_t)1, mbedtls_mpi_size(&n)), '\0');
  mbedtls_mpi_write_binary(&n, (uint8_t*)&out[0], out.size());
  return out;
}
static Bytes padded(const mbedtls_mpi& n) {
  Bytes out(N_LEN, '\0');
  mbedtls_mpi_write_binary(&n, (uint8_t*)&out[0], N_LEN);
  return out;
}
static void read(mbedtls_mpi& n, const Bytes& b) { mbedtls_mpi_read_binary(&n, (const uint8_t*)b.data(), b.size()); }

Srp::Srp() {
  mbedtls_mpi_init(&N);
  mbedtls_mpi_init(&g);
  mbedtls_mpi_init(&a);
  mbedtls_mpi_init(&A);
  mbedtls_mpi_read_string(&N, 16, SRP_N_HEX);
  mbedtls_mpi_lset(&g, SRP_G);
  uint8_t secret[32];
  esp_fill_random(secret, sizeof secret);
  mbedtls_mpi_read_binary(&a, secret, sizeof secret);
  mbedtls_mpi_exp_mod(&A, &g, &a, &N, nullptr);
}

Srp::~Srp() {
  mbedtls_mpi_free(&N);
  mbedtls_mpi_free(&g);
  mbedtls_mpi_free(&a);
  mbedtls_mpi_free(&A);
}

Bytes Srp::pub() { return padded(A); }

Bytes Srp::process(const Bytes& salt, const Bytes& serverPublic) {
  mbedtls_mpi B, k, u, x, t, e, S;
  for (auto m : {&B, &k, &u, &x, &t, &e, &S}) mbedtls_mpi_init(m);
  read(B, serverPublic);
  mbedtls_mpi_mod_mpi(&t, &B, &N);
  Bytes out;
  if (mbedtls_mpi_cmp_int(&t, 0) != 0) {
    read(k, sha512({shortest(N), padded(g)}));
    read(u, sha512({padded(A), padded(B)}));
    read(x, sha512({salt, sha512({"Pair-Setup:3939"})}));
    // S = (B - k g^x) ^ (a + u x) mod N
    mbedtls_mpi_exp_mod(&t, &g, &x, &N, nullptr);
    mbedtls_mpi_mul_mpi(&t, &t, &k);
    mbedtls_mpi_mod_mpi(&t, &t, &N);
    mbedtls_mpi_sub_mpi(&t, &B, &t);
    mbedtls_mpi_mod_mpi(&t, &t, &N);
    mbedtls_mpi_mul_mpi(&e, &u, &x);
    mbedtls_mpi_add_mpi(&e, &e, &a);
    mbedtls_mpi_exp_mod(&S, &t, &e, &N, nullptr);
    key = sha512({shortest(S)});
    // M1 = H(H(N) xor H(g), H(user), salt, A, B, K), the xor as a number: no leading zero bytes
    Bytes hn = sha512({shortest(N)}), hg = sha512({shortest(g)});
    for (size_t i = 0; i < hn.size(); i++) hn[i] ^= hg[i];
    hn.erase(0, min(hn.find_first_not_of('\0'), hn.size() - 1));
    out = m1 = sha512({hn, sha512({"Pair-Setup"}), salt, shortest(A), shortest(B), key});
  }
  for (auto m : {&B, &k, &u, &x, &t, &e, &S}) mbedtls_mpi_free(m);
  return out;
}

bool Srp::verify(const Bytes& m2) {
  return m2.size() == 64 && m2 == sha512({shortest(A), m1, key});
}
