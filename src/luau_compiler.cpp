#include "unitedone/luau_compiler.hpp"

#include "Luau/Compiler.h"

#include <exception>

namespace unitedone {

LuauCompileResult compileLuauSource(std::string_view source, int optimizationLevel, int debugLevel) {
  LuauCompileResult result;
  Luau::CompileOptions options;
  options.optimizationLevel = optimizationLevel;
  options.debugLevel = debugLevel;
  options.typeInfoLevel = 0;
  try {
    std::string output = Luau::compile(std::string(source), options);
    // Luau signals parse/compile errors with an error chunk: version byte 0
    // followed by the message.
    if (!output.empty() && static_cast<uint8_t>(output[0]) == 0) {
      result.error = output.substr(1);
      while (!result.error.empty() && result.error.back() == '\0') result.error.pop_back();
      return result;
    }
    result.bytecode = std::move(output);
    result.ok = !result.bytecode.empty();
    if (!result.ok) result.error = "compiler produced empty bytecode";
  } catch (const std::exception& error) {
    result.error = error.what();
    result.ok = false;
  }
  return result;
}

}  // namespace unitedone
