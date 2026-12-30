// ChaCha20-Poly1305 (RFC 8439), the seal AirPlay 2 puts on every byte after pairing. The board's
// built-in mbedTLS is built without it, so it's here, from slayarr/cast/hap.py. Nothing in this
// file needs the board: test/chachapoly_test.cpp builds it on a Mac and checks it against hap.py.
#pragma once
#include <stddef.h>
#include <stdint.h>

// out gets n + 16 bytes: the sealed text, then the tag. nonce is 12 bytes, key 32.
void cp_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aadLen, const uint8_t* in, size_t n, uint8_t* out);
// in is n bytes of sealed text followed by its 16-byte tag. False when the tag is wrong.
bool cp_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aadLen, const uint8_t* in, size_t n, uint8_t* out);
