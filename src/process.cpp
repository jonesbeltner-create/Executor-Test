#include "unitedone/process.hpp"

#include <cstring>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#include "unitedone/android_process.hpp"
#include "unitedone/self_process.hpp"
#include "unitedone/windows_process.hpp"

namespace unitedone {

std::optional<ModuleInfo> Process::module(std::string_view name) const {
  for (const ModuleInfo& info : modules()) {
    if (moduleNameEquals(info.name, name) || moduleNameEquals(info.path, name)) return info;
  }
  return std::nullopt;
}

std::optional<uintptr_t> Process::readPointer(uintptr_t address) const {
  return read<uintptr_t>(address);
}

std::optional<std::string> Process::readBytes(uintptr_t address, size_t size) const {
  if (size == 0) return std::string();
  std::string out(size, '\0');
  if (!readMemory(address, out.data(), size)) return std::nullopt;
  return out;
}

std::optional<std::string> Process::readCString(uintptr_t address, size_t maxLength) const {
  std::string out;
  out.reserve(32);
  for (size_t offset = 0; offset < maxLength; offset += 64) {
    const size_t chunk = (maxLength - offset) < 64 ? (maxLength - offset) : 64;
    std::string buffer(chunk, '\0');
    if (!readMemory(address + offset, buffer.data(), chunk)) {
      // Try a byte-wise tail read in case the string ends near a page boundary.
      for (size_t i = 0; i < chunk; ++i) {
        char ch = 0;
        if (!readMemory(address + offset + i, &ch, 1)) break;
        if (ch == '\0') return out;
        out.push_back(ch);
      }
      return out.empty() ? std::nullopt : std::optional<std::string>(out);
    }
    const size_t nul = buffer.find('\0');
    if (nul != std::string::npos) {
      out.append(buffer.data(), nul);
      return out;
    }
    out.append(buffer);
  }
  return out;
}

bool Process::isReadable(uintptr_t address, size_t length) const {
  for (const MemoryRegion& region : memoryRegions()) {
    if (region.contains(address, length)) return region.readable();
  }
  return false;
}

bool Process::isWritable(uintptr_t address, size_t length) const {
  for (const MemoryRegion& region : memoryRegions()) {
    if (region.contains(address, length)) return region.writable();
  }
  return false;
}

std::optional<MemoryRegion> Process::regionAt(uintptr_t address) const {
  for (const MemoryRegion& region : memoryRegions()) {
    if (region.contains(address, 1)) return region;
  }
  return std::nullopt;
}

namespace {

bool isPrintableName(std::string_view text) {
  if (text.empty() || text.size() > 4096) return false;
  size_t i = 0;
  while (i < text.size()) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c < 0x20 || c == 0x7F) return false;
    if (c < 0x80) {
      ++i;
      continue;
    }
    size_t extra = 0;
    uint32_t codePoint = 0;
    if ((c & 0xE0) == 0xC0) {
      extra = 1;
      codePoint = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      extra = 2;
      codePoint = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      extra = 3;
      codePoint = c & 0x07;
    } else {
      return false;
    }
    if (i + extra >= text.size()) return false;
    for (size_t k = 1; k <= extra; ++k) {
      const unsigned char cc = static_cast<unsigned char>(text[i + k]);
      if ((cc & 0xC0) != 0x80) return false;
      codePoint = (codePoint << 6) | (cc & 0x3F);
    }
    if ((extra == 1 && codePoint < 0x80) || (extra == 2 && codePoint < 0x800) ||
        (extra == 3 && codePoint < 0x10000)) {
      return false;
    }
    if (codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF)) return false;
    i += extra + 1;
  }
  return true;
}

