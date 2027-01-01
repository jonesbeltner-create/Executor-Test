#include "unitedone/executor/luau_crypto.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

namespace unitedone::executor::crypto {

namespace {

inline uint32_t rotl32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
inline uint32_t rotr32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
inline uint64_t rotr64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

std::string toHex(const uint8_t* data, size_t size) {
  static const char kDigits[] = "0123456789abcdef";
  std::string out;
  out.resize(size * 2);
  for (size_t i = 0; i < size; ++i) {
    out[i * 2] = kDigits[data[i] >> 4];
    out[i * 2 + 1] = kDigits[data[i] & 0xf];
  }
  return out;
}

// ---------------------------------------------------------------- MD5 ----

struct Md5 {
  uint32_t a = 0x67452301, b = 0xefcdab89, c = 0x98badcfe, d = 0x10325476;
  uint64_t length = 0;
  uint8_t buffer[64] = {};
  size_t buffered = 0;

  static uint32_t f(uint32_t x, uint32_t y, uint32_t z) { return (x & y) | (~x & z); }
  static uint32_t g(uint32_t x, uint32_t y, uint32_t z) { return (x & z) | (y & ~z); }
  static uint32_t h(uint32_t x, uint32_t y, uint32_t z) { return x ^ y ^ z; }
  static uint32_t i(uint32_t x, uint32_t y, uint32_t z) { return y ^ (x | ~z); }

