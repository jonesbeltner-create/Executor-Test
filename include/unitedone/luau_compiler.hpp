#pragma once

#include <string>
#include <string_view>

#include "unitedone/export.hpp"

namespace unitedone {

struct LuauCompileResult {
  bool ok = false;
  // Standard-opcode Luau bytecode (version 14, types version 3). It still has
  // to pass through encodeBytecodeForBuild before luau_load.
  std::string bytecode;
  // Compile error text when ok is false (":line: message").
  std::string error;
};

// Compiles Luau source text in-process with the vendored Luau compiler
// (upstream release/751, the bytecode revision Roblox 2.751's loader accepts).
// This is what lets the device run source text without a host-side compiler.
U1_API LuauCompileResult compileLuauSource(std::string_view source, int optimizationLevel = 2,
                                           int debugLevel = 0);

}  // namespace unitedone
