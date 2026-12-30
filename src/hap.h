// What AirPlay 2 asks for before it takes a video, from slayarr/cast/hap.py: HomeKit's pair-setup
// with the fixed code 3939 ("transient" pairing, nothing kept): SRP-6a over RFC 5054's 3072-bit
// group with SHA-512 proves both sides know the code, and the shared key, through HKDF, becomes
// the two ChaCha20-Poly1305 keys every byte after it is sealed with (chachapoly.cpp).
#pragma once
#include <mbedtls/bignum.h>
#include <stddef.h>
#include <stdint.h>
#include <map>
#include <string>

typedef std::string Bytes;  // bytes, not text

Bytes sha512(std::initializer_list<Bytes> parts);
Bytes hkdf(const Bytes& ikm, const char* salt, const char* info, size_t length = 32);

// TLV8, HomeKit's message format: values over 255 bytes go in pieces of the same type.
enum { TLV_METHOD = 0, TLV_SALT = 2, TLV_PUBLIC_KEY = 3, TLV_PROOF = 4, TLV_STATE = 6, TLV_ERROR = 7, TLV_FLAGS = 19 };
void tlv(Bytes& out, uint8_t type, const Bytes& value);
std::map<uint8_t, Bytes> untlv(const Bytes& data);

class Srp {
 public:
  Srp();
  ~Srp();
  Bytes pub();                                        // A, 384 bytes
  Bytes process(const Bytes& salt, const Bytes& B);  // the TV's salt and B in, our proof (M1) out; empty if B is bad
  bool verify(const Bytes& m2);                       // the TV's proof
  Bytes key;                                          // the shared key, once process() has run

 private:
  mbedtls_mpi N, g, a, A;
  Bytes m1;
};
