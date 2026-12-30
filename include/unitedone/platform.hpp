#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "unitedone/export.hpp"

namespace unitedone {

enum class Platform { Windows, Android, Ios, Linux, MacOs, Unknown };

constexpr Platform hostPlatform() {
#if defined(_WIN32)
  return Platform::Windows;
#elif defined(__ANDROID__)
  return Platform::Android;
#elif defined(__APPLE__)
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
  return Platform::Ios;
#else
  return Platform::MacOs;
#endif
#elif defined(__linux__)
  return Platform::Linux;
#else
  return Platform::Unknown;
#endif
}

U1_API std::string_view platformName(Platform platform);
U1_API std::optional<Platform> parsePlatform(std::string_view name);

struct ModuleInfo {
  std::string name;   // basename, e.g. "libroblox.so" or "RobloxPlayer"
  std::string path;   // full path as reported by the OS
  uintptr_t base = 0; // load address / slide
  size_t size = 0;    // mapped size in bytes
};

U1_API std::string moduleBasename(std::string_view path);
U1_API bool moduleNameEquals(std::string_view a, std::string_view b);

// Resolve a module in the current (injected) process.
U1_API std::optional<ModuleInfo> findLoadedModule(std::string_view name);
U1_API std::vector<ModuleInfo> listLoadedModules();

// Pointer authentication helpers. On arm64e Apple targets these strip/sign
// pointers with ptrauth; everywhere else they are identity functions.
U1_API uintptr_t stripPointer(uintptr_t pointer);
U1_API uintptr_t makeFunctionPointer(uintptr_t address);
U1_API bool pointerAuthenticationActive();

}  // namespace unitedone
