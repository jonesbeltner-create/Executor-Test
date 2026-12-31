#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "unitedone/export.hpp"

namespace unitedone {

// Translates Luau instructions between the standard opcode numbering (the
// LOP_* values the compiler emits) and the permuted "wire" opcodes the
// target build's luau_load expects.
//
// The offset set exposes two 256-byte tables read from the game module:
//   OpcodeLookupTable[wire]      = internal opcode
//   OpcodeDecodeTable[internal]  = standard opcode
// so a compiled instruction is encoded standard -> internal (inverse of the
// decode table) -> wire (inverse of the lookup table).
class OpcodeMap {
 public:
  static constexpr int kOpcodeCount = 256;
  static constexpr uint8_t kUnmapped = 0xFF;

  // Returns nullopt when the tables are not both permutations over 0..255
  // (wrong offsets, unreadable memory or a different build).
  static std::optional<OpcodeMap> fromTables(const uint8_t* lookupWireToInternal,
                                             const uint8_t* decodeInternalToStandard);

  // Standard opcodes pass through unchanged (builds without permutation).
  static OpcodeMap identity();

  bool valid() const { return valid_; }
  bool isIdentity() const { return identity_; }

  // standard -> wire, kUnmapped when the map is invalid.
  uint8_t encode(uint8_t standardOpcode) const;
  // wire -> standard, kUnmapped when the map is invalid.
  uint8_t decode(uint8_t wireOpcode) const;

  // Rewrites instruction opcode bytes (bits 0..7 of each instruction's first
  // 32-bit word) in place, walking the instruction stream with luauOpLength so
  // the AUX word of two-word instructions is left untouched. Returns the
  // number of instructions left untouched: 0 for a valid map, `count` when the
  // map is invalid.
  size_t encodeInstructions(uint32_t* code, size_t count) const;
  size_t decodeInstructions(uint32_t* code, size_t count) const;

 private:
  std::array<uint8_t, kOpcodeCount> standardToWire_{};
  std::array<uint8_t, kOpcodeCount> wireToStandard_{};
  bool valid_ = false;
  bool identity_ = false;
};

// One proto's instruction array located inside a Luau bytecode chunk.
struct BytecodeProto {
  size_t codeOffset = 0;  // byte offset of the code array in the chunk
  size_t codeCount = 0;   // number of 32-bit instructions
};

struct BytecodeImage {
  uint8_t version = 0;
  uint8_t typesVersion = 0;
  size_t stringCount = 0;
  size_t mainProto = 0;
  std::vector<BytecodeProto> protos;
};

// Walks a Luau bytecode chunk (versions 3..14, the range Roblox's Luau loads)
// far enough to locate every proto's code array. Fails cleanly on truncated,
// malformed or unsupported input.
U1_API std::optional<BytecodeImage> parseLuauBytecode(std::string_view data);

// Instruction length in 32-bit words for a standard Luau opcode: 2 for the
// two-word opcodes that carry an AUX word (GETGLOBAL, GETIMPORT, GETTABLEKS,
// JUMPIFEQ*, NEWTABLE, SETLIST, FORGLOOP, LOADKX, FASTCALL2/2K/3, JUMPXEQK*,
// the class and userdata ops), 1 otherwise. Matches the target build's
// getOpLength and upstream release/751.
U1_API int luauOpLength(uint8_t standardOpcode);

// True when `data` is a parseable Luau bytecode chunk (source text is not).
U1_API bool looksLikeLuauBytecode(std::string_view data);

// Returns a copy of `bytecode` with every instruction's opcode rewritten from
// standard numbering to the build's wire numbering. AUX words of two-word
// instructions are data (constant indices, jump targets) and are left as-is.
//
// Chunks of 0x118 (280) bytes or more also get the 24-byte marker trailer the
// build's luau_load authenticity gate requires (smaller chunks skip the gate);
// see the definition for the exact layout.
//
// Returns nullopt when the chunk cannot be parsed or the map is invalid.
U1_API std::optional<std::string> encodeBytecodeForBuild(std::string_view bytecode, const OpcodeMap& map);

}  // namespace unitedone
