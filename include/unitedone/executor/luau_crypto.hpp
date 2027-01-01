#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "unitedone/export.hpp"

namespace unitedone::executor::crypto {

// Base64 (standard alphabet, '=' padding).
std::string base64Encode(std::string_view data);
std::optional<std::string> base64Decode(std::string_view text);

// Cryptographically random bytes (used by crypt.generatebytes/generatekey).
std::string randomBytes(size_t count);

// Hex digest for md5, sha1, sha256, sha384, sha512, sha3-224, sha3-256,
// sha3-384 and sha3-512. Returns nullopt for unknown algorithms.
std::optional<std::string> hash(std::string_view algorithm, std::string_view data);

// AES (128/192/256 bit keys) in CBC (PKCS#7 padding), ECB (PKCS#7) and CTR
// modes. `key` and `iv` are raw bytes; for CBC/CTR an empty iv is generated
// randomly and returned through outIv.
std::optional<std::string> encrypt(std::string_view plaintext, std::string_view key,
                                   std::string_view iv, std::string_view mode,
                                   std::string* outIv);
std::optional<std::string> decrypt(std::string_view ciphertext, std::string_view key,
                                   std::string_view iv, std::string_view mode);

// LZ4 block format (compress emits a raw LZ4 block, decompress takes the
// expected decompressed size like lz4decompress(data, size)).
std::string lz4Compress(std::string_view data);
std::optional<std::string> lz4Decompress(std::string_view data, size_t expectedSize);

}  // namespace unitedone::executor::crypto
