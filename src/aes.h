#pragma once
// MBusConfBox - AES-128 fuer Funk-M-Bus (OMS): Blockverschluesselung ueber Windows (BCrypt, ab Vista),
// darauf CBC, CTR und CMAC (RFC 4493) selbst gebaut, weil BCrypt CMAC erst ab Windows 8 kennt.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aes {

struct Key {
    uint8_t b[16]{};
};

// 32 Hex-Zeichen (Leerzeichen, Doppelpunkte und Bindestriche erlaubt)
bool ParseKey(const std::wstring& s, Key& k);
std::wstring KeyText(const Key& k);

bool EncryptBlock(const Key& k, const uint8_t in[16], uint8_t out[16]);
bool DecryptBlock(const Key& k, const uint8_t in[16], uint8_t out[16]);

// n muss ein Vielfaches von 16 sein
bool CbcDecrypt(const Key& k, const uint8_t iv[16], const uint8_t* in, size_t n, uint8_t* out);
bool CbcEncrypt(const Key& k, const uint8_t iv[16], const uint8_t* in, size_t n, uint8_t* out);
// Zaehlermodus wie im Funk-M-Bus (ELL): je Block wird das letzte Byte des Startwerts hochgezaehlt
bool Ctr(const Key& k, const uint8_t iv[16], const uint8_t* in, size_t n, uint8_t* out);
// AES-CMAC nach RFC 4493 (16 Byte)
bool Cmac(const Key& k, const uint8_t* msg, size_t n, uint8_t out[16]);

} // namespace aes
