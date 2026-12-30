#include "unitedone/platform.hpp"

#include <algorithm>
#include <cctype>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <TargetConditionals.h>
#if defined(__arm64e__)
#include <ptrauth.h>
#endif
#elif defined(__linux__) || defined(__ANDROID__)
#include <link.h>
#endif

namespace unitedone {

namespace {

char lowerAscii(char ch) {
  return static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
}

std::string lowerString(std::string_view text) {
  std::string out(text);
  for (char& ch : out) ch = lowerAscii(ch);
  return out;
}

#if defined(_WIN32)
std::string wideToUtf8(const wchar_t* text) {
  if (!text) return {};
  const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (needed <= 0) return {};
  std::string out(static_cast<size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), needed, nullptr, nullptr);
  if (!out.empty() && out.back() == '\0') out.pop_back();
  return out;
}
#endif

#if defined(__APPLE__)
size_t machImageSize(const struct mach_header* header) {
  if (!header) return 0;
  if (header->magic == MH_MAGIC_64) {
    const auto* h = reinterpret_cast<const mach_header_64*>(header);
    const auto* cmd = reinterpret_cast<const load_command*>(h + 1);
    size_t end = 0;
    for (uint32_t i = 0; i < h->ncmds; ++i) {
      if (cmd->cmd == LC_SEGMENT_64) {
        const auto* seg = reinterpret_cast<const segment_command_64*>(cmd);
        const size_t segEnd = static_cast<size_t>(seg->vmaddr + seg->vmsize);
        if (segEnd > end) end = segEnd;
      }
      cmd = reinterpret_cast<const load_command*>(reinterpret_cast<const uint8_t*>(cmd) +
                                                  cmd->cmdsize);
    }
    return end;
  }
  if (header->magic == MH_MAGIC) {
    const auto* h = reinterpret_cast<const mach_header*>(header);
    const auto* cmd = reinterpret_cast<const load_command*>(h + 1);
    size_t end = 0;
    for (uint32_t i = 0; i < h->ncmds; ++i) {
      if (cmd->cmd == LC_SEGMENT) {
        const auto* seg = reinterpret_cast<const segment_command*>(cmd);
        const size_t segEnd = static_cast<size_t>(seg->vmaddr + seg->vmsize);
        if (segEnd > end) end = segEnd;
      }
      cmd = reinterpret_cast<const load_command*>(reinterpret_cast<const uint8_t*>(cmd) +
                                                  cmd->cmdsize);
    }
    return end;
  }
  return 0;
}
#endif

#if (defined(__linux__) || defined(__ANDROID__)) && !defined(_WIN32) && !defined(__APPLE__)
int phdrCallback(struct dl_phdr_info* info, size_t, void* data) {
  auto* modules = static_cast<std::vector<ModuleInfo>*>(data);
  ModuleInfo module;
  module.path = info->dlpi_name ? info->dlpi_name : "";
  module.name = moduleBasename(module.path);
  if (module.name.empty()) module.name = "main";
  module.base = static_cast<uintptr_t>(info->dlpi_addr);
  uintptr_t end = 0;
  for (int i = 0; i < info->dlpi_phnum; ++i) {
    if (info->dlpi_phdr[i].p_type != PT_LOAD) continue;
    const uintptr_t segEnd =
        module.base + static_cast<uintptr_t>(info->dlpi_phdr[i].p_vaddr) +
        static_cast<uintptr_t>(info->dlpi_phdr[i].p_memsz);
    if (segEnd > end) end = segEnd;
  }
  module.size = end > module.base ? static_cast<size_t>(end - module.base) : 0;
  modules->push_back(std::move(module));
  return 0;
}
#endif

}  // namespace

std::string_view platformName(Platform platform) {
  switch (platform) {
    case Platform::Windows: return "windows";
    case Platform::Android: return "android";
    case Platform::Ios: return "ios";
    case Platform::Linux: return "linux";
    case Platform::MacOs: return "macos";
    case Platform::Unknown: break;
  }
  return "unknown";
}

std::optional<Platform> parsePlatform(std::string_view name) {
  const std::string lower = lowerString(name);
  if (lower == "windows" || lower == "win") return Platform::Windows;
  if (lower == "android") return Platform::Android;
  if (lower == "ios" || lower == "iphone" || lower == "iphoneos") return Platform::Ios;
  if (lower == "linux") return Platform::Linux;
  if (lower == "macos" || lower == "osx" || lower == "darwin") return Platform::MacOs;
  return std::nullopt;
}

std::string moduleBasename(std::string_view path) {
  const size_t slash = path.find_last_of("/\\");
  return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

bool moduleNameEquals(std::string_view a, std::string_view b) {
  if (a.empty() || b.empty()) return false;
  if (a == b) return true;
  return lowerString(a) == lowerString(b);
}

std::vector<ModuleInfo> listLoadedModules() {
  std::vector<ModuleInfo> modules;
#if defined(_WIN32)
  HANDLE snapshot =
      CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
  if (snapshot == INVALID_HANDLE_VALUE) return modules;
  MODULEENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  if (Module32FirstW(snapshot, &entry)) {
    do {
      ModuleInfo module;
      module.path = wideToUtf8(entry.szExePath);
      module.name = moduleBasename(module.path);
      module.base = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
      module.size = entry.modBaseSize;
      modules.push_back(std::move(module));
    } while (Module32NextW(snapshot, &entry));
  }
  CloseHandle(snapshot);
#elif defined(__APPLE__)
  const uint32_t count = _dyld_image_count();
  for (uint32_t i = 0; i < count; ++i) {
    const char* name = _dyld_get_image_name(i);
    const struct mach_header* header = _dyld_get_image_header(i);
    if (!header) continue;
    ModuleInfo module;
    module.path = name ? name : "";
    module.name = moduleBasename(module.path);
    module.base = reinterpret_cast<uintptr_t>(header);
    module.size = machImageSize(header);
    modules.push_back(std::move(module));
  }
#elif defined(__linux__) || defined(__ANDROID__)
  dl_iterate_phdr(phdrCallback, &modules);
#endif
  return modules;
}

uintptr_t stripPointer(uintptr_t pointer) {
#if defined(__APPLE__) && defined(__arm64e__)
  return reinterpret_cast<uintptr_t>(
      ptrauth_strip(reinterpret_cast<void*>(pointer), ptrauth_key_asda));
#else
  return pointer;
#endif
}

uintptr_t makeFunctionPointer(uintptr_t address) {
#if defined(__APPLE__) && defined(__arm64e__)
  return reinterpret_cast<uintptr_t>(ptrauth_sign_unauthenticated(
      reinterpret_cast<void*>(address), ptrauth_key_function_pointer, 0));
#else
  return address;
#endif
}

bool pointerAuthenticationActive() {
#if defined(__APPLE__) && defined(__arm64e__)
  return true;
#else
  return false;
#endif
}

std::optional<ModuleInfo> findLoadedModule(std::string_view name) {
  for (const ModuleInfo& module : listLoadedModules()) {
    if (moduleNameEquals(module.name, name) || moduleNameEquals(module.path, name)) {
      return module;
    }
  }
  return std::nullopt;
}

}  // namespace unitedone