std::optional<std::string> readLibCppString(const Process& process, uintptr_t address,
                                            uintptr_t dataPointerOffset, size_t maxLength) {
  // libc++ alternate layout used by recent Roblox iOS builds (LLVM 18+):
  //   long:  [char* data] [size] [capacity | 1<<63]
  //   short: [chars inline, 22 bytes] [size, bit 7 = is_long]
  // The is_long flag lives in the top bit of the last byte (+0x17).
  if (auto lastByte = process.read<uint8_t>(address + 23)) {
    if ((*lastByte & 0x80u) != 0) {
      auto data = process.read<uintptr_t>(address);
      auto size = process.read<uint64_t>(address + 8);
      if (data && size && *data != 0 && *size != 0 && *size <= maxLength) {
        auto text = process.readBytes(*data, static_cast<size_t>(*size));
        if (text && isPrintableName(*text)) return text;
      }
    } else {
      const size_t size = static_cast<size_t>(*lastByte & 0x7Fu);
      if (size == 0) {
        auto zeroes = process.readBytes(address, 24);
        if (zeroes) {
          bool allZero = true;
          for (const char ch : *zeroes) {
            if (ch != '\0') {
              allZero = false;
              break;
            }
          }
          if (allZero) return std::string();
        }
      } else if (size <= 22) {
        auto text = process.readBytes(address, size);
        if (text && isPrintableName(*text)) return text;
      }
    }
  }
  auto first = process.read<uint8_t>(address);
  if (!first) return std::nullopt;
  const uint8_t byte0 = *first;
  if ((byte0 & 1u) != 0) {
    // Long string: data pointer at +dataPointerOffset, size right after it.
    auto data = process.read<uintptr_t>(address + dataPointerOffset);
    auto size = process.read<uint64_t>(address + dataPointerOffset + sizeof(uintptr_t));
    if (!data || !size || *data == 0 || *size == 0 || *size > maxLength) return std::nullopt;
    auto text = process.readBytes(*data, static_cast<size_t>(*size));
    if (!text || !isPrintableName(*text)) return std::nullopt;
    return text;
  }
  // Short string: size = byte0 >> 1, chars inline at +1.
  const size_t size = static_cast<size_t>(byte0 >> 1);
  if (size > 22) return std::nullopt;
  if (size == 0) {
    // Only treat as an empty short string if the whole object is zeroed;
    // otherwise this is probably a pointer field, not a string.
    auto zeroes = process.readBytes(address, 24);
    if (!zeroes) return std::nullopt;
    for (const char ch : *zeroes) {
      if (ch != '\0') return std::nullopt;
    }
    return std::string();
  }
  auto raw = process.readBytes(address + 1, size + 1);
  if (!raw || raw->back() != '\0') return std::nullopt;
  std::string text = raw->substr(0, size);
  if (!isPrintableName(text)) return std::nullopt;
  return text;
}

std::optional<std::string> readMsvcString(const Process& process, uintptr_t address,
                                          size_t maxLength) {
  auto size = process.read<uint64_t>(address + 0x10);
  auto capacity = process.read<uint64_t>(address + 0x18);
  if (!size || !capacity || *size > maxLength || *capacity < *size) return std::nullopt;
  if (*capacity >= 0x10) {
    if (*size == 0) return std::nullopt;
    auto data = process.read<uintptr_t>(address);
    if (!data || *data == 0) return std::nullopt;
    auto text = process.readBytes(*data, static_cast<size_t>(*size));
    if (!text || !isPrintableName(*text)) return std::nullopt;
    return text;
  }
  if (*size > 15) return std::nullopt;
  if (*size == 0) {
    auto zeroes = process.readBytes(address, 24);
    if (!zeroes) return std::nullopt;
    for (const char ch : *zeroes) {
      if (ch != '\0') return std::nullopt;
    }
    return std::string();
  }
  auto text = process.readBytes(address, static_cast<size_t>(*size));
  if (!text || !isPrintableName(*text)) return std::nullopt;
  return text;
}

}  // namespace

std::optional<std::string> readRobloxString(const Process& process, uintptr_t address,
                                            uintptr_t dataPointerOffset, size_t maxLength) {
  if (address == 0 || !process.isReadable(address, 1)) return std::nullopt;

  if (auto text = readLibCppString(process, address, dataPointerOffset, maxLength)) return text;
  if (auto text = readMsvcString(process, address, maxLength)) return text;

  // Last resort: the field may be a pointer to a string object.
  if (auto object = process.read<uintptr_t>(address); object && *object != 0 &&
                                                         process.isReadable(*object, 1)) {
    if (auto text = readLibCppString(process, *object, dataPointerOffset, maxLength)) return text;
    if (auto text = readMsvcString(process, *object, maxLength)) return text;
  }
  return std::nullopt;
}

int currentProcessId() {
#if defined(_WIN32)
  return _getpid();
#else
  return static_cast<int>(getpid());
#endif
}

Result<std::unique_ptr<Process>> openProcess(int pid) {
  if (pid <= 0 || pid == currentProcessId()) {
    return std::unique_ptr<Process>(std::make_unique<SelfProcess>());
  }
#if defined(_WIN32)
  auto process = WindowsProcess::open(pid);
  if (!process) return Result<std::unique_ptr<Process>>(process.error());
  return std::unique_ptr<Process>(std::move(process.value()));
#elif defined(__APPLE__)
  return Result<std::unique_ptr<Process>>::failure(
      kUnsupported,
      "external process access is not available on iOS/macOS; inject UnitedOne into the game "
      "and attach in-process (pid 0)");
#elif defined(__linux__) || defined(__ANDROID__)
  auto process = AndroidProcess::open(pid);
  if (!process) return Result<std::unique_ptr<Process>>(process.error());
  return std::unique_ptr<Process>(std::move(process.value()));
#else
  return Result<std::unique_ptr<Process>>::failure(
      kUnsupported, "external process access is not implemented on this platform");
#endif
}

}  // namespace unitedone
