#include "unitedone/self_process.hpp"

#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/vm_map.h>
#else
#include <cstdlib>
#endif

namespace unitedone {

namespace {

#if !defined(_WIN32) && !defined(__APPLE__)
std::vector<MemoryRegion> readProcMaps(const char* path) {
  std::vector<MemoryRegion> regions;
  std::FILE* file = std::fopen(path, "r");
  if (!file) return regions;
  char line[1024];
  while (std::fgets(line, sizeof(line), file)) {
    unsigned long start = 0;
    unsigned long end = 0;
    char perms[8] = {0};
    if (std::sscanf(line, "%lx-%lx %7s", &start, &end, perms) != 3) continue;
    uint32_t protection = kProtNone;
    if (perms[0] == 'r') protection |= kProtRead;
    if (perms[1] == 'w') protection |= kProtWrite;
    if (perms[2] == 'x') protection |= kProtExec;
    if (protection == kProtNone) continue;
    MemoryRegion region;
    region.start = static_cast<uintptr_t>(start);
    region.end = static_cast<uintptr_t>(end);
    region.protection = protection;
    regions.push_back(region);
  }
  std::fclose(file);
  return regions;
}
#endif

#if defined(_WIN32)
uint32_t protectionFromWindows(DWORD protect, DWORD state) {
  if (state != MEM_COMMIT) return kProtNone;
  if ((protect & PAGE_GUARD) != 0 || (protect & PAGE_NOACCESS) != 0) return kProtNone;
  switch (protect & 0xFF) {
    case PAGE_READONLY:
      return kProtRead;
    case PAGE_READWRITE:
    case PAGE_WRITECOPY:
      return kProtRead | kProtWrite;
    case PAGE_EXECUTE:
      return kProtExec;
    case PAGE_EXECUTE_READ:
      return kProtRead | kProtExec;
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
      return kProtRead | kProtWrite | kProtExec;
    default:
      return kProtNone;
  }
}

std::vector<MemoryRegion> enumerateSelfRegions() {
  std::vector<MemoryRegion> regions;
  uintptr_t address = 0;
  MEMORY_BASIC_INFORMATION info{};
  while (VirtualQuery(reinterpret_cast<LPCVOID>(address), &info, sizeof(info)) != 0) {
    const uintptr_t start = reinterpret_cast<uintptr_t>(info.BaseAddress);
    const uintptr_t end = start + info.RegionSize;
    const uint32_t protection = protectionFromWindows(info.Protect, info.State);
    if (protection != kProtNone) {
      MemoryRegion region;
      region.start = start;
      region.end = end;
      region.protection = protection;
      regions.push_back(region);
    }
    if (end <= address) break;
    address = end;
    if (address == 0) break;
  }
  return regions;
}
#elif defined(__APPLE__)
std::vector<MemoryRegion> enumerateSelfRegions() {
  std::vector<MemoryRegion> regions;
  mach_port_t task = mach_task_self();
  vm_address_t address = 0;
  while (true) {
    vm_size_t size = 0;
    vm_region_basic_info_data_64_t info{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    const kern_return_t kr =
        vm_region_64(task, &address, &size, VM_REGION_BASIC_INFO_64,
                     reinterpret_cast<vm_region_info_t>(&info), &count, &object);
    if (kr != KERN_SUCCESS || size == 0) break;
    uint32_t protection = kProtNone;
    if ((info.protection & VM_PROT_READ) != 0) protection |= kProtRead;
    if ((info.protection & VM_PROT_WRITE) != 0) protection |= kProtWrite;
    if ((info.protection & VM_PROT_EXECUTE) != 0) protection |= kProtExec;
    if (protection != kProtNone) {
      MemoryRegion region;
      region.start = static_cast<uintptr_t>(address);
      region.end = static_cast<uintptr_t>(address + size);
      region.protection = protection;
      regions.push_back(region);
    }
    const vm_address_t next = address + size;
    if (next <= address) break;
    address = next;
  }
  return regions;
}
#else
std::vector<MemoryRegion> enumerateSelfRegions() {
  return readProcMaps("/proc/self/maps");
}
#endif

}  // namespace

std::vector<MemoryRegion> SelfProcess::memoryRegions() const {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto now = std::chrono::steady_clock::now();
  if (!cacheReady_ || now - cacheTime_ > std::chrono::milliseconds(500)) {
    cache_ = enumerateSelfRegions();
    cacheReady_ = true;
    cacheTime_ = now;
  }
  return cache_;
}

bool SelfProcess::regionAllows(uintptr_t address, size_t size, bool forWrite) const {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const MemoryRegion& region : cache_) {
      if (region.contains(address, size)) {
        return forWrite ? region.writable() : region.readable();
      }
    }
  }
  // Region table may be stale (new mappings); refresh once.
  memoryRegions();
  std::lock_guard<std::mutex> lock(mutex_);
  for (const MemoryRegion& region : cache_) {
    if (region.contains(address, size)) {
      return forWrite ? region.writable() : region.readable();
    }
  }
  return false;
}

bool SelfProcess::readMemory(uintptr_t address, void* out, size_t size) const {
  if (size == 0) return true;
  if (address == 0) return false;
#if defined(__APPLE__)
  // vm_read_overwrite reports an error for unmapped/protected pages instead
  // of faulting the process like a raw memcpy would.
  vm_size_t copied = 0;
  const kern_return_t kr = vm_read_overwrite(mach_task_self(), static_cast<vm_address_t>(address),
                                             static_cast<vm_size_t>(size),
                                             reinterpret_cast<vm_address_t>(out), &copied);
  return kr == KERN_SUCCESS && copied == size;
#else
  if (!regionAllows(address, size, false)) return false;
  std::memcpy(out, reinterpret_cast<const void*>(address), size);
  return true;
#endif
}

bool SelfProcess::writeMemory(uintptr_t address, const void* in, size_t size) {
  if (size == 0) return true;
  if (address == 0) return false;
#if defined(__APPLE__)
  if (!regionAllows(address, size, true)) return false;
  const kern_return_t kr = vm_write(mach_task_self(), static_cast<vm_address_t>(address),
                                    reinterpret_cast<vm_offset_t>(in),
                                    static_cast<mach_msg_type_number_t>(size));
  return kr == KERN_SUCCESS;
#else
  if (!regionAllows(address, size, true)) return false;
  std::memcpy(reinterpret_cast<void*>(address), in, size);
  return true;
#endif
}

}  // namespace unitedone