  void block(const uint8_t* p) {
    static const uint32_t kK[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613,
        0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193,
        0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d,
        0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
        0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122,
        0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa,
        0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244,
        0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb,
        0xeb86d391};
    static const int kS[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                               5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                               4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                               6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t w[16];
    for (int j = 0; j < 16; ++j) {
      w[j] = static_cast<uint32_t>(p[j * 4]) | (static_cast<uint32_t>(p[j * 4 + 1]) << 8) |
             (static_cast<uint32_t>(p[j * 4 + 2]) << 16) |
             (static_cast<uint32_t>(p[j * 4 + 3]) << 24);
    }
    uint32_t aa = a, bb = b, cc = c, dd = d;
    for (int j = 0; j < 64; ++j) {
      uint32_t ff;
      int gIndex;
      if (j < 16) {
        ff = f(bb, cc, dd);
        gIndex = j;
      } else if (j < 32) {
        ff = g(bb, cc, dd);
        gIndex = (5 * j + 1) & 15;
      } else if (j < 48) {
        ff = h(bb, cc, dd);
        gIndex = (3 * j + 5) & 15;
      } else {
        ff = i(bb, cc, dd);
        gIndex = (7 * j) & 15;
      }
      const uint32_t tmp = dd;
      dd = cc;
      cc = bb;
      bb = bb + rotl32(aa + ff + kK[j] + w[gIndex], kS[j]);
      aa = tmp;
    }
    a += aa;
    b += bb;
    c += cc;
    d += dd;
  }

  void update(const uint8_t* data, size_t size) {
    length += size;
    while (size > 0) {
      const size_t take = std::min(size, 64 - buffered);
      std::memcpy(buffer + buffered, data, take);
      buffered += take;
      data += take;
      size -= take;
      if (buffered == 64) {
        block(buffer);
        buffered = 0;
      }
    }
  }

  std::string finish() {
    const uint64_t bits = length * 8;
    uint8_t pad = 0x80;
    update(&pad, 1);
    uint8_t zero = 0;
    while (buffered != 56) update(&zero, 1);
    uint8_t len[8];
    for (int j = 0; j < 8; ++j) len[j] = static_cast<uint8_t>(bits >> (8 * j));
    update(len, 8);
    uint8_t out[16];
    const uint32_t v[4] = {a, b, c, d};
    for (int j = 0; j < 4; ++j) {
      out[j * 4] = static_cast<uint8_t>(v[j]);
      out[j * 4 + 1] = static_cast<uint8_t>(v[j] >> 8);
      out[j * 4 + 2] = static_cast<uint8_t>(v[j] >> 16);
      out[j * 4 + 3] = static_cast<uint8_t>(v[j] >> 24);
    }
    return toHex(out, 16);
  }
};

// ---------------------------------------------------------------- SHA1 ---

struct Sha1 {
  uint32_t h[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
  uint64_t length = 0;
  uint8_t buffer[64] = {};
  size_t buffered = 0;

  void block(const uint8_t* p) {
    uint32_t w[80];
    for (int j = 0; j < 16; ++j) {
      w[j] = (static_cast<uint32_t>(p[j * 4]) << 24) | (static_cast<uint32_t>(p[j * 4 + 1]) << 16) |
             (static_cast<uint32_t>(p[j * 4 + 2]) << 8) | static_cast<uint32_t>(p[j * 4 + 3]);
    }
    for (int j = 16; j < 80; ++j) w[j] = rotl32(w[j - 3] ^ w[j - 8] ^ w[j - 14] ^ w[j - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int j = 0; j < 80; ++j) {
      uint32_t ff, kk;
      if (j < 20) {
        ff = (b & c) | (~b & d);
        kk = 0x5a827999;
      } else if (j < 40) {
        ff = b ^ c ^ d;
        kk = 0x6ed9eba1;
      } else if (j < 60) {
        ff = (b & c) | (b & d) | (c & d);
        kk = 0x8f1bbcdc;
      } else {
        ff = b ^ c ^ d;
        kk = 0xca62c1d6;
      }
      const uint32_t tmp = rotl32(a, 5) + ff + e + kk + w[j];
      e = d;
      d = c;
      c = rotl32(b, 30);
      b = a;
      a = tmp;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
  }

  void update(const uint8_t* data, size_t size) {
    length += size;
    while (size > 0) {
      const size_t take = std::min(size, 64 - buffered);
      std::memcpy(buffer + buffered, data, take);
      buffered += take;
      data += take;
      size -= take;
      if (buffered == 64) {
        block(buffer);
        buffered = 0;
      }
    }
  }

  std::string finish() {
    const uint64_t bits = length * 8;
    uint8_t pad = 0x80;
    update(&pad, 1);
    uint8_t zero = 0;
    while (buffered != 56) update(&zero, 1);
    uint8_t len[8];
    for (int j = 0; j < 8; ++j) len[j] = static_cast<uint8_t>(bits >> (56 - 8 * j));
    update(len, 8);
    uint8_t out[20];
    for (int j = 0; j < 5; ++j) {
      out[j * 4] = static_cast<uint8_t>(h[j] >> 24);
      out[j * 4 + 1] = static_cast<uint8_t>(h[j] >> 16);
      out[j * 4 + 2] = static_cast<uint8_t>(h[j] >> 8);
      out[j * 4 + 3] = static_cast<uint8_t>(h[j]);
    }
    return toHex(out, 20);
  }
};

// -------------------------------------------------------------- SHA256 ---

struct Sha256 {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  uint64_t length = 0;
  uint8_t buffer[64] = {};
  size_t buffered = 0;

  static constexpr uint32_t kK[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
      0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
      0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
      0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
      0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
      0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
      0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
      0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
      0xc67178f2};

  void block(const uint8_t* p) {
    uint32_t w[64];
    for (int j = 0; j < 16; ++j) {
      w[j] = (static_cast<uint32_t>(p[j * 4]) << 24) | (static_cast<uint32_t>(p[j * 4 + 1]) << 16) |
             (static_cast<uint32_t>(p[j * 4 + 2]) << 8) | static_cast<uint32_t>(p[j * 4 + 3]);
    }
    for (int j = 16; j < 64; ++j) {
      const uint32_t s0 = rotr32(w[j - 15], 7) ^ rotr32(w[j - 15], 18) ^ (w[j - 15] >> 3);
      const uint32_t s1 = rotr32(w[j - 2], 17) ^ rotr32(w[j - 2], 19) ^ (w[j - 2] >> 10);
      w[j] = w[j - 16] + s0 + w[j - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int j = 0; j < 64; ++j) {
      const uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
      const uint32_t ch = (e & f) ^ (~e & g);
      const uint32_t t1 = hh + s1 + ch + kK[j] + w[j];
      const uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t t2 = s0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }

  void update(const uint8_t* data, size_t size) {
    length += size;
    while (size > 0) {
      const size_t take = std::min(size, 64 - buffered);
      std::memcpy(buffer + buffered, data, take);
      buffered += take;
      data += take;
      size -= take;
      if (buffered == 64) {
        block(buffer);
        buffered = 0;
      }
    }
  }

  std::string finish() {
    const uint64_t bits = length * 8;
    uint8_t pad = 0x80;
    update(&pad, 1);
    uint8_t zero = 0;
    while (buffered != 56) update(&zero, 1);
    uint8_t len[8];
    for (int j = 0; j < 8; ++j) len[j] = static_cast<uint8_t>(bits >> (56 - 8 * j));
    update(len, 8);
    uint8_t out[32];
    for (int j = 0; j < 8; ++j) {
      out[j * 4] = static_cast<uint8_t>(h[j] >> 24);
      out[j * 4 + 1] = static_cast<uint8_t>(h[j] >> 16);
      out[j * 4 + 2] = static_cast<uint8_t>(h[j] >> 8);
      out[j * 4 + 3] = static_cast<uint8_t>(h[j]);
    }
    return toHex(out, 32);
  }
};

// ----------------------------------------------------------- SHA384/512 ---

struct Sha512 {
  uint64_t h[8];
  uint64_t length = 0;
  uint8_t buffer[128] = {};
  size_t buffered = 0;
  size_t outputSize = 64;

  explicit Sha512(bool sha384) {
    if (sha384) {
      h[0] = 0xcbbb9d5dc1059ed8ULL;
      h[1] = 0x629a292a367cd507ULL;
      h[2] = 0x9159015a3070dd17ULL;
      h[3] = 0x152fecd8f70e5939ULL;
      h[4] = 0x67332667ffc00b31ULL;
      h[5] = 0x8eb44a8768581511ULL;
      h[6] = 0xdb0c2e0d64f98fa7ULL;
      h[7] = 0x47b5481dbefa4fa4ULL;
      outputSize = 48;
    } else {
      h[0] = 0x6a09e667f3bcc908ULL;
      h[1] = 0xbb67ae8584caa73bULL;
      h[2] = 0x3c6ef372fe94f82bULL;
      h[3] = 0xa54ff53a5f1d36f1ULL;
      h[4] = 0x510e527fade682d1ULL;
      h[5] = 0x9b05688c2b3e6c1fULL;
      h[6] = 0x1f83d9abfb41bd6bULL;
      h[7] = 0x5be0cd19137e2179ULL;
    }
  }

  static constexpr uint64_t kK[80] = {
      0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
      0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
      0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
      0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
      0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
      0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
      0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
      0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
      0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
      0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
      0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
      0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
      0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
      0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
      0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
      0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
      0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
      0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
      0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
      0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};

  void block(const uint8_t* p) {
    uint64_t w[80];
    for (int j = 0; j < 16; ++j) {
      uint64_t v = 0;
      for (int k = 0; k < 8; ++k) v = (v << 8) | p[j * 8 + k];
      w[j] = v;
    }
    for (int j = 16; j < 80; ++j) {
      const uint64_t s0 = rotr64(w[j - 15], 1) ^ rotr64(w[j - 15], 8) ^ (w[j - 15] >> 7);
      const uint64_t s1 = rotr64(w[j - 2], 19) ^ rotr64(w[j - 2], 61) ^ (w[j - 2] >> 6);
      w[j] = w[j - 16] + s0 + w[j - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int j = 0; j < 80; ++j) {
      const uint64_t s1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
      const uint64_t ch = (e & f) ^ (~e & g);
      const uint64_t t1 = hh + s1 + ch + kK[j] + w[j];
      const uint64_t s0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
      const uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint64_t t2 = s0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }

  void update(const uint8_t* data, size_t size) {
    length += size;
    while (size > 0) {
      const size_t take = std::min(size, 128 - buffered);
      std::memcpy(buffer + buffered, data, take);
      buffered += take;
      data += take;
      size -= take;
      if (buffered == 128) {
        block(buffer);
        buffered = 0;
      }
    }
  }

  std::string finish() {
    const uint64_t bits = length * 8;
    uint8_t pad = 0x80;
    update(&pad, 1);
    uint8_t zero = 0;
    while (buffered != 112) update(&zero, 1);
    uint8_t len[16] = {};
    for (int j = 0; j < 8; ++j) len[8 + j] = static_cast<uint8_t>(bits >> (56 - 8 * j));
    update(len, 16);
    uint8_t out[64];
    for (int j = 0; j < 8; ++j) {
      for (int k = 0; k < 8; ++k) out[j * 8 + k] = static_cast<uint8_t>(h[j] >> (56 - 8 * k));
    }
    return toHex(out, outputSize);
  }
};

// ---------------------------------------------------------------- SHA3 ---

struct Sha3 {
  uint64_t state[25] = {};
  uint8_t buffer[200] = {};
  size_t rate = 136;
  size_t buffered = 0;
  size_t outputSize = 32;

  Sha3(size_t bits, size_t outBytes) : rate(200 - 2 * outBytes), outputSize(outBytes) {
    (void)bits;
  }

  static uint64_t rotl64(uint64_t x, int n) { return n == 0 ? x : ((x << n) | (x >> (64 - n))); }

  void keccak() {
    static const uint64_t kRC[24] = {0x0000000000000001ULL, 0x0000000000008082ULL,
                                     0x800000000000808aULL, 0x8000000080008000ULL,
                                     0x000000000000808bULL, 0x0000000080000001ULL,
                                     0x8000000080008081ULL, 0x8000000000008009ULL,
                                     0x000000000000008aULL, 0x0000000000000088ULL,
                                     0x0000000080008009ULL, 0x000000008000000aULL,
                                     0x000000008000808bULL, 0x800000000000008bULL,
                                     0x8000000000008089ULL, 0x8000000000008003ULL,
                                     0x8000000000008002ULL, 0x8000000000000080ULL,
                                     0x000000000000800aULL, 0x800000008000000aULL,
                                     0x8000000080008081ULL, 0x8000000000008080ULL,
                                     0x0000000080000001ULL, 0x8000000080008008ULL};
    static const int kRot[24] = {1,  3,  6,  10, 15, 21, 28, 36, 45, 55, 2,  14,
                                 27, 41, 56, 8,  25, 43, 62, 18, 39, 61, 20, 44};
    static const int kPi[24] = {10, 7,  11, 17, 18, 3, 5,  16, 8,  21, 24, 4,
                                15, 23, 19, 13, 12, 2, 20, 14, 22, 9,  6,  1};
    for (int round = 0; round < 24; ++round) {
      uint64_t bc[5];
      for (int i = 0; i < 5; ++i)
        bc[i] = state[i] ^ state[i + 5] ^ state[i + 10] ^ state[i + 15] ^ state[i + 20];
      for (int i = 0; i < 5; ++i) {
        const uint64_t t = bc[(i + 4) % 5] ^ rotl64(bc[(i + 1) % 5], 1);
        for (int j = 0; j < 25; j += 5) state[j + i] ^= t;
      }
      uint64_t t = state[1];
      for (int i = 0; i < 24; ++i) {
        const int j = kPi[i];
        bc[0] = state[j];
        state[j] = rotl64(t, kRot[i]);
        t = bc[0];
      }
      for (int j = 0; j < 25; j += 5) {
        for (int i = 0; i < 5; ++i) bc[i] = state[j + i];
        for (int i = 0; i < 5; ++i)
          state[j + i] = bc[i] ^ (~bc[(i + 1) % 5] & bc[(i + 2) % 5]);
      }
      state[0] ^= kRC[round];
    }
  }

  void update(const uint8_t* data, size_t size) {
    while (size > 0) {
      const size_t take = std::min(size, rate - buffered);
      std::memcpy(buffer + buffered, data, take);
      buffered += take;
      data += take;
      size -= take;
      if (buffered == rate) {
        for (size_t i = 0; i < rate / 8; ++i) {
          uint64_t v = 0;
          for (int k = 0; k < 8; ++k) v |= static_cast<uint64_t>(buffer[i * 8 + k]) << (8 * k);
          state[i] ^= v;
        }
        keccak();
        buffered = 0;
      }
    }
  }

  std::string finish() {
    std::memset(buffer + buffered, 0, rate - buffered);
    buffer[buffered] ^= 0x06;
    buffer[rate - 1] ^= 0x80;
    for (size_t i = 0; i < rate / 8; ++i) {
      uint64_t v = 0;
      for (int k = 0; k < 8; ++k) v |= static_cast<uint64_t>(buffer[i * 8 + k]) << (8 * k);
      state[i] ^= v;
    }
    keccak();
    std::vector<uint8_t> out(outputSize);
    for (size_t i = 0; i < outputSize; ++i)
      out[i] = static_cast<uint8_t>(state[i / 8] >> (8 * (i % 8)));
    return toHex(out.data(), out.size());
  }
};

// ----------------------------------------------------------------- AES ---

const uint8_t kSbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16};

const uint8_t kInvSbox[256] = {
    0x52, 0x09, 0x6a, 0xd5, 0x30, 0x36, 0xa5, 0x38, 0xbf, 0x40, 0xa3, 0x9e, 0x81, 0xf3, 0xd7, 0xfb,
    0x7c, 0xe3, 0x39, 0x82, 0x9b, 0x2f, 0xff, 0x87, 0x34, 0x8e, 0x43, 0x44, 0xc4, 0xde, 0xe9, 0xcb,
    0x54, 0x7b, 0x94, 0x32, 0xa6, 0xc2, 0x23, 0x3d, 0xee, 0x4c, 0x95, 0x0b, 0x42, 0xfa, 0xc3, 0x4e,
    0x08, 0x2e, 0xa1, 0x66, 0x28, 0xd9, 0x24, 0xb2, 0x76, 0x5b, 0xa2, 0x49, 0x6d, 0x8b, 0xd1, 0x25,
    0x72, 0xf8, 0xf6, 0x64, 0x86, 0x68, 0x98, 0x16, 0xd4, 0xa4, 0x5c, 0xcc, 0x5d, 0x65, 0xb6, 0x92,
    0x6c, 0x70, 0x48, 0x50, 0xfd, 0xed, 0xb9, 0xda, 0x5e, 0x15, 0x46, 0x57, 0xa7, 0x8d, 0x9d, 0x84,
    0x90, 0xd8, 0xab, 0x00, 0x8c, 0xbc, 0xd3, 0x0a, 0xf7, 0xe4, 0x58, 0x05, 0xb8, 0xb3, 0x45, 0x06,
    0xd0, 0x2c, 0x1e, 0x8f, 0xca, 0x3f, 0x0f, 0x02, 0xc1, 0xaf, 0xbd, 0x03, 0x01, 0x13, 0x8a, 0x6b,
    0x3a, 0x91, 0x11, 0x41, 0x4f, 0x67, 0xdc, 0xea, 0x97, 0xf2, 0xcf, 0xce, 0xf0, 0xb4, 0xe6, 0x73,
    0x96, 0xac, 0x74, 0x22, 0xe7, 0xad, 0x35, 0x85, 0xe2, 0xf9, 0x37, 0xe8, 0x1c, 0x75, 0xdf, 0x6e,
    0x47, 0xf1, 0x1a, 0x71, 0x1d, 0x29, 0xc5, 0x89, 0x6f, 0xb7, 0x62, 0x0e, 0xaa, 0x18, 0xbe, 0x1b,
    0xfc, 0x56, 0x3e, 0x4b, 0xc6, 0xd2, 0x79, 0x20, 0x9a, 0xdb, 0xc0, 0xfe, 0x78, 0xcd, 0x5a, 0xf4,
    0x1f, 0xdd, 0xa8, 0x33, 0x88, 0x07, 0xc7, 0x31, 0xb1, 0x12, 0x10, 0x59, 0x27, 0x80, 0xec, 0x5f,
    0x60, 0x51, 0x7f, 0xa9, 0x19, 0xb5, 0x4a, 0x0d, 0x2d, 0xe5, 0x7a, 0x9f, 0x93, 0xc9, 0x9c, 0xef,
    0xa0, 0xe0, 0x3b, 0x4d, 0xae, 0x2a, 0xf5, 0xb0, 0xc8, 0xeb, 0xbb, 0x3c, 0x83, 0x53, 0x99, 0x61,
    0x17, 0x2b, 0x04, 0x7e, 0xba, 0x77, 0xd6, 0x26, 0xe1, 0x69, 0x14, 0x63, 0x55, 0x21, 0x0c, 0x7d};

inline uint8_t xtime(uint8_t x) { return static_cast<uint8_t>((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
inline uint8_t mul(uint8_t a, uint8_t b) {
  uint8_t r = 0;
  while (b) {
    if (b & 1) r ^= a;
    a = xtime(a);
    b >>= 1;
  }
  return r;
}

struct Aes {
  int nr = 10;
  uint8_t roundKeys[240] = {};

  bool init(const std::string_view key) {
    const int nk = static_cast<int>(key.size() / 4);
    if (nk != 4 && nk != 6 && nk != 8) return false;
    nr = nk + 6;
    std::memcpy(roundKeys, key.data(), key.size());
    const int total = 4 * (nr + 1);
    uint8_t rcon = 1;
    for (int i = nk; i < total; ++i) {
      uint8_t t[4] = {roundKeys[(i - 1) * 4], roundKeys[(i - 1) * 4 + 1],
                      roundKeys[(i - 1) * 4 + 2], roundKeys[(i - 1) * 4 + 3]};
      if (i % nk == 0) {
        const uint8_t first = t[0];
        t[0] = kSbox[t[1]] ^ rcon;
        t[1] = kSbox[t[2]];
        t[2] = kSbox[t[3]];
        t[3] = kSbox[first];
        rcon = xtime(rcon);
      } else if (nk > 6 && i % nk == 4) {
        for (int k = 0; k < 4; ++k) t[k] = kSbox[t[k]];
      }
      for (int k = 0; k < 4; ++k) roundKeys[i * 4 + k] = roundKeys[(i - nk) * 4 + k] ^ t[k];
    }
    return true;
  }

  void addRoundKey(uint8_t* s, int round) const {
    for (int i = 0; i < 16; ++i) s[i] ^= roundKeys[round * 16 + i];
  }

  void encryptBlock(uint8_t* s) const {
    addRoundKey(s, 0);
    for (int round = 1; round <= nr; ++round) {
      for (int i = 0; i < 16; ++i) s[i] = kSbox[s[i]];
      uint8_t t[16];
      t[0] = s[0];
      t[1] = s[5];
      t[2] = s[10];
      t[3] = s[15];
      t[4] = s[4];
      t[5] = s[9];
      t[6] = s[14];
      t[7] = s[3];
      t[8] = s[8];
      t[9] = s[13];
      t[10] = s[2];
      t[11] = s[7];
      t[12] = s[12];
      t[13] = s[1];
      t[14] = s[6];
      t[15] = s[11];
      std::memcpy(s, t, 16);
      if (round != nr) {
        for (int c = 0; c < 4; ++c) {
          uint8_t* col = s + c * 4;
          const uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
          col[0] = xtime(a0) ^ xtime(a1) ^ a1 ^ a2 ^ a3;
          col[1] = a0 ^ xtime(a1) ^ xtime(a2) ^ a2 ^ a3;
          col[2] = a0 ^ a1 ^ xtime(a2) ^ xtime(a3) ^ a3;
          col[3] = xtime(a0) ^ a0 ^ a1 ^ a2 ^ xtime(a3);
        }
      }
      addRoundKey(s, round);
    }
  }

  void decryptBlock(uint8_t* s) const {
    addRoundKey(s, nr);
    for (int round = nr - 1; round >= 0; --round) {
      uint8_t t[16];
      t[0] = s[0];
      t[1] = s[13];
      t[2] = s[10];
      t[3] = s[7];
      t[4] = s[4];
      t[5] = s[1];
      t[6] = s[14];
      t[7] = s[11];
      t[8] = s[8];
      t[9] = s[5];
      t[10] = s[2];
      t[11] = s[15];
      t[12] = s[12];
      t[13] = s[9];
      t[14] = s[6];
      t[15] = s[3];
      std::memcpy(s, t, 16);
      for (int i = 0; i < 16; ++i) s[i] = kInvSbox[s[i]];
      addRoundKey(s, round);
      if (round != 0) {
        for (int c = 0; c < 4; ++c) {
          uint8_t* col = s + c * 4;
          const uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
          col[0] = mul(a0, 14) ^ mul(a1, 11) ^ mul(a2, 13) ^ mul(a3, 9);
          col[1] = mul(a0, 9) ^ mul(a1, 14) ^ mul(a2, 11) ^ mul(a3, 13);
          col[2] = mul(a0, 13) ^ mul(a1, 9) ^ mul(a2, 14) ^ mul(a3, 11);
          col[3] = mul(a0, 11) ^ mul(a1, 13) ^ mul(a2, 9) ^ mul(a3, 14);
        }
      }
    }
  }
};

std::string toUpper(std::string_view text) {
  std::string out(text);
  for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return out;
}

}  // namespace

// ------------------------------------------------------------- base64 ---

std::string base64Encode(std::string_view data) {
  static const char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((data.size() + 2) / 3) * 4);
  size_t i = 0;
  while (i + 3 <= data.size()) {
    const uint32_t v = (static_cast<uint8_t>(data[i]) << 16) |
                       (static_cast<uint8_t>(data[i + 1]) << 8) | static_cast<uint8_t>(data[i + 2]);
    out.push_back(kTable[(v >> 18) & 63]);
    out.push_back(kTable[(v >> 12) & 63]);
    out.push_back(kTable[(v >> 6) & 63]);
    out.push_back(kTable[v & 63]);
    i += 3;
  }
  const size_t rem = data.size() - i;
  if (rem == 1) {
    const uint32_t v = static_cast<uint8_t>(data[i]) << 16;
    out.push_back(kTable[(v >> 18) & 63]);
    out.push_back(kTable[(v >> 12) & 63]);
    out.push_back('=');
    out.push_back('=');
  } else if (rem == 2) {
    const uint32_t v = (static_cast<uint8_t>(data[i]) << 16) |
                       (static_cast<uint8_t>(data[i + 1]) << 8);
    out.push_back(kTable[(v >> 18) & 63]);
    out.push_back(kTable[(v >> 12) & 63]);
    out.push_back(kTable[(v >> 6) & 63]);
    out.push_back('=');
  }
  return out;
}

std::optional<std::string> base64Decode(std::string_view text) {
  int table[256];
  for (int& v : table) v = -1;
  const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for (int i = 0; i < 64; ++i) table[static_cast<uint8_t>(alphabet[i])] = i;
  std::string out;
  uint32_t accumulator = 0;
  int bits = 0;
  for (const char c : text) {
    if (c == '=' || c == '\n' || c == '\r' || c == ' ') continue;
    const int value = table[static_cast<uint8_t>(c)];
    if (value < 0) return std::nullopt;
    accumulator = (accumulator << 6) | static_cast<uint32_t>(value);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((accumulator >> bits) & 0xff));
    }
  }
  return out;
}

std::string randomBytes(size_t count) {
  std::string out(count, '\0');
  if (count == 0) return out;
  std::random_device device;
  for (size_t i = 0; i < count; ++i) out[i] = static_cast<char>(device() & 0xff);
  return out;
}

std::optional<std::string> hash(std::string_view algorithm, std::string_view data) {
  const std::string name = toUpper(algorithm);
  const auto* bytes = reinterpret_cast<const uint8_t*>(data.data());
  if (name == "MD5") {
    Md5 ctx;
    ctx.update(bytes, data.size());
    return ctx.finish();
  }
  if (name == "SHA1" || name == "SHA-1") {
    Sha1 ctx;
    ctx.update(bytes, data.size());
    return ctx.finish();
  }
  if (name == "SHA256" || name == "SHA-256") {
    Sha256 ctx;
    ctx.update(bytes, data.size());
    return ctx.finish();
  }
  if (name == "SHA384" || name == "SHA-384") {
    Sha512 ctx(true);
    ctx.update(bytes, data.size());
    return ctx.finish();
  }
  if (name == "SHA512" || name == "SHA-512") {
    Sha512 ctx(false);
    ctx.update(bytes, data.size());
    return ctx.finish();
  }
  if (name == "SHA3-224") {
    Sha3 ctx(224, 28);
    ctx.update(bytes, data.size());
    return ctx.finish();
  }
  if (name == "SHA3-256") {
    Sha3 ctx(256, 32);
    ctx.update(bytes, data.size());
    return ctx.finish();
  }
  if (name == "SHA3-384") {
    Sha3 ctx(384, 48);
    ctx.update(bytes, data.size());
    return ctx.finish();
  }
  if (name == "SHA3-512") {
    Sha3 ctx(512, 64);
    ctx.update(bytes, data.size());
    return ctx.finish();
  }
  return std::nullopt;
}

std::optional<std::string> encrypt(std::string_view plaintext, std::string_view key,
                                   std::string_view iv, std::string_view mode, std::string* outIv) {
  Aes aes;
  if (!aes.init(key)) return std::nullopt;
  const std::string upper = toUpper(mode.empty() ? std::string_view("CBC") : mode);
  std::string ivBytes(iv);
  if (upper == "CBC" || upper == "CTR") {
    if (ivBytes.size() < 16) {
      ivBytes = randomBytes(16);
    } else {
      ivBytes.resize(16);
    }
    if (outIv) *outIv = ivBytes;
  } else if (upper == "ECB") {
    ivBytes.clear();
    if (outIv) outIv->clear();
  } else {
    return std::nullopt;
  }
  std::string out;
  if (upper == "CTR") {
    out.resize(plaintext.size());
    uint8_t counter[16];
    std::memcpy(counter, ivBytes.data(), 16);
    uint8_t block[16];
    for (size_t offset = 0; offset < plaintext.size(); offset += 16) {
      std::memcpy(block, counter, 16);
      aes.encryptBlock(block);
      const size_t chunk = std::min<size_t>(16, plaintext.size() - offset);
      for (size_t i = 0; i < chunk; ++i)
        out[offset + i] = static_cast<char>(plaintext[offset + i] ^ block[i]);
      for (int i = 15; i >= 0; --i) {
        if (++counter[i] != 0) break;
      }
    }
    return out;
  }
  // CBC / ECB with PKCS#7 padding.
  const size_t padded = (plaintext.size() / 16 + 1) * 16;
  out.resize(padded);
  uint8_t previous[16] = {};
  if (upper == "CBC") std::memcpy(previous, ivBytes.data(), 16);
  for (size_t offset = 0; offset < padded; offset += 16) {
    uint8_t block[16];
    for (size_t i = 0; i < 16; ++i) {
      const size_t pos = offset + i;
      block[i] = pos < plaintext.size() ? static_cast<uint8_t>(plaintext[pos])
                                        : static_cast<uint8_t>(padded - plaintext.size());
    }
    if (upper == "CBC") {
      for (int i = 0; i < 16; ++i) block[i] ^= previous[i];
    }
    aes.encryptBlock(block);
    std::memcpy(out.data() + offset, block, 16);
    if (upper == "CBC") std::memcpy(previous, block, 16);
  }
  return out;
}

std::optional<std::string> decrypt(std::string_view ciphertext, std::string_view key,
                                   std::string_view iv, std::string_view mode) {
  Aes aes;
  if (!aes.init(key)) return std::nullopt;
  const std::string upper = toUpper(mode.empty() ? std::string_view("CBC") : mode);
  if (upper == "CTR") {
    if (iv.size() < 16) return std::nullopt;
    std::string out(ciphertext.size(), '\0');
    uint8_t counter[16];
    std::memcpy(counter, iv.data(), 16);
    uint8_t block[16];
    for (size_t offset = 0; offset < ciphertext.size(); offset += 16) {
      std::memcpy(block, counter, 16);
      aes.encryptBlock(block);
      const size_t chunk = std::min<size_t>(16, ciphertext.size() - offset);
      for (size_t i = 0; i < chunk; ++i)
        out[offset + i] = static_cast<char>(ciphertext[offset + i] ^ block[i]);
      for (int i = 15; i >= 0; --i) {
        if (++counter[i] != 0) break;
      }
    }
    return out;
  }
  if (upper != "CBC" && upper != "ECB") return std::nullopt;
  if (ciphertext.empty() || ciphertext.size() % 16 != 0) return std::nullopt;
  if (upper == "CBC" && iv.size() < 16) return std::nullopt;
  std::string out(ciphertext.size(), '\0');
  uint8_t previous[16] = {};
  if (upper == "CBC") std::memcpy(previous, iv.data(), 16);
  for (size_t offset = 0; offset < ciphertext.size(); offset += 16) {
    uint8_t block[16];
    std::memcpy(block, ciphertext.data() + offset, 16);
    const uint8_t current[16] = {block[0], block[1], block[2],  block[3],  block[4],  block[5],
                                 block[6], block[7], block[8],  block[9],  block[10], block[11],
                                 block[12], block[13], block[14], block[15]};
    aes.decryptBlock(block);
    if (upper == "CBC") {
      for (int i = 0; i < 16; ++i) block[i] ^= previous[i];
      std::memcpy(previous, current, 16);
    }
    std::memcpy(out.data() + offset, block, 16);
  }
  const uint8_t pad = static_cast<uint8_t>(out.back());
  if (pad == 0 || pad > 16 || pad > out.size()) return std::nullopt;
  for (size_t i = 0; i < pad; ++i) {
    if (static_cast<uint8_t>(out[out.size() - 1 - i]) != pad) return std::nullopt;
  }
  out.resize(out.size() - pad);
  return out;
}

// ----------------------------------------------------------------- LZ4 ---

std::string lz4Compress(std::string_view data) {
  const size_t n = data.size();
  std::string out;
  if (n == 0) return out;
  const auto* src = reinterpret_cast<const uint8_t*>(data.data());
  constexpr size_t kHashBits = 14;
  constexpr size_t kHashSize = 1u << kHashBits;
  std::vector<int32_t> table(kHashSize, -1);
  auto hash = [&](size_t pos) -> size_t {
    uint32_t v;
    std::memcpy(&v, src + pos, 4);
    return (v * 2654435761u) >> (32 - kHashBits);
  };
  auto emit = [&](const uint8_t* literals, size_t literalLength, size_t matchLength,
                  size_t offset) {
    const size_t literalToken = literalLength >= 15 ? 15 : literalLength;
    const size_t matchToken = matchLength >= 4 ? (matchLength - 4 >= 15 ? 15 : matchLength - 4) : 0;
    out.push_back(static_cast<char>((literalToken << 4) | matchToken));
    if (literalLength >= 15) {
      size_t remaining = literalLength - 15;
      while (remaining >= 255) {
        out.push_back(static_cast<char>(255));
        remaining -= 255;
      }
      out.push_back(static_cast<char>(remaining));
    }
    out.append(reinterpret_cast<const char*>(literals), literalLength);
    if (matchLength > 0) {
      out.push_back(static_cast<char>(offset & 0xff));
      out.push_back(static_cast<char>((offset >> 8) & 0xff));
      if (matchLength - 4 >= 15) {
        size_t remaining = matchLength - 4 - 15;
        while (remaining >= 255) {
          out.push_back(static_cast<char>(255));
          remaining -= 255;
        }
        out.push_back(static_cast<char>(remaining));
      }
    }
  };
  const size_t mflimit = n > 12 ? n - 12 : 0;
  const size_t matchLimit = n > 5 ? n - 5 : 0;
  size_t anchor = 0;
  size_t pos = 1;
  while (n > 12 && pos < mflimit) {
    const size_t h = hash(pos);
    const int32_t candidate = table[h];
    table[h] = static_cast<int32_t>(pos);
    if (candidate < 0 || pos - static_cast<size_t>(candidate) > 65535 ||
        std::memcmp(src + candidate, src + pos, 4) != 0) {
      ++pos;
      continue;
    }
    size_t matchLength = 4;
    while (pos + matchLength < matchLimit &&
           src[candidate + matchLength] == src[pos + matchLength]) {
      ++matchLength;
    }
    emit(src + anchor, pos - anchor, matchLength, pos - static_cast<size_t>(candidate));
    pos += matchLength;
    anchor = pos;
    if (pos < mflimit && pos >= 2) {
      table[hash(pos - 2)] = static_cast<int32_t>(pos - 2);
    }
  }
  emit(src + anchor, n - anchor, 0, 0);
  return out;
}

std::optional<std::string> lz4Decompress(std::string_view data, size_t expectedSize) {
  const auto* src = reinterpret_cast<const uint8_t*>(data.data());
  const size_t size = data.size();
  std::string out;
  out.reserve(expectedSize);
  size_t pos = 0;
  while (pos < size) {
    const uint8_t token = src[pos++];
    size_t literalLength = token >> 4;
    if (literalLength == 15) {
      uint8_t extra;
      do {
        if (pos >= size) return std::nullopt;
        extra = src[pos++];
        literalLength += extra;
      } while (extra == 255);
    }
    if (pos + literalLength > size) return std::nullopt;
    out.append(reinterpret_cast<const char*>(src + pos), literalLength);
    pos += literalLength;
    if (pos >= size) break;
    if (pos + 2 > size) return std::nullopt;
    const size_t offset = static_cast<size_t>(src[pos]) | (static_cast<size_t>(src[pos + 1]) << 8);
    pos += 2;
    if (offset == 0 || offset > out.size()) return std::nullopt;
    size_t matchLength = (token & 0x0f) + 4;
    if ((token & 0x0f) == 15) {
      uint8_t extra;
      do {
        if (pos >= size) return std::nullopt;
        extra = src[pos++];
        matchLength += extra;
      } while (extra == 255);
    }
    for (size_t i = 0; i < matchLength; ++i) out.push_back(out[out.size() - offset]);
    if (out.size() > expectedSize) return std::nullopt;
  }
  if (out.size() != expectedSize) return std::nullopt;
  return out;
}

}  // namespace unitedone::executor::crypto
