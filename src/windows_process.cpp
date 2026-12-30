#include "unitedone/windows_process.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>

#include <cstring>
#endif

namespace unitedone {

#if defined(_WIN32)

namespace {

std::string wideToUtf8(const wchar_t* text) {
  if (!text) return {};
  const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (needed <= 0) return {};
  std::string out(static_cast<size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), needed, nullptr, nullptr);
  if (!out.empty() && out.back() == '\0') out.pop_back();
  return out;
}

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

}  // namespace

WindowsProcess::WindowsProcess(int pid, void* handle) : pid_(pid), handle_(handle) {}

WindowsProcess::~WindowsProcess() {
  if (handle_) CloseHandle(static_cast<HANDLE>(handle_));
}

Result<std::unique_ptr<WindowsProcess>> WindowsProcess::open(int pid) {
  if (pid <= 0) {
    return Result<std::unique_ptr<WindowsProcess>>::failure(kInvalidArgument,
                                                            "pid must be positive");
  }
  HANDLE handle = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION |
                                  PROCESS_QUERY_INFORMATION,
                              FALSE, static_cast<DWORD>(pid));
  if (!handle) {
    return Result<std::unique_ptr<WindowsProcess>>::failure(
        kPermissionDenied,
        "OpenProcess failed for pid " + std::to_string(pid) +
            " (error " + std::to_string(GetLastError()) + ")");
  }
  return std::unique_ptr<WindowsProcess>(new WindowsProcess(pid, handle));
}

bool WindowsProcess::isAlive() const {
  if (!handle_) return false;
  DWORD code = 0;
  return GetExitCodeProcess(static_cast<HANDLE>(handle_), &code) && code == STILL_ACTIVE;
}

bool WindowsProcess::readMemory(uintptr_t address, void* out, size_t size) const {
  if (size == 0) return true;
  if (!handle_ || address == 0) return false;
  SIZE_T got = 0;
  return ReadProcessMemory(static_cast<HANDLE>(handle_), reinterpret_cast<LPCVOID>(address), out,
                           size, &got) &&
         got == size;
}

bool WindowsProcess::writeMemory(uintptr_t address, const void* in, size_t size) {
  if (size == 0) return true;
  if (!handle_ || address == 0) return false;
  SIZE_T wrote = 0;
  return WriteProcessMemory(static_cast<HANDLE>(handle_), reinterpret_cast<LPVOID>(address), in,
                            size, &wrote) &&
         wrote == size;
}

std::vector<MemoryRegion> WindowsProcess::memoryRegions() const {
  std::vector<MemoryRegion> regions;
  if (!handle_) return regions;
  uintptr_t address = 0;
  MEMORY_BASIC_INFORMATION info{};
  while (VirtualQueryEx(static_cast<HANDLE>(handle_), reinterpret_cast<LPCVOID>(address), &info,
                        sizeof(info)) != 0) {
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

std::vector<ModuleInfo> WindowsProcess::modules() const {
  std::vector<ModuleInfo> modules;
  HANDLE snapshot =
      CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, static_cast<DWORD>(pid_));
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
  return modules;
}

#else  // !_WIN32

WindowsProcess::WindowsProcess(int pid, void* handle) : pid_(pid), handle_(handle) {}
WindowsProcess::~WindowsProcess() = default;

Result<std::unique_ptr<WindowsProcess>> WindowsProcess::open(int pid) {
  (void)pid;
  return Result<std::unique_ptr<WindowsProcess>>::failure(
      kUnsupported, "WindowsProcess is only available on Windows hosts");
}

bool WindowsProcess::isAlive() const { return false; }
bool WindowsProcess::readMemory(uintptr_t, void*, size_t) const { return false; }
bool WindowsProcess::writeMemory(uintptr_t, const void*, size_t) { return false; }
std::vector<MemoryRegion> WindowsProcess::memoryRegions() const { return {}; }
std::vector<ModuleInfo> WindowsProcess::modules() const { return {}; }

#endif

}  // namespace unitedone
