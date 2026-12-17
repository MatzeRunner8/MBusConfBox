// MBusConfBox - AES-128 (siehe aes.h)
#include "aes.h"
#include <windows.h>
#include <bcrypt.h>
#include <cstring>
#include <mutex>

namespace aes {

namespace {

BCRYPT_ALG_HANDLE Alg()
{
    static std::once_flag once;
    static BCRYPT_ALG_HANDLE h = nullptr;
    std::call_once(once, [] {
        if (BCryptOpenAlgorithmProvider(&h, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0) {
            h = nullptr;
            return;
        }
        if (BCryptSetProperty(h, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_ECB, sizeof(BCRYPT_CHAIN_MODE_ECB), 0) < 0) {
            BCryptCloseAlgorithmProvider(h, 0);
            h = nullptr;
        }
    });
    return h;
}

bool Block(const Key& k, const uint8_t in[16], uint8_t out[16], bool enc)
{
    BCRYPT_ALG_HANDLE a = Alg();
    if (!a) return false;
    BCRYPT_KEY_HANDLE key = nullptr;
    if (BCryptGenerateSymmetricKey(a, &key, nullptr, 0, (PUCHAR)k.b, 16, 0) < 0) return false;
    uint8_t tmp[16];
    memcpy(tmp, in, 16);
    ULONG got = 0;
    NTSTATUS st = enc ? BCryptEncrypt(key, tmp, 16, nullptr, nullptr, 0, out, 16, &got, 0)
                      : BCryptDecrypt(key, tmp, 16, nullptr, nullptr, 0, out, 16, &got, 0);
    BCryptDestroyKey(key);
    return st >= 0 && got == 16;
}

void ShiftLeft(const uint8_t in[16], uint8_t out[16])
{
    uint8_t carry = 0;
    for (int i = 15; i >= 0; --i) {
        uint8_t b = in[i];
        out[i] = (uint8_t)(b << 1 | carry);
        carry = b >> 7;
    }
}

int HexVal(wchar_t c)
{
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

} // namespace

bool ParseKey(const std::wstring& s, Key& k)
{
    std::vector<int> nib;
    for (wchar_t c : s) {
        if (c == L' ' || c == L':' || c == L'-' || c == L'\t') continue;
        int v = HexVal(c);
        if (v < 0) return false;
        nib.push_back(v);
    }
    if (nib.size() != 32) return false;
    for (int i = 0; i < 16; ++i) k.b[i] = (uint8_t)(nib[2 * i] << 4 | nib[2 * i + 1]);
    return true;
}

std::wstring KeyText(const Key& k)
{
    static const wchar_t* hex = L"0123456789ABCDEF";
    std::wstring s;
    for (uint8_t b : k.b) {
        s += hex[b >> 4];
        s += hex[b & 15];
    }
    return s;
}

bool EncryptBlock(const Key& k, const uint8_t in[16], uint8_t out[16]) { return Block(k, in, out, true); }
bool DecryptBlock(const Key& k, const uint8_t in[16], uint8_t out[16]) { return Block(k, in, out, false); }

bool CbcDecrypt(const Key& k, const uint8_t iv[16], const uint8_t* in, size_t n, uint8_t* out)
{
    if (n % 16) return false;
    uint8_t prev[16], cur[16], plain[16];
    memcpy(prev, iv, 16);
    for (size_t i = 0; i < n; i += 16) {
        memcpy(cur, in + i, 16);
        if (!DecryptBlock(k, cur, plain)) return false;
        for (int j = 0; j < 16; ++j) out[i + j] = plain[j] ^ prev[j];
        memcpy(prev, cur, 16);
    }
    return true;
}

bool CbcEncrypt(const Key& k, const uint8_t iv[16], const uint8_t* in, size_t n, uint8_t* out)
{
    if (n % 16) return false;
    uint8_t prev[16], x[16];
    memcpy(prev, iv, 16);
    for (size_t i = 0; i < n; i += 16) {
        for (int j = 0; j < 16; ++j) x[j] = in[i + j] ^ prev[j];
        if (!EncryptBlock(k, x, prev)) return false;
        memcpy(out + i, prev, 16);
    }
    return true;
}

bool Ctr(const Key& k, const uint8_t iv[16], const uint8_t* in, size_t n, uint8_t* out)
{
    uint8_t ctr[16], ks[16];
    memcpy(ctr, iv, 16);
    for (size_t i = 0; i < n; i += 16) {
        if (!EncryptBlock(k, ctr, ks)) return false;
        for (size_t j = 0; j < 16 && i + j < n; ++j) out[i + j] = in[i + j] ^ ks[j];
        ++ctr[15];
    }
    return true;
}

bool Cmac(const Key& k, const uint8_t* msg, size_t n, uint8_t out[16])
{
    // Unterschluessel K1/K2 aus L = AES(K, 0)
    uint8_t zero[16]{}, l[16], k1[16], k2[16];
    if (!EncryptBlock(k, zero, l)) return false;
    ShiftLeft(l, k1);
    if (l[0] & 0x80) k1[15] ^= 0x87;
    ShiftLeft(k1, k2);
    if (k1[0] & 0x80) k2[15] ^= 0x87;
    size_t blocks = (n + 15) / 16;
    bool complete = n > 0 && n % 16 == 0;
    if (blocks == 0) blocks = 1;
    uint8_t last[16]{};
    const size_t lastOff = (blocks - 1) * 16;
    if (complete) {
        for (int j = 0; j < 16; ++j) last[j] = msg[lastOff + j] ^ k1[j];
    } else {
        size_t rest = n - lastOff;
        for (size_t j = 0; j < rest; ++j) last[j] = msg[lastOff + j];
        last[rest] = 0x80;
        for (int j = 0; j < 16; ++j) last[j] ^= k2[j];
    }
    uint8_t x[16]{}, y[16];
    for (size_t b = 0; b + 1 < blocks; ++b) {
        for (int j = 0; j < 16; ++j) y[j] = x[j] ^ msg[b * 16 + j];
        if (!EncryptBlock(k, y, x)) return false;
    }
    for (int j = 0; j < 16; ++j) y[j] = x[j] ^ last[j];
    return EncryptBlock(k, y, out);
}

} // namespace aes
