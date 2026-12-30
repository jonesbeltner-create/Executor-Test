#include "unitedone/android_process.hpp"

#include <cstdio>
#include <cstring>

#if defined(__linux__) || defined(__ANDROID__)
#include <cerrno>
#include <fcntl.h>
#include <signal.h>
#include <sys/uio.h>
#include <unistd.h>
#endif

namespace unitedone {

#if defined(__linux__) || defined(__ANDROID__)

namespace {

struct MapEntry {
  uintptr_t start = 0;
  uintptr_t end = 0;
  uint64_t offset = 0;
  std::string perms;
  std::string path;
};

std::vector<MapEntry> readMaps(int pid) {
  std::vector<MapEntry> entries;
  const std::string mapsPath = "/proc/" + std::to_string(pid) + "/maps";
  std::FILE* file = std::fopen(mapsPath.c_str(), "r");
  if (!file) return entries;
  char line[2048];
  while (std::fgets(line, sizeof(line), file)) {
    MapEntry entry;
    unsigned long start = 0;
    unsigned long end = 0;
    unsigned long long offset = 0;
    char perms[8] = {0};
    char dev[16] = {0};
    unsigned long inode = 0;
    const int consumed =
        std::sscanf(line, "%lx-%lx %7s %llx %15s %lu", &start, &end, perms, &offset, dev, &inode);
    if (consumed < 5) continue;
    entry.start = static_cast<uintptr_t>(start);
    entry.end = static_cast<uintptr_t>(end);
    entry.offset = static_cast<uint64_t>(offset);
    entry.perms = perms;
    // Path is the remainder after the inode column.
    if (consumed == 6) {
      const char* cursor = line;
      int fields = 0;
      while (*cursor && fields < 5) {
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        if (*cursor == '\0') break;
        while (*cursor && *cursor != ' ' && *cursor != '\t' && *cursor != '\n') ++cursor;
        ++fields;
      }
      while (*cursor == ' ' || *cursor == '\t') ++cursor;
      std::string path(cursor);
      while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
      entry.path = std::move(path);
    }
    entries.push_back(std::move(entry));
  }
  std::fclose(file);
  return entries;
}

uint32_t protectionFromPerms(const std::string& perms) {
  uint32_t protection = kProtNone;
  if (perms.size() > 0 && perms[0] == 'r') protection |= kProtRead;
  if (perms.size() > 1 && perms[1] == 'w') protection |= kProtWrite;
  if (perms.size() > 2 && perms[2] == 'x') protection |= kProtExec;
  return protection;
}

}  // namespace

AndroidProcess::AndroidProcess(int pid) : pid_(pid) {
  const std::string memPath = "/proc/" + std::to_string(pid_) + "/mem";
  memFd_ = ::open(memPath.c_str(), O_RDWR | O_CLOEXEC);
  if (memFd_ < 0) memFd_ = ::open(memPath.c_str(), O_RDONLY | O_CLOEXEC);
}

AndroidProcess::~AndroidProcess() {
  if (memFd_ >= 0) ::close(memFd_);
}

Result<std::unique_ptr<AndroidProcess>> AndroidProcess::open(int pid) {
  if (pid <= 0) {
    return Result<std::unique_ptr<AndroidProcess>>::failure(kInvalidArgument,
                                                            "pid must be positive");
  }
  if (::kill(pid, 0) != 0 && errno != EPERM) {
    return Result<std::unique_ptr<AndroidProcess>>::failure(
        kNotFound, "process " + std::to_string(pid) + " does not exist");
  }
  auto process = std::make_unique<AndroidProcess>(pid);
  if (process->memFd_ < 0) {
    return Result<std::unique_ptr<AndroidProcess>>::failure(
        kPermissionDenied, "cannot open /proc/" + std::to_string(pid) +
                               "/mem (root or an injected library is required)");
  }
  return process;
}

bool AndroidProcess::isAlive() const {
  return pid_ > 0 && (::kill(pid_, 0) == 0 || errno == EPERM);
}

bool AndroidProcess::readProcMem(uintptr_t address, void* out, size_t size) const {
  if (memFd_ < 0) return false;
  auto* cursor = static_cast<uint8_t*>(out);
  size_t remaining = size;
  uintptr_t offset = address;
  while (remaining > 0) {
    const ssize_t got = ::pread(memFd_, cursor, remaining, static_cast<off_t>(offset));
    if (got <= 0) return false;
    cursor += got;
    remaining -= static_cast<size_t>(got);
    offset += static_cast<uintptr_t>(got);
  }
  return true;
}

bool AndroidProcess::writeProcMem(uintptr_t address, const void* in, size_t size) {
  if (memFd_ < 0) return false;
  const auto* cursor = static_cast<const uint8_t*>(in);
  size_t remaining = size;
  uintptr_t offset = address;
  while (remaining > 0) {
    const ssize_t wrote = ::pwrite(memFd_, cursor, remaining, static_cast<off_t>(offset));
    if (wrote <= 0) return false;
    cursor += wrote;
    remaining -= static_cast<size_t>(wrote);
    offset += static_cast<uintptr_t>(wrote);
  }
  return true;
}

bool AndroidProcess::readMemory(uintptr_t address, void* out, size_t size) const {
  if (size == 0) return true;
  if (address == 0) return false;
  struct iovec local{};
  local.iov_base = out;
  local.iov_len = size;
  struct iovec remote{};
  remote.iov_base = reinterpret_cast<void*>(address);
  remote.iov_len = size;
  const ssize_t got = ::process_vm_readv(pid_, &local, 1, &remote, 1, 0);
  if (got == static_cast<ssize_t>(size)) return true;
  return readProcMem(address, out, size);
}

bool AndroidProcess::writeMemory(uintptr_t address, const void* in, size_t size) {
  if (size == 0) return true;
  if (address == 0) return false;
  struct iovec local{};
  local.iov_base = const_cast<void*>(in);
  local.iov_len = size;
  struct iovec remote{};
  remote.iov_base = reinterpret_cast<void*>(address);
  remote.iov_len = size;
  const ssize_t wrote = ::process_vm_writev(pid_, &local, 1, &remote, 1, 0);
  if (wrote == static_cast<ssize_t>(size)) return true;
  return writeProcMem(address, in, size);
}

std::vector<MemoryRegion> AndroidProcess::memoryRegions() const {
  std::vector<MemoryRegion> regions;
  for (const MapEntry& entry : readMaps(pid_)) {
    MemoryRegion region;
    region.start = entry.start;
    region.end = entry.end;
    region.protection = protectionFromPerms(entry.perms);
    regions.push_back(region);
  }
  return regions;
}

std::vector<ModuleInfo> AndroidProcess::modulesFromMaps() const {
  struct Accumulator {
    ModuleInfo info;
    bool seen = false;
  };
  std::vector<Accumulator> ordered;
  for (const MapEntry& entry : readMaps(pid_)) {
    if (entry.path.empty() || entry.path[0] != '/') continue;
    const std::string name = moduleBasename(entry.path);
    if (name.empty()) continue;
    bool found = false;
    for (Accumulator& acc : ordered) {
      if (acc.info.path == entry.path) {
        if (!acc.seen || entry.start < acc.info.base) acc.info.base = entry.start;
        if (entry.end > acc.info.base + acc.info.size) {
          acc.info.size = static_cast<size_t>(entry.end - acc.info.base);
        }
        acc.seen = true;
        found = true;
        break;
      }
    }
    if (!found) {
      Accumulator acc;
      acc.info.name = name;
      acc.info.path = entry.path;
      acc.info.base = entry.start;
      acc.info.size = static_cast<size_t>(entry.end - entry.start);
      acc.seen = true;
      ordered.push_back(std::move(acc));
    }
  }
  std::vector<ModuleInfo> modules;
  modules.reserve(ordered.size());
  for (Accumulator& acc : ordered) modules.push_back(std::move(acc.info));
  return modules;
}

std::vector<ModuleInfo> AndroidProcess::modules() const {
  return modulesFromMaps();
}

std::optional<ModuleInfo> AndroidProcess::module(std::string_view name) const {
  std::optional<ModuleInfo> found;
  for (const ModuleInfo& info : modulesFromMaps()) {
    if (moduleNameEquals(info.name, name) || moduleNameEquals(info.path, name)) {
      if (!found || info.base < found->base) found = info;
    }
  }
  return found;
}

#else  // !(__linux__ || __ANDROID__)

AndroidProcess::AndroidProcess(int pid) : pid_(pid) {}
AndroidProcess::~AndroidProcess() = default;

Result<std::unique_ptr<AndroidProcess>> AndroidProcess::open(int pid) {
  (void)pid;
  return Result<std::unique_ptr<AndroidProcess>>::failure(
      kUnsupported, "AndroidProcess is only available on Android/Linux hosts");
}

bool AndroidProcess::isAlive() const { return false; }

bool AndroidProcess::readMemory(uintptr_t, void*, size_t) const { return false; }
bool AndroidProcess::writeMemory(uintptr_t, const void*, size_t) { return false; }

std::vector<MemoryRegion> AndroidProcess::memoryRegions() const { return {}; }
std::vector<ModuleInfo> AndroidProcess::modules() const { return {}; }
std::optional<ModuleInfo> AndroidProcess::module(std::string_view) const { return std::nullopt; }

#endif

}  // namespace unitedone
