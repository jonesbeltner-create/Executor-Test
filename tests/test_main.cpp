#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "unitedone/bytecode.hpp"
#include "unitedone/c_api.h"
#include "unitedone/luau_compiler.hpp"
#include "unitedone/local_server.hpp"
#include "unitedone/game.hpp"
#include "unitedone/json.hpp"
#include "unitedone/offsets.hpp"
#include "unitedone/offsets_pc_0_751_0.hpp"
#include "unitedone/platform.hpp"
#include "unitedone/process.hpp"
#include "unitedone/self_process.hpp"
#include "unitedone/android_process.hpp"
#include "unitedone/windows_process.hpp"
#include "unitedone/executor/environment.hpp"
#include "unitedone/executor/luau_crypto.hpp"
#include "unitedone/executor/luau_env.hpp"
#include "unitedone/executor/luau_gc.hpp"
#include "unitedone/executor/filesystem.hpp"
#include "unitedone/executor/script_engine.hpp"
#include "unitedone/executor/vm_dispatch.hpp"

using namespace unitedone;

namespace {

int gFailures = 0;
int gChecks = 0;

#define CHECK(cond)                                                          \
  do {                                                                       \
    ++gChecks;                                                               \
    if (!(cond)) {                                                           \
      ++gFailures;                                                           \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
      std::fflush(stdout);                                                   \
    }                                                                        \
  } while (0)

#define CHECK_EQ(a, b)                                                       \
  do {                                                                       \
    ++gChecks;                                                               \
    const auto& _va = (a);                                                   \
    const auto& _vb = (b);                                                   \
    if (!(_va == _vb)) {                                                     \
      ++gFailures;                                                           \
      std::printf("FAIL %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b);     \
      std::fflush(stdout);                                                   \
    }                                                                        \
  } while (0)
struct BytecodeWriter {
  std::string out;

  void u8(uint8_t v) { out.push_back(static_cast<char>(v)); }
  void u32(uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
  }
  void varint(uint32_t v) {
    do {
      uint8_t byte = static_cast<uint8_t>(v & 0x7F);
      v >>= 7;
      if (v) byte |= 0x80;
      out.push_back(static_cast<char>(byte));
    } while (v);
  }
  void bytes(const char* data, size_t count) { out.append(data, count); }
};

// Builds a complete Luau chunk (one proto, every constant kind) for the given
// bytecode version, following the upstream lvmload.cpp layout.
std::string makeLuauChunk(uint8_t version, const std::vector<uint32_t>& code, bool withDebug) {
  BytecodeWriter w;
  w.u8(version);
  if (version >= 4) w.u8(version >= 5 ? 3 : 1);
  w.varint(1);
  w.varint(4);
  w.bytes("main", 4);
  if (version >= 5) w.u8(0);  // userdata remap table terminator (types version 3)
  w.varint(1);
  w.u8(8);  // maxstacksize
  w.u8(2);  // numparams
  w.u8(1);  // nups
  w.u8(0);  // is_vararg
  if (version >= 4) {
    w.u8(0);                           // flags
    w.u8(4);                           // typesize = 2 + numparams
    w.bytes("\x05\x02\x0f\x0f", 4);    // FUNCTION, numparams, ANY, ANY
  }
  w.varint(static_cast<uint32_t>(code.size()));
  for (uint32_t insn : code) w.u32(insn);
  w.varint(version >= 4 ? 8 : 7);
  w.u8(0);                                                   // nil
  w.u8(1); w.u8(1);                                          // boolean
  w.u8(2); w.bytes("\0\0\0\0\0\0\xf0\x3f", 8);               // number 1.0
  w.u8(3); w.varint(1);                                      // string
  w.u8(4); w.u32(0x00010002u);                               // import
  w.u8(5); w.varint(2); w.varint(1); w.varint(2);            // table
  w.u8(6); w.varint(0);                                      // closure
  if (version >= 4) {
    w.u8(7);
    w.bytes("\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 16);  // vector
  }
  w.varint(0);   // sizep
  w.varint(10);  // linedefined
  w.varint(1);   // debugname -> strings[0]
  if (withDebug) {
    w.u8(1);  // lineinfo
    w.u8(0);  // linegaplog2 = 0 -> sizecode intervals
    for (size_t i = 0; i < code.size(); ++i) w.u8(0);
    for (size_t i = 0; i < code.size(); ++i) w.u32(10);
    w.u8(1);  // debuginfo
    w.varint(1);
    w.varint(1); w.varint(0); w.varint(static_cast<uint32_t>(code.size())); w.u8(0);
    w.varint(1);
    w.varint(1);
  } else {
    w.u8(0);
    w.u8(0);
  }
  w.varint(0);  // mainid
  return w.out;
}


void testOffsetsBuiltin() {
  OffsetTable table = OffsetTable::builtinPc();
  CHECK_EQ(table.size(), offsets::pc_0_751_0::kSeedCount);
  CHECK_EQ(table.channel(), std::string("0.751.0.7511608"));
  CHECK_EQ(table.hash(), std::string("version-dad5a61e875c45b3"));
  CHECK_EQ(table.platform(), std::string("windows"));
  CHECK_EQ(table.moduleName(), std::string("RobloxPlayerBeta.dll"));
  CHECK_EQ(table.find("DataModel.Children").value_or(0), 0x70ull);
  CHECK_EQ(table.find("Instance.Name").value_or(0), 0x68ull);
  CHECK_EQ(table.find("Instance.NameString").value_or(0), 0x8ull);
  CHECK_EQ(table.find("FakeDataModel.RealDataModel").value_or(0), 0x1f8ull);
  CHECK_EQ(table.find("Luau.luau_load").value_or(0), 0x24e5d10ull);
  CHECK_EQ(table.find("Luau.lua_resume").value_or(0), 0x2547780ull);
  CHECK_EQ(table.find("ReflectionType.Max").value_or(0), 0x69ull);
  CHECK_EQ(table.find("Instance.DescriptorType.Property").value_or(99), 0ull);
  CHECK_EQ(table.find("Instance.DescriptorType.Callback").value_or(99), 4ull);
  CHECK_EQ(table.find("Hyperion.cfg.ByteShift").value_or(0), 15ull);
  CHECK_EQ(table.find("Hyperion.cfg.PageSize").value_or(0), 0x1000ull);
  CHECK_EQ(table.find("LiveChannel").has_value(), true);
  CHECK_EQ(table.find("Luau.lua_newthread").has_value(), false);

  const uintptr_t mainBase = 0x10000000;
  const uintptr_t hyperionBase = 0x30000000;
  CHECK_EQ(table.resolve("FakeDataModel.Pointer", mainBase, hyperionBase).value_or(0),
           mainBase + 0x940f410);
  CHECK_EQ(table.resolve("Hyperion.cfg.address", mainBase, hyperionBase).value_or(0),
           hyperionBase + 0x191da0);
  CHECK_EQ(table.resolve("DataModel.Children", mainBase, hyperionBase).value_or(0),
           static_cast<uintptr_t>(0x70));
  CHECK(!table.resolve("LiveChannel", mainBase, hyperionBase).has_value());
  const std::array<std::string_view, 2> requiredPaths = {"DataModel.Children", "Nope.Missing"};
  CHECK_EQ(table.missing(requiredPaths).size(), 1u);
  CHECK_EQ(table.entry("FakeDataModel.Pointer")->kind, OffsetKind::Rva);
  CHECK_EQ(table.entry("Hyperion.cfg.address")->kind, OffsetKind::HyperionRva);
  CHECK_EQ(table.entry("DataModel.Children")->kind, OffsetKind::Offset);
  CHECK_EQ(table.entry("LiveChannel")->kind, OffsetKind::String);
}

void testOffsetsJsonRoundTrip() {
  OffsetTable builtin = OffsetTable::builtinPc();
  auto parsed = OffsetTable::fromJson(builtin.toJson());
  CHECK(parsed.ok());
  if (!parsed.ok()) return;
  CHECK_EQ(parsed.value().size(), builtin.size());
  CHECK_EQ(parsed.value().channel(), builtin.channel());
  CHECK_EQ(parsed.value().hash(), builtin.hash());
  CHECK_EQ(parsed.value().find("FakeDataModel.Pointer").value_or(0), 0x940f410ull);
  CHECK_EQ(parsed.value().find("Hyperion.cfg.address").value_or(0), 0x191da0ull);
  CHECK_EQ(parsed.value().find("DataModel.Children").value_or(0), 0x70ull);
  CHECK_EQ(parsed.value().entry("FakeDataModel.Pointer")->kind, OffsetKind::Rva);
  CHECK_EQ(parsed.value().entry("Hyperion.cfg.address")->kind, OffsetKind::HyperionRva);
  CHECK_EQ(parsed.value().entry("DataModel.Children")->kind, OffsetKind::Offset);
  CHECK_EQ(parsed.value().entry("LiveChannel")->text, std::string("0.751.0.7511608"));
}

void testOffsetsMobileOverride() {
  OffsetTable table = OffsetTable::builtinPc();
  const char* iosSet = R"({
    "schema": "unitedone.offsets/1",
    "platform": "ios",
    "module": "RobloxLib",
    "hyperion_module": "RobloxLib",
    "channel": "0.751.0.7511608",
    "hash": "version-ios-test",
    "entries": {
      "DataModel.Children": 120,
      "FakeDataModel.Pointer": {"kind": "rva", "value": 12345},
      "Luau.lua_newthread": {"kind": "rva", "value": 54321},
      "ScriptContext.GlobalState": {"kind": "offset", "value": 448},
      "LiveHash": "version-ios-test"
    }
  })";
  auto status = table.applyJson(iosSet);
  CHECK(status.ok());
  CHECK_EQ(table.platform(), std::string("ios"));
  CHECK_EQ(table.moduleName(), std::string("RobloxLib"));
  CHECK_EQ(table.find("DataModel.Children").value_or(0), 120ull);
  CHECK_EQ(table.resolve("FakeDataModel.Pointer", 0x1000, 0x2000).value_or(0),
           static_cast<uintptr_t>(0x1000 + 12345));
  CHECK_EQ(table.resolve("Luau.lua_newthread", 0x1000, 0x2000).value_or(0),
           static_cast<uintptr_t>(0x1000 + 54321));
  CHECK_EQ(table.find("ScriptContext.GlobalState").value_or(0), 448ull);
  CHECK_EQ(table.hash(), std::string("version-ios-test"));
  CHECK_EQ(table.overriddenCount(), 5u);
  CHECK(table.entry("Luau.lua_newthread") != nullptr);
  if (table.entry("Luau.lua_newthread")) {
    CHECK_EQ(table.entry("Luau.lua_newthread")->kind, OffsetKind::Rva);
  }
  CHECK(table.entry("ScriptContext.GlobalState") != nullptr);
  if (table.entry("ScriptContext.GlobalState")) {
    CHECK_EQ(table.entry("ScriptContext.GlobalState")->kind, OffsetKind::Offset);
  }

  // An Android set must not inherit iOS values (different binary, different RVAs).
  auto androidStatus = table.applyJson(R"({
    "platform": "android",
    "module": "libroblox.so",
    "hyperion_module": "libroblox.so",
    "entries": {"DataModel.Children": 112}
  })");
  CHECK(androidStatus.ok());
  CHECK_EQ(table.platform(), std::string("android"));
  CHECK_EQ(table.moduleName(), std::string("libroblox.so"));
  CHECK_EQ(table.find("DataModel.Children").value_or(0), 112ull);
  CHECK(!table.contains("FakeDataModel.Pointer"));
  CHECK_EQ(table.size(), 1u);

  // Same-platform overrides still merge into the existing table.
  auto samePlatform = table.applyJson(R"({"entries": {"DataModel.PlaceId": 200}})");
  CHECK(samePlatform.ok());
  CHECK_EQ(table.find("DataModel.Children").value_or(0), 112ull);
  CHECK_EQ(table.find("DataModel.PlaceId").value_or(0), 200ull);
  CHECK_EQ(table.size(), 2u);

  OffsetTable fresh;
  auto unknown = fresh.applyJson(R"({"entries": {"Unknown.Path": 5}})");
  CHECK(!unknown.ok());
  CHECK_EQ(unknown.error().code, static_cast<int>(kInvalidOffsets));
  auto badSchema = fresh.applyJson(R"({"schema": "other/2", "entries": {}})");
  CHECK(!badSchema.ok());
  auto badKind = fresh.applyJson(R"({"entries": {"X.Y": {"kind": "weird", "value": 1}}})");
  CHECK(!badKind.ok());
  auto invalid = OffsetTable::fromJson("{not json");
  CHECK(!invalid.ok());
  CHECK_EQ(invalid.error().code, static_cast<int>(kInvalidJson));
}

void testJson() {
  auto parsed = Json::parse(R"({"a": 1, "b": [true, null, "x\n"], "c": {"d": 0x}}})");
  CHECK(!parsed.ok());
  auto good = Json::parse(R"({"a": 1, "b": [true, null, "x\n"], "c": {"d": 2.5}})");
  CHECK(good.ok());
  if (!good.ok()) return;
  const Json& doc = good.value();
  CHECK_EQ(doc.find("a")->asUint(), 1ull);
  CHECK(doc.find("a")->isInteger());
  CHECK_EQ(doc.find("b")->items().size(), 3u);
  CHECK(doc.find("b")->items()[0].asBool());
  CHECK(doc.find("b")->items()[1].isNull());
  CHECK_EQ(doc.find("b")->items()[2].asString(), std::string("x\n"));
  CHECK_EQ(doc.find("c")->find("d")->asDouble(), 2.5);
  auto round = Json::parse(doc.dump(2));
  CHECK(round.ok());
  if (round.ok()) CHECK_EQ(round.value().dump(0), doc.dump(0));
  CHECK(!Json::parse("[1, 2").ok());
  CHECK(!Json::parse("{\"a\": }").ok());
}

void testPlatformModules() {
  CHECK_EQ(platformName(Platform::Ios), std::string_view("ios"));
  CHECK_EQ(platformName(Platform::Android), std::string_view("android"));
  CHECK_EQ(parsePlatform("IOS").value_or(Platform::Unknown), Platform::Ios);
  CHECK(!parsePlatform("plan9").has_value());
  CHECK_EQ(hostPlatform(), hostPlatform());

  CHECK_EQ(moduleBasename("/data/app/lib/arm64/libroblox.so"), std::string("libroblox.so"));
  CHECK_EQ(moduleBasename("C:\\Windows\\System32\\kernel32.dll"), std::string("kernel32.dll"));
  CHECK(moduleNameEquals("RobloxPlayer", "robloxplayer"));
  CHECK(!moduleNameEquals("", ""));

  const auto modules = listLoadedModules();
  CHECK(!modules.empty());
  if (!modules.empty()) {
    const ModuleInfo& first = modules.front();
    CHECK(first.base != 0);
    auto found = findLoadedModule(first.name);
    CHECK(found.has_value());
    if (found) CHECK_EQ(found->base, first.base);
  }
#if defined(_WIN32)
  auto kernel = findLoadedModule("kernel32.dll");
  CHECK(kernel.has_value());
  if (kernel) CHECK(kernel->base != 0);
#endif
}

void testSelfProcess() {
  SelfProcess self;
  CHECK(self.isSelf());
  CHECK(self.isAlive());
  CHECK_EQ(self.platform(), hostPlatform());

  int value = 0x12345678;
  auto read = self.read<int>(reinterpret_cast<uintptr_t>(&value));
  CHECK(read.has_value());
  if (read) CHECK_EQ(*read, 0x12345678);

  CHECK(self.write<int>(reinterpret_cast<uintptr_t>(&value), 0x0BADF00D));
  CHECK_EQ(value, 0x0BADF00D);

  char text[] = "real-memory-string";
  auto cstring = self.readCString(reinterpret_cast<uintptr_t>(text));
  CHECK(cstring.has_value());
  if (cstring) CHECK_EQ(*cstring, std::string("real-memory-string"));

  CHECK(self.isReadable(reinterpret_cast<uintptr_t>(&value), sizeof(value)));
  CHECK(self.isWritable(reinterpret_cast<uintptr_t>(&value), sizeof(value)));
  CHECK(!self.isReadable(0x10, 1));
  auto region = self.regionAt(reinterpret_cast<uintptr_t>(&value));
  CHECK(region.has_value());
  if (region) CHECK(region->readable());

  const auto regions = self.memoryRegions();
  CHECK(!regions.empty());
  bool foundValueRegion = false;
  for (const MemoryRegion& r : regions) {
    if (r.contains(reinterpret_cast<uintptr_t>(&value), sizeof(value))) foundValueRegion = true;
  }
  CHECK(foundValueRegion);

  const auto modules = self.modules();
  CHECK(!modules.empty());
}

void testExternalProcessBackend() {
#if defined(_WIN32)
  const int pid = currentProcessId();
  auto process = WindowsProcess::open(pid);
  CHECK(process.ok());
  if (!process.ok()) return;
  int value = 1234;
  CHECK(process.value()->isAlive());
  CHECK(process.value()->readMemory(reinterpret_cast<uintptr_t>(&value), &value, sizeof(value)));
  CHECK_EQ(value, 1234);
  const int replacement = 4321;
  CHECK(process.value()->writeMemory(reinterpret_cast<uintptr_t>(&value), &replacement,
                                     sizeof(replacement)));
  CHECK_EQ(value, 4321);
  CHECK(!process.value()->memoryRegions().empty());
  const auto modules = process.value()->modules();
  CHECK(!modules.empty());
  CHECK(process.value()->module(modules.front().name).has_value());

  auto missing = WindowsProcess::open(0x7FFFFFF0);
  CHECK(!missing.ok());
#elif defined(__linux__)
  const int pid = currentProcessId();
  auto process = AndroidProcess::open(pid);
  CHECK(process.ok());
  if (!process.ok()) return;
  int value = 1234;
  CHECK(process.value()->isAlive());
  CHECK(process.value()->readMemory(reinterpret_cast<uintptr_t>(&value), &value, sizeof(value)));
  CHECK_EQ(value, 1234);
  const int replacement = 4321;
  CHECK(process.value()->writeMemory(reinterpret_cast<uintptr_t>(&value), &replacement,
                                     sizeof(replacement)));
  CHECK_EQ(value, 4321);
  CHECK(!process.value()->memoryRegions().empty());
  CHECK(!process.value()->modules().empty());
#endif

  auto self = openProcess(0);
  CHECK(self.ok());
  if (self.ok()) CHECK(self.value()->isSelf());
  auto selfByPid = openProcess(currentProcessId());
  CHECK(selfByPid.ok());
  if (selfByPid.ok()) CHECK(selfByPid.value()->isSelf());
}

void testReadRobloxString() {
  SelfProcess self;

  // libc++ long layout: [cap<<1|1] [char* data] [size]
  struct alignas(8) LibCppString {
    uint64_t header;
    const char* data;
    uint64_t size;
  };
  char longText[] = "Workspace";
  LibCppString longString{(static_cast<uint64_t>(sizeof(longText)) << 1) | 1ull, longText,
                          std::strlen(longText)};
  auto longRead =
      readRobloxString(self, reinterpret_cast<uintptr_t>(&longString), 8);
  CHECK(longRead.has_value());
  if (longRead) CHECK_EQ(*longRead, std::string("Workspace"));

  // libc++ short layout: [size<<1] [chars...]
  struct alignas(8) ShortString {
    uint8_t bytes[24];
  };
  ShortString shortString{};
  const char* shortText = "Baseplate";
  shortString.bytes[0] = static_cast<uint8_t>(std::strlen(shortText) << 1);
  std::memcpy(shortString.bytes + 1, shortText, std::strlen(shortText));
  auto shortRead = readRobloxString(self, reinterpret_cast<uintptr_t>(&shortString), 8);
  CHECK(shortRead.has_value());
  if (shortRead) CHECK_EQ(*shortRead, std::string("Baseplate"));

  // MSVC heap layout: [char* data] ... [size @0x10] [capacity @0x18]
  struct alignas(8) MsvcString {
    const char* data;
    uint64_t padding;
    uint64_t size;
    uint64_t capacity;
  };
  char msvcText[] = "ReplicatedStorage";
  MsvcString msvcString{msvcText, 0, std::strlen(msvcText), 32};
  auto msvcRead = readRobloxString(self, reinterpret_cast<uintptr_t>(&msvcString), 8);
  CHECK(msvcRead.has_value());
  if (msvcRead) CHECK_EQ(*msvcRead, std::string("ReplicatedStorage"));

  // MSVC SSO layout.
  struct alignas(8) MsvcSsoString {
    char buffer[16];
    uint64_t size;
    uint64_t capacity;
  };
  MsvcSsoString sso{};
  const char* ssoText = "Players";
  std::memcpy(sso.buffer, ssoText, std::strlen(ssoText));
  sso.size = std::strlen(ssoText);
  sso.capacity = 15;
  auto ssoRead = readRobloxString(self, reinterpret_cast<uintptr_t>(&sso), 8);
  CHECK(ssoRead.has_value());
  if (ssoRead) CHECK_EQ(*ssoRead, std::string("Players"));

  // Pointer-to-string fallback (field holds a pointer to the string object).
  struct alignas(16) PointerField {
    const void* pointer;
    uint64_t zero1;
    uint64_t zero2;
  } field{&longString, 0, 0};
  auto pointerRead = readRobloxString(self, reinterpret_cast<uintptr_t>(&field), 8);
  CHECK(pointerRead.has_value());
  if (pointerRead) CHECK_EQ(*pointerRead, std::string("Workspace"));

  // libc++ alternate layout (LLVM 18+, Roblox iOS): is_long flag in bit 7 of
  // byte +0x17; long: data@+0, size@+8; short: chars@+0, size in last byte.
  struct alignas(8) NewLibCppShort {
    char data[23];
    uint8_t size;
  };
  NewLibCppShort newShort{};
  const char* newShortText = "Script Context";
  std::memcpy(newShort.data, newShortText, std::strlen(newShortText));
  newShort.size = static_cast<uint8_t>(std::strlen(newShortText));
  auto newShortRead = readRobloxString(self, reinterpret_cast<uintptr_t>(&newShort), 0);
  CHECK(newShortRead.has_value());
  if (newShortRead) CHECK_EQ(*newShortRead, std::string("Script Context"));

  struct alignas(8) NewLibCppLong {
    const char* data;
    uint64_t size;
    uint64_t capacity;
  };
  char newLongText[] = "NonReplicatedCSGDictionaryService";
  NewLibCppLong newLong{newLongText, std::strlen(newLongText),
                        (static_cast<uint64_t>(std::strlen(newLongText)) + 1) | (1ull << 63)};
  auto newLongRead = readRobloxString(self, reinterpret_cast<uintptr_t>(&newLong), 0);
  CHECK(newLongRead.has_value());
  if (newLongRead) CHECK_EQ(*newLongRead, std::string("NonReplicatedCSGDictionaryService"));

  CHECK(!readRobloxString(self, 0, 8).has_value());
  CHECK(!readRobloxString(self, 0x10, 8).has_value());
}

void testGameAttachRealFailure() {
  SelfProcess self;
  const std::string host(platformName(hostPlatform()));

  // Offset set whose platform matches the host, but Roblox is not loaded here.
  OffsetTable hostTable = OffsetTable::builtinPc();
  if (host != "windows") {
    CHECK(hostTable.applyJson("{\"platform\": \"" + host + "\"}").ok());
  }
  auto attached = Game::attach(self, hostTable);
  CHECK(!attached.ok());
  CHECK_EQ(attached.error().code, static_cast<int>(kModuleNotFound));
  CHECK(attached.error().message.find("RobloxPlayerBeta.dll") != std::string::npos);

  // An offset set for another platform must be rejected before touching memory.
  const std::string otherPlatform = host == "ios" ? "android" : "ios";
  const std::string otherModule = otherPlatform == "ios" ? "RobloxLib" : "libroblox.so";
  OffsetTable otherTable = OffsetTable::builtinPc();
  CHECK(otherTable
            .applyJson("{\"platform\": \"" + otherPlatform + "\", \"module\": \"" + otherModule +
                       "\", \"hyperion_module\": \"" + otherModule +
                       "\", \"entries\": {\"DataModel.Children\": 120}}")
            .ok());
  auto mismatch = Game::attach(self, otherTable);
  CHECK(!mismatch.ok());
  if (!mismatch.ok()) {
    CHECK_EQ(mismatch.error().code, static_cast<int>(kInvalidOffsets));
    CHECK(mismatch.error().message.find("targets platform '" + otherPlatform + "'") !=
          std::string::npos);
    CHECK(mismatch.error().message.find("'" + host + "'") != std::string::npos);
  }

  // With the mismatch explicitly allowed, it falls through to module lookup.
  GameOptions permissive;
  permissive.allowPlatformMismatch = true;
  auto otherPermissive = Game::attach(self, otherTable, permissive);
  CHECK(!otherPermissive.ok());
  if (!otherPermissive.ok()) {
    CHECK_EQ(otherPermissive.error().code, static_cast<int>(kModuleNotFound));
    CHECK(otherPermissive.error().message.find(otherModule) != std::string::npos);
    CHECK(otherPermissive.error().message.find("mobile offset set") != std::string::npos);
  }
}

void testOffsetRangeValidation() {
  OffsetTable table = OffsetTable::builtinPc();
  // A small module (like a mobile binary with much lower RVAs) rejects the PC set.
  auto small = table.validateRanges(0x100000, 0x100000);
  CHECK(!small.empty());
  bool mentionsFakeDataModel = false;
  bool mentionsHyperion = false;
  for (const std::string& issue : small) {
    if (issue.find("FakeDataModel.Pointer") != std::string::npos) mentionsFakeDataModel = true;
    if (issue.find("Hyperion.cfg.address") != std::string::npos) mentionsHyperion = true;
  }
  CHECK(mentionsFakeDataModel);
  CHECK(mentionsHyperion);
  // The real PC module size (0x10000000) accepts every RVA in the dump.
  auto large = table.validateRanges(0x10000000, 0x10000000);
  CHECK(large.empty());
}

class FakeMemoryProcess : public Process {
 public:
  FakeMemoryProcess(Platform platform, std::string moduleName, uintptr_t base, size_t size)
      : platform_(platform), moduleName_(std::move(moduleName)), base_(base), size_(size) {}

  Platform platform() const override { return platform_; }
  bool isAlive() const override { return true; }

  bool readMemory(uintptr_t address, void* out, size_t size) const override {
    for (const Chunk& chunk : chunks_) {
      if (address >= chunk.address && address - chunk.address <= chunk.bytes.size() &&
          size <= chunk.bytes.size() - (address - chunk.address)) {
        std::memcpy(out, chunk.bytes.data() + (address - chunk.address), size);
        return true;
      }
    }
    return false;
  }

  bool writeMemory(uintptr_t address, const void* in, size_t size) override {
    for (Chunk& chunk : chunks_) {
      if (address >= chunk.address && address - chunk.address <= chunk.bytes.size() &&
          size <= chunk.bytes.size() - (address - chunk.address)) {
        std::memcpy(chunk.bytes.data() + (address - chunk.address), in, size);
        return true;
      }
    }
    return false;
  }

  std::vector<MemoryRegion> memoryRegions() const override {
    std::vector<MemoryRegion> regions;
    regions.reserve(chunks_.size());
    for (const Chunk& chunk : chunks_) {
      regions.push_back(
          MemoryRegion{chunk.address, chunk.address + chunk.bytes.size(), kProtRead | kProtWrite});
    }
    return regions;
  }

  std::vector<ModuleInfo> modules() const override {
    return {ModuleInfo{moduleName_, moduleName_, base_, size_}};
  }

  void map(uintptr_t address, size_t size) {
    chunks_.push_back(Chunk{address, std::vector<uint8_t>(size, 0)});
  }

  template <typename T>
  void put(uintptr_t address, const T& value) {
    writeMemory(address, &value, sizeof(T));
  }

 private:
  struct Chunk {
    uintptr_t address = 0;
    std::vector<uint8_t> bytes;
  };

  Platform platform_;
  std::string moduleName_;
  uintptr_t base_;
  size_t size_;
  std::vector<Chunk> chunks_;
};

void testOffsetsObjectRva() {
  CHECK(offsetKindName(OffsetKind::ObjectRva) == std::string_view("object_rva"));
  auto parsedKind = parseOffsetKind("object_rva");
  CHECK(parsedKind.has_value());
  if (parsedKind) {
    CHECK_EQ(static_cast<int>(*parsedKind), static_cast<int>(OffsetKind::ObjectRva));
  }

  const char* androidSet = R"({
    "schema": "unitedone.offsets/1",
    "platform": "android",
    "module": "libroblox.so",
    "hyperion_module": "libroblox.so",
    "channel": "0.751.0.7511608",
    "hash": "android-object-rva-test",
    "entries": {
      "FakeDataModel.Pointer": {"kind": "object_rva", "value": 126439848},
      "VisualEngine.Pointer": {"kind": "object_rva", "value": 129640616},
      "TaskScheduler.Pointer": {"kind": "object_rva", "value": 129934840},
      "FakeDataModel.RealDataModel": 504,
      "DataModel.PlaceId": 400
    }
  })";
  auto parsed = OffsetTable::fromJson(androidSet);
  CHECK(parsed.ok());
  if (!parsed.ok()) return;
  const OffsetTable& table = parsed.value();
  CHECK_EQ(static_cast<int>(table.entry("FakeDataModel.Pointer")->kind),
           static_cast<int>(OffsetKind::ObjectRva));
  CHECK_EQ(table.resolve("FakeDataModel.Pointer", 0x10000000, 0x10000000).value_or(0),
           static_cast<uintptr_t>(0x10000000 + 126439848));
  // object_rva entries are range checked against the module like any other RVA.
  CHECK(table.validateRanges(0x1000000, 0x1000000).size() >= 3u);
  CHECK(table.validateRanges(0x9000000, 0x9000000).empty());
  // The JSON round trip keeps the object_rva kind.
  auto roundTrip = OffsetTable::fromJson(table.toJson());
  CHECK(roundTrip.ok());
  if (roundTrip.ok()) {
    CHECK_EQ(static_cast<int>(roundTrip.value().entry("FakeDataModel.Pointer")->kind),
             static_cast<int>(OffsetKind::ObjectRva));
    CHECK_EQ(roundTrip.value().resolve("FakeDataModel.Pointer", 0x1000, 0x1000).value_or(0),
             static_cast<uintptr_t>(0x1000 + 126439848));
  }
}

void testGameAndroidObjectRva() {
  const uintptr_t base = 0x10000000;
  const size_t moduleSize = 0x9000000;
  FakeMemoryProcess process(Platform::Android, "libroblox.so", base, moduleSize);

  const uintptr_t fakeObject = base + 126439848;
  const uintptr_t dataModel = 0x20000000;
  process.map(fakeObject, 520);
  process.put<uintptr_t>(fakeObject + 504, dataModel);
  process.map(dataModel, 1200);
  process.put<int64_t>(dataModel + 400, 1234567);

  OffsetTable objectTable = OffsetTable::builtinPc();
  CHECK(objectTable
            .applyJson(R"({
    "platform": "android",
    "module": "libroblox.so",
    "hyperion_module": "libroblox.so",
    "entries": {
      "FakeDataModel.Pointer": {"kind": "object_rva", "value": 126439848},
      "FakeDataModel.RealDataModel": 504,
      "DataModel.PlaceId": 400
    }
  })")
            .ok());
  auto attached = Game::attach(process, objectTable);
  CHECK(attached.ok());
  if (attached.ok()) {
    const Game& game = attached.value();
    CHECK_EQ(game.fakeDataModel().value_or(0), fakeObject);
    CHECK_EQ(game.dataModel().value_or(0), dataModel);
    CHECK_EQ(game.placeId().value_or(0), 1234567ull);
  }

  // A classic pointer slot (kind rva) is still dereferenced once.
  OffsetTable slotTable = OffsetTable::builtinPc();
  CHECK(slotTable
            .applyJson(R"({
    "platform": "android",
    "module": "libroblox.so",
    "hyperion_module": "libroblox.so",
    "entries": {
      "FakeDataModel.Pointer": {"kind": "rva", "value": 4096},
      "FakeDataModel.RealDataModel": 504,
      "DataModel.PlaceId": 400
    }
  })")
            .ok());
  const uintptr_t slot = base + 4096;
  process.map(slot, 8);
  process.put<uintptr_t>(slot, fakeObject);
  auto slotAttached = Game::attach(process, slotTable);
  CHECK(slotAttached.ok());
  if (slotAttached.ok()) {
    CHECK_EQ(slotAttached.value().fakeDataModel().value_or(0), fakeObject);
    CHECK_EQ(slotAttached.value().dataModel().value_or(0), dataModel);
  }

  // An object_rva that points at unmapped memory resolves to nothing.
  OffsetTable unmappedTable = OffsetTable::builtinPc();
  CHECK(unmappedTable
            .applyJson(R"({
    "platform": "android",
    "module": "libroblox.so",
    "hyperion_module": "libroblox.so",
    "entries": {
      "FakeDataModel.Pointer": {"kind": "object_rva", "value": 1048576},
      "FakeDataModel.RealDataModel": 504
    }
  })")
            .ok());
  auto unmappedAttached = Game::attach(process, unmappedTable);
  CHECK(unmappedAttached.ok());
  if (unmappedAttached.ok()) {
    CHECK(!unmappedAttached.value().fakeDataModel().has_value());
    CHECK(!unmappedAttached.value().dataModel().has_value());
  }
}

void testSelfTestReportJson() {
  SelfTestReport report;
  report.checks.push_back(SelfTestCheck{"module.main", true, "base 0x10000000"});
  report.checks.push_back(SelfTestCheck{"luau.entrypoints", false, "missing lua_newthread"});
  report.ok = false;
  auto parsed = Json::parse(report.toJson().dump(2));
  CHECK(parsed.ok());
  if (parsed.ok()) {
    CHECK_EQ(parsed.value().find("ok")->asBool(true), false);
    CHECK_EQ(parsed.value().find("checks")->items().size(), 2u);
    CHECK_EQ(parsed.value().find("checks")->items()[0].find("name")->asString(),
             std::string("module.main"));
    CHECK_EQ(parsed.value().find("checks")->items()[1].find("ok")->asBool(true), false);
  }
  const std::string summary = report.summary();
  CHECK(summary.find("[ ok ] module.main") != std::string::npos);
  CHECK(summary.find("[FAIL] luau.entrypoints") != std::string::npos);
  CHECK(summary.find("1/2 checks passed") != std::string::npos);
}

void testPointerAuthHelpers() {
  const uintptr_t value = 0x1234567890ull;
  CHECK_EQ(stripPointer(value), value);
  CHECK_EQ(makeFunctionPointer(value), value);
  CHECK(!pointerAuthenticationActive());
}

#if defined(_WIN32)
#define U1_TEST_WINSOCK 1
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

struct TestHttpResponse {
  int status = 0;
  std::string body;
};

TestHttpResponse testHttpRequest(int port, const std::string& method, const std::string& path,
                                 const std::string& body = "",
                                 const std::string& token = "") {
  TestHttpResponse result;
#if defined(_WIN32)
  static const bool winsockReady = [] {
    WSADATA data{};
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }();
  (void)winsockReady;
  SOCKET sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (sock == INVALID_SOCKET) return result;
#else
  int sock = ::socket(AF_INET, SOCK_STREAM, 0);
  if (sock < 0) return result;
#endif
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(static_cast<uint16_t>(port));
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::connect(sock, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
#if defined(_WIN32)
    closesocket(sock);
#else
    ::close(sock);
#endif
    return result;
  }
  std::string request = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n";
  if (!token.empty()) request += "X-UnitedOne-Token: " + token + "\r\n";
  if (!body.empty() || method == "POST") {
    request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  }
  request += "Connection: close\r\n\r\n" + body;
  size_t sent = 0;
  while (sent < request.size()) {
#if defined(_WIN32)
    const int wrote = ::send(sock, request.data() + sent, static_cast<int>(request.size() - sent), 0);
#else
    const ssize_t wrote = ::send(sock, request.data() + sent, request.size() - sent, 0);
#endif
    if (wrote <= 0) break;
    sent += static_cast<size_t>(wrote);
  }
  std::string response;
  char buffer[4096];
  while (true) {
#if defined(_WIN32)
    const int got = ::recv(sock, buffer, static_cast<int>(sizeof(buffer)), 0);
#else
    const ssize_t got = ::recv(sock, buffer, sizeof(buffer), 0);
#endif
    if (got <= 0) break;
    response.append(buffer, static_cast<size_t>(got));
  }
#if defined(_WIN32)
  closesocket(sock);
#else
  ::close(sock);
#endif
  const size_t headerEnd = response.find("\r\n\r\n");
  if (headerEnd == std::string::npos) return result;
  const size_t space = response.find(' ');
  if (space != std::string::npos) {
    result.status = std::atoi(response.c_str() + space + 1);
  }
  result.body = response.substr(headerEnd + 4);
  return result;
}

void testLocalServer() {
  u1_context* ctx = u1_create();
  CHECK(ctx != nullptr);
  if (!ctx) return;

  CHECK(u1_server_port(ctx) == 0);
  CHECK_EQ(u1_server_start(ctx, 0, "secret-token"), 0);
  const int port = u1_server_port(ctx);
  CHECK(port > 0);
  if (port <= 0) {
    u1_destroy(ctx);
    return;
  }

  // GET / -> Safari test console page
  auto page = testHttpRequest(port, "GET", "/");
  CHECK_EQ(page.status, 200);
  CHECK(page.body.find("UnitedOne Mobile Test Console") != std::string::npos);
  CHECK(page.body.find("Attach in-process") != std::string::npos);

  // GET /status -> JSON with live state
  auto status = testHttpRequest(port, "GET", "/status");
  CHECK_EQ(status.status, 200);
  auto statusJson = Json::parse(status.body);
  CHECK(statusJson.ok());
  if (statusJson.ok()) {
    CHECK_EQ(statusJson.value().find("ok")->asBool(), true);
    CHECK_EQ(statusJson.value().find("attached")->asBool(true), false);
    CHECK_EQ(statusJson.value().find("server_port")->asUint(), static_cast<uint64_t>(port));
    CHECK_EQ(statusJson.value().find("module")->asString(), std::string("RobloxPlayerBeta.dll"));
    CHECK_EQ(statusJson.value().find("offset_platform")->asString(), std::string("windows"));
  }

  // Protected endpoints reject missing/wrong tokens.
  auto noToken = testHttpRequest(port, "POST", "/attach");
  CHECK_EQ(noToken.status, 401);
  auto wrongToken = testHttpRequest(port, "POST", "/attach", "", "wrong");
  CHECK_EQ(wrongToken.status, 401);

  // /diagnostics requires an attached game.
  auto diagnostics = testHttpRequest(port, "GET", "/diagnostics");
  CHECK_EQ(diagnostics.status, 409);

  // /execute requires an attached game.
  auto execute = testHttpRequest(port, "POST", "/execute", "print('x')", "secret-token");
  CHECK_EQ(execute.status, 422);
  auto executeJson = Json::parse(execute.body);
  CHECK(executeJson.ok());
  if (executeJson.ok()) {
    CHECK(executeJson.value().find("error")->asString().find("not attached") != std::string::npos);
  }

  // Load a real Android offset set through the server, then try to attach.
  const char* androidSet = R"({
    "schema": "unitedone.offsets/1",
    "platform": "android",
    "module": "libroblox.so",
    "hyperion_module": "libroblox.so",
    "entries": {"DataModel.Children": 112}
  })";
  auto load = testHttpRequest(port, "POST", "/load-offsets", androidSet, "secret-token");
  CHECK_EQ(load.status, 200);
  auto loadJson = Json::parse(load.body);
  CHECK(loadJson.ok());
  if (loadJson.ok()) {
    CHECK_EQ(loadJson.value().find("platform")->asString(), std::string("android"));
    CHECK_EQ(loadJson.value().find("module")->asString(), std::string("libroblox.so"));
  }

  auto attach = testHttpRequest(port, "POST", "/attach", "", "secret-token");
  CHECK_EQ(attach.status, 409);
  CHECK(attach.body.find("targets platform 'android'") != std::string::npos);

  auto offsets = testHttpRequest(port, "GET", "/offsets");
  CHECK_EQ(offsets.status, 200);
  CHECK(offsets.body.find("\"libroblox.so\"") != std::string::npos);

  // Log endpoint: 404 until configured, then serves the file contents.
  auto noLog = testHttpRequest(port, "GET", "/log");
  CHECK_EQ(noLog.status, 404);
  namespace fs = std::filesystem;
  const fs::path logPath = fs::temp_directory_path() / "unitedone_tests_server.log";
  {
    std::ofstream stream(logPath, std::ios::binary | std::ios::trunc);
    stream << "line one\nline two\n";
  }
  CHECK_EQ(u1_set_log_file(ctx, logPath.string().c_str()), 0);
  auto log = testHttpRequest(port, "GET", "/log");
  CHECK_EQ(log.status, 200);
  CHECK_EQ(log.body, std::string("line one\nline two\n"));
  std::error_code logEc;
  fs::remove(logPath, logEc);

  auto missing = testHttpRequest(port, "GET", "/does-not-exist");
  CHECK_EQ(missing.status, 404);

  // Token via query string also works.
  auto queryToken = testHttpRequest(port, "POST", "/attach?token=secret-token");
  CHECK_EQ(queryToken.status, 409);

  // Diagnostics / self-test C API without attachment fails cleanly.
  char report[256] = {0};
  CHECK(u1_run_self_test(ctx, report, sizeof(report)) < 0);
  CHECK(std::string(u1_last_error(ctx)).find("not attached") != std::string::npos);
  CHECK(u1_wait_for_datamodel(ctx, 10) < 0);

  // Opcode map + bytecode encoding through the console.
  auto noMap = testHttpRequest(port, "GET", "/opcodes");
  CHECK_EQ(noMap.status, 200);
  auto noMapJson = Json::parse(noMap.body);
  CHECK(noMapJson.ok());
  if (noMapJson.ok()) CHECK_EQ(noMapJson.value().find("loaded")->asBool(true), false);
  auto encodeNoMap = testHttpRequest(port, "POST", "/bytecode/encode", "abc", "secret-token");
  CHECK_EQ(encodeNoMap.status, 409);

  uint8_t lookup[256];
  uint8_t decode[256];
  for (int w = 0; w < 256; ++w) lookup[w] = static_cast<uint8_t>(w * 7 + 3);
  for (int in = 0; in < 256; ++in) decode[in] = static_cast<uint8_t>(in * 5 + 1);
  CHECK_EQ(u1_opcode_map_set_tables(ctx, lookup, decode), 0);
  auto mapReply = testHttpRequest(port, "GET", "/opcodes");
  CHECK_EQ(mapReply.status, 200);
  auto mapJson = Json::parse(mapReply.body);
  CHECK(mapJson.ok());
  if (mapJson.ok()) {
    CHECK_EQ(mapJson.value().find("loaded")->asBool(), true);
    CHECK_EQ(mapJson.value().find("identity")->asBool(true), false);
    CHECK_EQ(mapJson.value().find("standard_to_wire")->items().size(), size_t(256));
  }
  auto encodeNoToken = testHttpRequest(port, "POST", "/bytecode/encode", "abc");
  CHECK_EQ(encodeNoToken.status, 401);
  const std::string chunk = makeLuauChunk(6, {0x00000005u, 0x7F000001u}, false);
  auto encodedReply = testHttpRequest(port, "POST", "/bytecode/encode", chunk, "secret-token");
  CHECK_EQ(encodedReply.status, 200);
  auto encodedJson = Json::parse(encodedReply.body);
  CHECK(encodedJson.ok());
  if (encodedJson.ok()) {
    CHECK_EQ(encodedJson.value().find("ok")->asBool(), true);
    CHECK_EQ(encodedJson.value().find("version")->asInt(), int64_t(6));
    CHECK_EQ(encodedJson.value().find("protos")->asUint(), uint64_t(1));
    CHECK_EQ(encodedJson.value().find("size")->asUint(), static_cast<uint64_t>(chunk.size()));
    CHECK_EQ(encodedJson.value().find("hex")->asString().size(), chunk.size() * 2);
  }
  auto badChunk = testHttpRequest(port, "POST", "/bytecode/encode", "print('x')", "secret-token");
  CHECK_EQ(badChunk.status, 400);

  auto execBytecodeNoToken = testHttpRequest(port, "POST", "/execute-bytecode", chunk);
  CHECK_EQ(execBytecodeNoToken.status, 401);
  auto execBytecode = testHttpRequest(port, "POST", "/execute-bytecode", chunk, "secret-token");
  CHECK_EQ(execBytecode.status, 422);
  auto execBytecodeJson = Json::parse(execBytecode.body);
  CHECK(execBytecodeJson.ok());
  if (execBytecodeJson.ok()) {
    CHECK(execBytecodeJson.value().find("error")->asString().find("not attached") != std::string::npos);
  }

  CHECK_EQ(u1_server_stop(ctx), 0);
  CHECK_EQ(u1_server_port(ctx), 0);
  u1_destroy(ctx);
}

void testSandboxFilesystem() {
  namespace fs = std::filesystem;
  const fs::path workspace = fs::temp_directory_path() / "unitedone_tests_workspace";
  std::error_code ec;
  fs::remove_all(workspace, ec);

  executor::SandboxFilesystem sandbox;
  CHECK(!sandbox.hasWorkspace());
  CHECK(!sandbox.readFile("a.txt").ok());

  CHECK(sandbox.setWorkspace(workspace).ok());
  CHECK(sandbox.hasWorkspace());

  CHECK(sandbox.writeFile("scripts/hello.lua", "print('hi')").ok());
  auto content = sandbox.readFile("scripts/hello.lua");
  CHECK(content.ok());
  if (content.ok()) CHECK_EQ(content.value(), std::string("print('hi')"));

  CHECK(sandbox.writeFile("scripts/hello.lua", "\n-- appended", true).ok());
  content = sandbox.readFile("scripts/hello.lua");
  CHECK(content.ok());
  if (content.ok()) CHECK_EQ(content.value(), std::string("print('hi')\n-- appended"));

  auto exists = sandbox.exists("scripts/hello.lua");
  CHECK(exists.ok() && exists.value());
  auto isFolder = sandbox.isFolder("scripts");
  CHECK(isFolder.ok() && isFolder.value());
  auto fileIsFolder = sandbox.isFolder("scripts/hello.lua");
  CHECK(fileIsFolder.ok() && !fileIsFolder.value());

  auto rootList = sandbox.list("");
  CHECK(rootList.ok());
  if (rootList.ok()) {
    CHECK_EQ(rootList.value().size(), 1u);
    CHECK_EQ(rootList.value()[0], std::string("scripts"));
  }
  auto scriptsList = sandbox.list("scripts");
  CHECK(scriptsList.ok());
  if (scriptsList.ok()) {
    CHECK_EQ(scriptsList.value().size(), 1u);
    CHECK_EQ(scriptsList.value()[0], std::string("scripts/hello.lua"));
  }

  // Traversal and absolute paths must be rejected.
  auto traversal = sandbox.readFile("../escape.txt");
  CHECK(!traversal.ok());
  if (!traversal.ok()) CHECK_EQ(traversal.error().code, static_cast<int>(kPermissionDenied));
  CHECK(!sandbox.writeFile("/abs.txt", "x").ok());
  CHECK(!sandbox.writeFile("C:/abs.txt", "x").ok());
  CHECK(!sandbox.writeFile("scripts/../../escape.txt", "x").ok());

  CHECK(sandbox.makeFolder("data/nested").ok());
  CHECK(sandbox.writeFile("data/nested/a.txt", "A").ok());
  CHECK(sandbox.deleteFile("data/nested/a.txt").ok());
  CHECK(!sandbox.deleteFile("data/nested/a.txt").ok());
  CHECK(sandbox.deleteFolder("data").ok());
  CHECK(!sandbox.deleteFolder("data").ok());
  CHECK(!sandbox.deleteFolder("").ok());
  CHECK(!sandbox.list("missing").ok());

  fs::remove_all(workspace, ec);
}

void testEnvironment() {
  executor::HookRegistry hooks;
  executor::HookRecord hook;
  hook.id = "signal:0x1234.OnClientEvent";
  hook.target = 0x1234;
  hook.replacement = 0x5678;
  hook.original = 0x9abc;
  hook.active = true;
  hooks.record(hook);
  CHECK_EQ(hooks.size(), 1u);
  CHECK(hooks.find(hook.id).has_value());
  CHECK(hooks.findByTarget(0x1234).has_value());
  CHECK(!hooks.find("missing").has_value());
  CHECK(hooks.restore(hook.id));
  CHECK(!hooks.restore(hook.id));
  CHECK(!hooks.find(hook.id)->active);

  executor::Environment env;
  CHECK_EQ(env.identity(), 8);
  env.setIdentity(2);
  CHECK_EQ(env.identity(), 2);
  env.setIdentity(8);

  bool clipboardCalled = false;
  std::string clipboardSeen;
  env.setClipboardHandler([&](std::string_view text) {
    clipboardCalled = true;
    clipboardSeen = std::string(text);
    return Result<void>();
  });
  CHECK(env.setClipboard("unitedone").ok());
  CHECK(clipboardCalled);
  CHECK_EQ(clipboardSeen, std::string("unitedone"));
  CHECK_EQ(env.clipboard(), std::string("unitedone"));

  executor::HttpRequest request;
  request.url = "https://example.invalid/ping";
  auto noHandler = env.http(request);
  CHECK(!noHandler.ok());
  CHECK_EQ(noHandler.error().code, static_cast<int>(kUnsupported));

  env.setHttpHandler([](const executor::HttpRequest& req) {
    executor::HttpResponse response;
    response.status = 200;
    response.body = "echo:" + req.method + ":" + req.url;
    response.headers.emplace_back("content-type", "text/plain");
    return Result<executor::HttpResponse>(response);
  });
  auto withHandler = env.http(request);
  CHECK(withHandler.ok());
  if (withHandler.ok()) {
    CHECK_EQ(withHandler.value().status, 200);
    CHECK_EQ(withHandler.value().body, std::string("echo:GET:https://example.invalid/ping"));
  }
  request.url.clear();
  auto emptyUrl = env.http(request);
  CHECK(!emptyUrl.ok());

  int stateToken = 0;
  int envToken = 0;
  CHECK(env.globalEnvironment(&stateToken) == nullptr);
  env.bindGlobalEnvironment(&stateToken, &envToken);
  CHECK_EQ(env.globalEnvironment(&stateToken), &envToken);
  CHECK_EQ(env.knownStates().size(), 1u);
}

void testScriptEngineReal() {
  LuauVm invalid;
  CHECK(!invalid.valid());
  executor::InProcessVmBackend backend(invalid);
  std::string reason;
  CHECK(!backend.available(reason));
  CHECK(!reason.empty());
  CHECK(backend.globalState() == nullptr);
  backend.setIdentity(7);
  CHECK_EQ(backend.identity(), 7);

  executor::ScriptEngine engine(std::make_unique<executor::InProcessVmBackend>(invalid));
  auto result = engine.execute("print('hello')", "=test");
  CHECK(!result.ok());
  if (!result.ok()) CHECK_EQ(result.error().code, static_cast<int>(kUnsupported));
  engine.backend().setIdentity(7);
  CHECK_EQ(engine.backend().identity(), 7);
}

class CaptureBackend : public executor::VmBackend {
 public:
  std::string loaded;
  std::string chunk;
  bool available(std::string&) const override { return true; }
  void* globalState() override { return this; }
  void* newThread(void*, void*) override { return this; }
  int load(void*, std::string_view name, std::string_view source) override {
    chunk = std::string(name);
    loaded = std::string(source);
    return 0;
  }
  int resume(void*, void*, int) override { return 0; }
  std::string lastError(void*) override { return {}; }
  int identity() const override { return 2; }
  void setIdentity(int) override {}
};

void testScriptEngineBytecode() {
  auto owned = std::make_unique<CaptureBackend>();
  CaptureBackend* raw = owned.get();
  executor::ScriptEngine engine(std::move(owned));
  const std::string chunk = makeLuauChunk(6, {0x00000005u, 0x7F000001u}, false);
  auto result = engine.executeBytecode(chunk, "=bc");
  CHECK(result.ok());
  if (result.ok()) CHECK(result.value().success);
  CHECK(raw->loaded == chunk);
  CHECK_EQ(raw->chunk, std::string("=bc"));

  // The in-process backend keeps the opcode map until cleared.
  LuauVm invalid;
  executor::InProcessVmBackend vmBackend(invalid);
  CHECK(!vmBackend.opcodeMap().has_value());
  uint8_t lookup[256];
  uint8_t decode[256];
  for (int i = 0; i < 256; ++i) {
    lookup[i] = static_cast<uint8_t>(i);
    decode[i] = static_cast<uint8_t>(i);
  }
  auto map = OpcodeMap::fromTables(lookup, decode);
  CHECK(map.has_value());
  if (map) {
    vmBackend.setOpcodeMap(*map);
    CHECK(vmBackend.opcodeMap().has_value());
    CHECK(vmBackend.opcodeMap()->isIdentity());
    vmBackend.clearOpcodeMap();
    CHECK(!vmBackend.opcodeMap().has_value());
  }
}

void testCApiReal() {
  u1_context* ctx = u1_create();
  CHECK(ctx != nullptr);
  if (!ctx) return;
  CHECK_EQ(u1_api_version(), 1);
  CHECK_EQ(u1_is_attached(ctx), 0);
  CHECK_EQ(u1_datamodel(ctx), 0ull);

  CHECK_EQ(u1_offset_count(ctx), static_cast<int>(OffsetTable::builtinPc().size()));
  CHECK_EQ(u1_has_offset(ctx, "DataModel.Children"), 1);
  CHECK_EQ(u1_has_offset(ctx, "Does.Not.Exist"), 0);
  int found = 0;
  CHECK_EQ(u1_offset_value(ctx, "DataModel.Children", &found), 0x70ull);
  CHECK_EQ(found, 1);
  CHECK_EQ(u1_offset_value(ctx, "Does.Not.Exist", &found), 0ull);
  CHECK_EQ(found, 0);

  const char* offsetsJson = u1_offsets_json(ctx);
  CHECK(offsetsJson != nullptr);
  CHECK(std::string(offsetsJson).find("\"DataModel.Children\"") != std::string::npos);

  // Loading a mobile offset set before attaching works; invalid JSON fails.
  CHECK(u1_load_offsets_json(ctx, "{broken") < 0);
  CHECK(std::string(u1_last_error(ctx)).find("JSON") != std::string::npos);
  const char* androidSet = R"({
    "schema": "unitedone.offsets/1",
    "platform": "android",
    "module": "libroblox.so",
    "hyperion_module": "libroblox.so",
    "channel": "0.751.0.7511608",
    "hash": "version-android-test",
    "entries": {
      "DataModel.Children": 112,
      "FakeDataModel.Pointer": {"kind": "rva", "value": 777},
      "Luau.lua_newthread": {"kind": "rva", "value": 888}
    }
  })";
  CHECK_EQ(u1_load_offsets_json(ctx, androidSet), 0);
  CHECK_EQ(u1_has_offset(ctx, "Luau.lua_newthread"), 1);
  CHECK_EQ(u1_offset_value(ctx, "DataModel.Children", &found), 112ull);
  CHECK(std::string(u1_offsets_json(ctx)).find("\"android\"") != std::string::npos);

  // Real attach fails on the host because Roblox is not loaded in this process.
  CHECK(u1_attach_self(ctx) < 0);
  CHECK_EQ(u1_is_attached(ctx), 0);
  CHECK(std::string(u1_last_error(ctx)).find("targets platform 'android'") != std::string::npos);
  CHECK(std::string(u1_last_error(ctx)).find("'" + std::string(platformName(hostPlatform())) + "'") !=
        std::string::npos);
  CHECK(u1_attach_pid(ctx, 0x7FFFFFF0) < 0);

  char message[256] = {0};
  CHECK(u1_execute(ctx, "print(1)", "=test", message, sizeof(message)) < 0);
  CHECK(std::string(u1_last_error(ctx)).find("not attached") != std::string::npos);
  CHECK(u1_process_read(ctx, 0x10, message, 4) < 0);
  CHECK(u1_find_first_child(ctx, 0x10, "Workspace", 0) == 0);

  // Real filesystem through the C ABI.
  namespace fs = std::filesystem;
  const fs::path workspace = fs::temp_directory_path() / "unitedone_tests_capi";
  std::error_code ec;
  fs::remove_all(workspace, ec);
  CHECK_EQ(u1_set_workspace(ctx, workspace.string().c_str()), 0);
  CHECK_EQ(u1_write_file(ctx, "a.txt", "hello", 0), 0);
  CHECK_EQ(u1_write_file(ctx, "a.txt", " world", 1), 0);

  char buffer[256] = {0};
  CHECK_EQ(u1_read_file(ctx, "a.txt", buffer, sizeof(buffer)), 0);
  CHECK_EQ(std::string(buffer), std::string("hello world"));
  CHECK_EQ(u1_read_file(ctx, "a.txt", nullptr, 0), 12);  // required size incl. NUL
  CHECK_EQ(u1_read_file(ctx, "a.txt", buffer, 4), 12);
  CHECK(u1_read_file(ctx, "../escape.txt", buffer, sizeof(buffer)) < 0);

  int isFolder = 0;
  CHECK_EQ(u1_file_exists(ctx, "a.txt", &isFolder), 1);
  CHECK_EQ(isFolder, 0);
  CHECK_EQ(u1_file_exists(ctx, "missing.txt", &isFolder), 0);
  CHECK_EQ(u1_make_folder(ctx, "sub/deep"), 0);
  CHECK_EQ(u1_file_exists(ctx, "sub", &isFolder), 1);
  CHECK_EQ(isFolder, 1);
  CHECK_EQ(u1_write_file(ctx, "sub/b.txt", "B", 0), 0);
  CHECK_EQ(u1_list_files(ctx, "", buffer, sizeof(buffer)), 0);
  CHECK_EQ(std::string(buffer), std::string("[\"a.txt\",\"sub\"]"));
  CHECK_EQ(u1_delete_file(ctx, "sub/b.txt"), 0);
  CHECK_EQ(u1_delete_folder(ctx, "sub"), 0);
  CHECK(u1_delete_file(ctx, "sub/b.txt") < 0);

  // Clipboard and HTTP.
  CHECK_EQ(u1_set_clipboard(ctx, "clip-text"), 0);
  CHECK_EQ(u1_get_clipboard(ctx, buffer, sizeof(buffer)), 0);
  CHECK_EQ(std::string(buffer), std::string("clip-text"));
  CHECK(u1_http_request(ctx, "GET", "https://example.invalid", nullptr, nullptr, buffer,
                        sizeof(buffer)) < 0);
  CHECK(std::string(u1_last_error(ctx)).find("HTTP handler") != std::string::npos);

  CHECK_EQ(u1_get_identity(ctx), 8);
  CHECK_EQ(u1_set_identity(ctx, 2), 0);
  CHECK_EQ(u1_get_identity(ctx), 2);
  CHECK_EQ(u1_set_identity(ctx, 8), 0);
  CHECK_EQ(u1_get_identity(ctx), 8);

  u1_destroy(ctx);
  fs::remove_all(workspace, ec);
}

void testOpcodeMapTables() {
  uint8_t lookup[256];
  uint8_t decode[256];
  for (int i = 0; i < 256; ++i) {
    lookup[i] = static_cast<uint8_t>(i);
    decode[i] = static_cast<uint8_t>(i);
  }

  auto identity = OpcodeMap::fromTables(lookup, decode);
  CHECK(identity.has_value());
  if (identity) {
    CHECK(identity->valid());
    CHECK(identity->isIdentity());
    bool passthrough = true;
    for (int i = 0; i < 256; ++i) {
      if (identity->encode(static_cast<uint8_t>(i)) != i) passthrough = false;
      if (identity->decode(static_cast<uint8_t>(i)) != i) passthrough = false;
    }
    CHECK(passthrough);
  }

  // internal = wire * 7 + 3, standard = internal * 5 + 1 (both odd -> bijections mod 256).
  for (int wire = 0; wire < 256; ++wire) lookup[wire] = static_cast<uint8_t>(wire * 7 + 3);
  for (int internal = 0; internal < 256; ++internal) decode[internal] = static_cast<uint8_t>(internal * 5 + 1);
  auto map = OpcodeMap::fromTables(lookup, decode);
  CHECK(map.has_value());
  if (map) {
    CHECK(map->valid());
    CHECK(!map->isIdentity());
    bool formula = true;
    bool roundTrip = true;
    for (int standard = 0; standard < 256; ++standard) {
      uint8_t wire = map->encode(static_cast<uint8_t>(standard));
      int internal = ((standard + 255) * 205) & 0xFF;  // inverse of *5+1
      int expected = ((internal + 253) * 183) & 0xFF;  // inverse of *7+3
      if (wire != expected) formula = false;
      if (map->decode(wire) != standard) roundTrip = false;
    }
    CHECK(formula);
    CHECK(roundTrip);

    uint32_t code[3] = {0xAABBCC05u, 0x00000000u, 0x112233FFu};
    uint32_t original[3] = {code[0], code[1], code[2]};
    CHECK_EQ(map->encodeInstructions(code, 3), size_t(0));
    bool preserved = true;
    for (int i = 0; i < 3; ++i) {
      if ((code[i] & 0xFFu) != map->encode(static_cast<uint8_t>(original[i] & 0xFFu))) preserved = false;
      if ((code[i] & 0xFFFFFF00u) != (original[i] & 0xFFFFFF00u)) preserved = false;
    }
    CHECK(preserved);
    CHECK_EQ(map->decodeInstructions(code, 3), size_t(0));
    CHECK(code[0] == original[0] && code[1] == original[1] && code[2] == original[2]);

    // Two-word instruction: 79 (JUMPXEQKN) carries an AUX word holding a
    // constant index; the AUX low byte is data and must survive untouched.
    uint32_t twoWord[3] = {0xAABBCC4Fu, 0xDEADBE05u, 0x112233FFu};
    CHECK_EQ(luauOpLength(79), 2);
    CHECK_EQ(luauOpLength(12), 2);
    CHECK_EQ(luauOpLength(5), 1);
    CHECK_EQ(luauOpLength(0xFF), 1);
    CHECK_EQ(map->encodeInstructions(twoWord, 3), size_t(0));
    CHECK_EQ(twoWord[1], 0xDEADBE05u);
    CHECK_EQ(twoWord[0] & 0xFFu, static_cast<uint32_t>(map->encode(79)));
    CHECK_EQ(twoWord[2] & 0xFFu, static_cast<uint32_t>(map->encode(0xFF)));
    CHECK_EQ(twoWord[0] & 0xFFFFFF00u, 0xAABBCC00u);
    CHECK_EQ(map->decodeInstructions(twoWord, 3), size_t(0));
    CHECK(twoWord[0] == 0xAABBCC4Fu && twoWord[1] == 0xDEADBE05u && twoWord[2] == 0x112233FFu);
  }

  lookup[5] = lookup[6];
  CHECK(!OpcodeMap::fromTables(lookup, decode).has_value());
  CHECK(!OpcodeMap::fromTables(nullptr, decode).has_value());
  CHECK(!OpcodeMap::fromTables(lookup, nullptr).has_value());

  OpcodeMap ident = OpcodeMap::identity();
  CHECK(ident.valid());
  CHECK(ident.isIdentity());
  CHECK_EQ(ident.encode(42), static_cast<uint8_t>(42));
  CHECK_EQ(ident.decode(42), static_cast<uint8_t>(42));
}

void testLuauBytecodeParser() {
  const std::vector<uint32_t> code = {0x00000005u, 0x7F000001u, 0x01020304u};
  for (uint8_t version : {uint8_t(3), uint8_t(4), uint8_t(5), uint8_t(6)}) {
    std::string chunk = makeLuauChunk(version, code, true);
    auto image = parseLuauBytecode(chunk);
    CHECK(image.has_value());
    if (!image) continue;
    CHECK_EQ(static_cast<int>(image->version), static_cast<int>(version));
    CHECK_EQ(image->stringCount, size_t(1));
    CHECK_EQ(image->mainProto, size_t(0));
    CHECK_EQ(image->protos.size(), size_t(1));
    if (image->protos.size() == 1) {
      CHECK_EQ(image->protos[0].codeCount, code.size());
      CHECK(image->protos[0].codeOffset + 4 * code.size() <= chunk.size());
      uint32_t first = 0;
      std::memcpy(&first, chunk.data() + image->protos[0].codeOffset, 4);
      CHECK_EQ(first, code[0]);
    }
    CHECK(looksLikeLuauBytecode(chunk));
    CHECK(parseLuauBytecode(makeLuauChunk(version, code, false)).has_value());
  }

  CHECK(!looksLikeLuauBytecode("print('hello')"));
  CHECK(!looksLikeLuauBytecode(""));
  CHECK(!looksLikeLuauBytecode(std::string_view("\x06\x03\x00", 3)));

  std::string full = makeLuauChunk(6, code, true);
  std::string v2 = full;
  v2[0] = 2;
  CHECK(!parseLuauBytecode(v2).has_value());
  std::string v15 = full;
  v15[0] = 15;
  CHECK(!parseLuauBytecode(v15).has_value());

  // Real release-751 bytecode (luau-compile --binary -O2 -g0): version 14,
  // types version 3, userdata remap table, feedback slots and inline cost.
  {
    const char* hex =
        "0e030401780179026869057072696e740002170302000008000221020001160202000000010000000001950108000001080016410000004000000036"
        "0105000404010004020a0004030100380207000f06019901000000270704062105060710050199010000003902f9ff0c020800000070400f03019901"
        "0000000f040198030000001502030116000100090600030102000000000000f03f030203030802010200000003040000000200000000000000400304"
        "0400007040010001000000007601";
    auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    std::string chunk;
    for (size_t i = 0; hex[i] && hex[i + 1]; i += 2) {
      chunk.push_back(static_cast<char>((nibble(hex[i]) << 4) | nibble(hex[i + 1])));
    }
    auto image = parseLuauBytecode(chunk);
    CHECK(image.has_value());
    if (image) {
      CHECK_EQ(static_cast<int>(image->version), 14);
      CHECK_EQ(static_cast<int>(image->typesVersion), 3);
      CHECK_EQ(image->stringCount, size_t(4));
      CHECK(image->protos.size() >= 2);
      for (const BytecodeProto& proto : image->protos) {
        CHECK(proto.codeCount > 0);
        CHECK(proto.codeOffset + proto.codeCount * 4 <= chunk.size());
      }
    }
    CHECK(looksLikeLuauBytecode(chunk));
    CHECK(!parseLuauBytecode(std::string_view(chunk).substr(0, chunk.size() - 1)).has_value());
  }
  // Feature-rich release-751 chunk (luau-compile --binary -O2 -g0): nested
  // protos, upvalues, GETIMPORT, CALLFB, DUPTABLE and string constants. Each
  // proto's code array must walk cleanly with the standard instruction lengths.
  {
    const char* hex =
        "0e031009636f726f7574696e65057969656c640467616d6507506c61796572730a4765745365727669636501610374776f01620163057063616c6c08"
        "68656c6c6f20257308746f737472696e6706666f726d6174057072696e740663726561746506726573756d6500045c0501010000000e040102002000"
        "02000100000016000200090200002803000057020202000000000903000028040001570302020100000021010203160102000202000000000000f03f"
        "0200000000000000400002000000020006000a3a0400010000000a090100000402090057010202000000000902000004030800570202020100000021"
        "0001021600020000000a000000020002000649030100000800070c010200000400802702000357010201000000002701000416010200050301030204"
        "0004008002000000000000f03f020000000000000040000d00000001000387048c040b0000010a07000001030450026a410000000c00010000000040"
        "050202001400001603000000150003024000040046000000350103000100000004020100100201800500000005020600100201830700000035020000"
        "030000000403010004040200040503003702030401000000100201820800000004020400120201003403010027020309040302000e03010234030100"
        "27020309040304000e0301023403010027020309040306000e0301023403010027020309040308000e030102340301002702030904030a000e030102"
        "340301002702030904030c000e030102340301002702030904030e000e0301023403010027020309040310000e030102340301002702030904031200"
        "0e0301023403010027020309040314000e03010240030a0046000000590001020c020c000000b0401502020305040d00493f0203060702000c060f00"
        "0000e040150602021404048d10000000150403020c051200000010410606040006070300340801000f090180050000000f0a01830700000015050601"
        "0c0415000050308140051600150402020c051200000010410c061800005c308106070400040805001506030015050001160001001903030400000040"
        "030403050600030603070308030902000000000000f03f0601030a040000b040030b030c040000e040030d030e04000010410301030f040050308106"
        "02031004005c30810300010201000000007f03";
    auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    std::string chunk;
    for (size_t i = 0; hex[i] && hex[i + 1]; i += 2) {
      chunk.push_back(static_cast<char>((nibble(hex[i]) << 4) | nibble(hex[i + 1])));
    }
    auto image = parseLuauBytecode(chunk);
    CHECK(image.has_value());
    if (image) {
      CHECK_EQ(static_cast<int>(image->version), 14);
      CHECK(image->protos.size() >= 4);
      for (const BytecodeProto& proto : image->protos) {
        CHECK(proto.codeCount > 0);
        CHECK(proto.codeOffset + proto.codeCount * 4 <= chunk.size());
        size_t at = 0;
        bool validOps = true;
        while (at < proto.codeCount) {
          uint8_t op = static_cast<uint8_t>(chunk[proto.codeOffset + at * 4]);
          if (op >= 95) {
            validOps = false;
            break;
          }
          at += static_cast<size_t>(luauOpLength(op));
        }
        CHECK(validOps);
        CHECK_EQ(at, proto.codeCount);
      }
      // Chunks >= 0x118 bytes get the 24-byte marker trailer the build's
      // luau_load gate requires; the bytecode itself is unchanged.
      CHECK(chunk.size() >= 0x118);
      auto withTrailer = encodeBytecodeForBuild(chunk, OpcodeMap::identity());
      CHECK(withTrailer.has_value());
      if (withTrailer) {
        CHECK_EQ(withTrailer->size(), chunk.size() + 24);
        CHECK(withTrailer->compare(0, chunk.size(), chunk) == 0);
        const std::string& t = *withTrailer;
        const size_t n = t.size();
        auto b = [&](size_t fromEnd) { return static_cast<uint8_t>(t[n - fromEnd]); };
        CHECK_EQ(b(0x18), uint8_t(0));
        CHECK_EQ(b(0x17), uint8_t(0));
        CHECK_EQ(b(4) ^ b(0x18), uint8_t(0x32));
        CHECK_EQ(b(3) ^ b(0x17), uint8_t(0xc4));
        CHECK_EQ(b(2) ^ b(0x16), uint8_t(0x6a));
        CHECK_EQ(b(1) ^ b(0x15), uint8_t(0x01));
        uint32_t low = 0;
        uint32_t high = 0;
        std::memcpy(&low, t.data() + n - 0x18, 4);
        std::memcpy(&high, t.data() + n - 8, 4);
        CHECK_EQ(low ^ high, uint32_t(0x74171870));
      }
    }
  }
  std::string badTypes = full;
  badTypes[1] = 9;
  CHECK(!parseLuauBytecode(badTypes).has_value());
  CHECK(!parseLuauBytecode(std::string_view(full).substr(0, full.size() - 1)).has_value());
  CHECK(!parseLuauBytecode(std::string_view(full).substr(0, 5)).has_value());
  CHECK(!parseLuauBytecode(full + "x").has_value());
  std::string badTag = makeLuauChunk(6, code, false);
  // constants start after: header(2) + strings + proto header + code; find nil tag (0x00) by rebuilding
  {
    BytecodeWriter probe;
    probe.u8(6); probe.u8(3); probe.varint(1); probe.varint(4); probe.bytes("main", 4); probe.u8(0); probe.varint(1);
    probe.u8(8); probe.u8(2); probe.u8(1); probe.u8(0); probe.u8(0); probe.u8(4);
    probe.bytes("\x05\x02\x0f\x0f", 4);
    probe.varint(static_cast<uint32_t>(code.size()));
    for (uint32_t insn : code) probe.u32(insn);
    probe.varint(8);
    size_t tagAt = probe.out.size();
    badTag[tagAt] = 0x7F;
  }
  CHECK(!parseLuauBytecode(badTag).has_value());

  uint8_t lookup[256];
  uint8_t decode[256];
  for (int wire = 0; wire < 256; ++wire) lookup[wire] = static_cast<uint8_t>(wire * 7 + 3);
  for (int internal = 0; internal < 256; ++internal) decode[internal] = static_cast<uint8_t>(internal * 5 + 1);
  auto map = OpcodeMap::fromTables(lookup, decode);
  CHECK(map.has_value());
  if (map) {
    CHECK(full.size() < 0x118);
    auto encoded = encodeBytecodeForBuild(full, *map);
    CHECK(encoded.has_value());
    if (encoded) {
      CHECK_EQ(encoded->size(), full.size());
      auto image = parseLuauBytecode(*encoded);
      CHECK(image.has_value());
      size_t changedOpcodes = 0;
      bool onlyOpcodes = true;
      if (image && image->protos.size() == 1) {
        const BytecodeProto& proto = image->protos[0];
        for (size_t i = 0; i < full.size(); ++i) {
          bool isOpcodeByte = false;
          for (size_t k = 0; k < proto.codeCount; ++k) {
            if (i == proto.codeOffset + k * 4) isOpcodeByte = true;
          }
          if (isOpcodeByte) {
            if ((*encoded)[i] != full[i]) ++changedOpcodes;
            if (static_cast<uint8_t>((*encoded)[i]) != map->encode(static_cast<uint8_t>(full[i]))) onlyOpcodes = false;
          } else if ((*encoded)[i] != full[i]) {
            onlyOpcodes = false;
          }
        }
        CHECK_EQ(changedOpcodes, size_t(3));
        std::string decoded = *encoded;
        for (size_t k = 0; k < proto.codeCount; ++k) {
          size_t at = proto.codeOffset + k * 4;
          decoded[at] = static_cast<char>(map->decode(static_cast<uint8_t>((*encoded)[at])));
        }
        CHECK(decoded == full);
      }
      CHECK(onlyOpcodes);
    }
    auto same = encodeBytecodeForBuild(full, OpcodeMap::identity());
    CHECK(same.has_value());
    if (same) CHECK(*same == full);
    CHECK(!encodeBytecodeForBuild("print('hello')", *map).has_value());

    // Two-word instructions: JUMPXEQKN (79) + AUX constant index, LOADK (5),
    // JUMPXEQKS (80) + AUX constant index. Only words 0, 2 and 3 are opcodes;
    // the AUX words hold constant indices and must not be remapped.
    const std::vector<uint32_t> mixed = {0x0000014Fu, 0x00000105u, 0x00000005u,
                                         0x00000250u, 0x00000203u};
    std::string mixedChunk = makeLuauChunk(6, mixed, false);
    auto mixedImage = parseLuauBytecode(mixedChunk);
    CHECK(mixedImage.has_value());
    if (mixedImage && mixedImage->protos.size() == 1) {
      auto encoded = encodeBytecodeForBuild(mixedChunk, *map);
      CHECK(encoded.has_value());
      if (encoded) {
        CHECK_EQ(encoded->size(), mixedChunk.size());
        const BytecodeProto& proto = mixedImage->protos[0];
        auto wordAt = [&](const std::string& s, size_t index) {
          uint32_t w = 0;
          std::memcpy(&w, s.data() + proto.codeOffset + index * 4, 4);
          return w;
        };
        CHECK_EQ(wordAt(*encoded, 0), (mixed[0] & 0xFFFFFF00u) | map->encode(79));
        CHECK_EQ(wordAt(*encoded, 1), mixed[1]);
        CHECK_EQ(wordAt(*encoded, 2), (mixed[2] & 0xFFFFFF00u) | map->encode(5));
        CHECK_EQ(wordAt(*encoded, 3), (mixed[3] & 0xFFFFFF00u) | map->encode(80));
        CHECK_EQ(wordAt(*encoded, 4), mixed[4]);
        size_t at = 0;
        bool clean = true;
        while (at < proto.codeCount) {
          uint8_t wire = static_cast<uint8_t>(encoded->at(proto.codeOffset + at * 4));
          uint8_t std = map->decode(wire);
          if (std >= 95) {
            clean = false;
            break;
          }
          at += static_cast<size_t>(luauOpLength(std));
        }
        CHECK(clean);
        CHECK_EQ(at, proto.codeCount);
      }
    }
  }
}

void testCApiBytecode() {
  u1_context* ctx = u1_create();
  CHECK(ctx != nullptr);
  if (!ctx) return;
  CHECK_EQ(u1_opcode_map_loaded(ctx), 0);
  CHECK_EQ(u1_opcode_map_is_identity(ctx), 0);
  CHECK_EQ(u1_opcode_encode(ctx, 5), -1);
  CHECK_EQ(u1_opcode_decode(ctx, 5), -1);
  CHECK(u1_opcode_map_load(ctx) < 0);
  CHECK(std::string(u1_last_error(ctx)).find("not attached") != std::string::npos);
  {
    char message[256] = {0};
    const std::string probe = makeLuauChunk(6, {0x00000005u}, false);
    CHECK(u1_execute_bytecode(ctx, probe.data(), static_cast<int>(probe.size()), "=t", message,
                              static_cast<int>(sizeof(message))) < 0);
    CHECK(std::string(u1_last_error(ctx)).find("not attached") != std::string::npos);
  }

  const std::string chunk = makeLuauChunk(6, {0x00000005u, 0x7F000001u, 0x01020304u}, true);
  std::string out(chunk.size(), '\0');
  CHECK(u1_encode_bytecode(ctx, chunk.data(), static_cast<int>(chunk.size()), &out[0],
                           static_cast<int>(out.size())) < 0);
  CHECK(std::string(u1_last_error(ctx)).find("no opcode map") != std::string::npos);

  uint8_t lookup[256];
  uint8_t decode[256];
  for (int w = 0; w < 256; ++w) lookup[w] = static_cast<uint8_t>(w * 7 + 3);
  for (int in = 0; in < 256; ++in) decode[in] = static_cast<uint8_t>(in * 5 + 1);
  CHECK_EQ(u1_opcode_map_set_tables(ctx, lookup, decode), 0);
  CHECK_EQ(u1_opcode_map_loaded(ctx), 1);
  CHECK_EQ(u1_opcode_map_is_identity(ctx), 0);

  const int internal = ((5 + 255) * 205) & 0xFF;
  const int wire = ((internal + 253) * 183) & 0xFF;
  CHECK_EQ(u1_opcode_encode(ctx, 5), wire);
  CHECK_EQ(u1_opcode_decode(ctx, wire), 5);
  CHECK_EQ(u1_opcode_encode(ctx, -1), -1);
  CHECK_EQ(u1_opcode_encode(ctx, 256), -1);

  CHECK_EQ(u1_encode_bytecode(ctx, chunk.data(), static_cast<int>(chunk.size()), nullptr, 0),
           static_cast<int>(chunk.size()));
  std::string encoded(chunk.size(), '\0');
  CHECK_EQ(u1_encode_bytecode(ctx, chunk.data(), static_cast<int>(chunk.size()), &encoded[0],
                              static_cast<int>(encoded.size())),
           U1_OK);
  CHECK(encoded != chunk);
  auto image = parseLuauBytecode(encoded);
  CHECK(image.has_value());
  if (image && image->protos.size() == 1) {
    const int opcode = static_cast<int>(static_cast<unsigned char>(encoded[image->protos[0].codeOffset]));
    CHECK_EQ(opcode, u1_opcode_encode(ctx, 5));
  }
  std::string small(4, '\0');
  CHECK_EQ(u1_encode_bytecode(ctx, chunk.data(), static_cast<int>(chunk.size()), &small[0], 4),
           static_cast<int>(chunk.size()));
  CHECK(u1_encode_bytecode(ctx, "print(1)", 8, &encoded[0], static_cast<int>(encoded.size())) < 0);

  uint8_t badLookup[256];
  std::memcpy(badLookup, lookup, sizeof(lookup));
  badLookup[10] = badLookup[11];
  CHECK(u1_opcode_map_set_tables(ctx, badLookup, decode) < 0);
  CHECK_EQ(u1_opcode_map_loaded(ctx), 1);
  CHECK(u1_opcode_map_set_tables(ctx, nullptr, decode) < 0);

  for (int i = 0; i < 256; ++i) {
    lookup[i] = static_cast<uint8_t>(i);
    decode[i] = static_cast<uint8_t>(i);
  }
  CHECK_EQ(u1_opcode_map_set_tables(ctx, lookup, decode), 0);
  CHECK_EQ(u1_opcode_map_is_identity(ctx), 1);
  std::string same(chunk.size(), '\0');
  CHECK_EQ(u1_encode_bytecode(ctx, chunk.data(), static_cast<int>(chunk.size()), &same[0],
                              static_cast<int>(same.size())),
           U1_OK);
  CHECK(same == chunk);
  u1_destroy(ctx);
}

struct FakeLuauVm {
  std::vector<std::string> globals;
  std::vector<std::string> registered;
  std::vector<LuauVm::CFunc> functions;
  std::vector<LuauVm::Continuation> continuations;
  std::vector<int> nupvalues;
  std::vector<std::string> ops;
  std::vector<const void*> closurePointers;
  std::vector<std::string> strings;
  std::vector<int> integers;
  std::vector<int> booleans;
  std::vector<int> values;
  std::vector<std::pair<int, std::string>> fieldSets;
  std::string checkString = "abc";
  std::vector<std::string> argStrings;
  std::vector<std::string> upvalueNames;
  std::map<std::string, std::pair<int, std::string>> fields;
  bool modelTables = false;
  std::vector<std::pair<std::string, std::string>> headerPairs;
  size_t nextIndex = 0;
  int checkInts[2] = {3, 4};
  const char* typeName = "number";
  int loadStatus = 0;
  std::string loadedName;
  std::string loadedBytecode;
  int pushNilCount = 0;
  int replaceCount = 0;
  int replaceIndex = 0;
  int callyieldableResult = 0;
  int cloneFunctionCalls = 0;
  std::vector<double> numbers;
  std::vector<void*> createdProtos;
  std::vector<void*> createdEnvs;
  std::vector<int> createdNups;
  std::vector<std::pair<void*, void*>> barriers;
  int checkStackCalls = 0;
  int newClosureCalls = 0;
  int findUpvalCalls = 0;
  int closeUpvalCalls = 0;
  std::vector<int> capabilityIdentities;
  unsigned char* threadContext = nullptr;
  int enterContextCalls = 0;
  int leaveContextCalls = 0;
  std::vector<void*> contextSnapshots;
  std::vector<void*> contextThreads;
  void* toThreadResult = nullptr;
  const void* lastPushedPointer = nullptr;
  std::vector<const void*> argPointers;
  std::vector<LuauVm::CFunc> argCFunctions;
  std::vector<int> argTypes;
  std::vector<int> argBooleans;
  int getMetatableResult = 0;
  int setMetatableCalls = 0;
  int setMetatableResult = 1;
  int readonly = 0;
  std::vector<std::pair<int, int>> readonlyCalls;
  std::vector<std::pair<int, int>> checkTypeCalls;
  int getFieldCalls = 0;
  std::string lastGetFieldKey;
  int setFenvCalls = 0;
  int setFenvIndex = 0;
  int getTopValue = 0;
  int setTopValue = -1;
  int errorCount = 0;
  std::string errorMessage;
  struct StackItem {
    int kind = 0;  // 0 = string, 1 = table, 2 = other
    std::string text;
    int tableId = -1;
  };
  std::vector<StackItem> stack;
  std::vector<std::vector<std::string>> tables;
} g_fakeLuau;

char g_fakeClosureObjects[512];
alignas(8) unsigned char g_fakeLoadedChunkObject[0x40];
alignas(8) unsigned char g_fakeLoadedProto[0x100];
alignas(8) unsigned char g_fakeLoadedChildProto[0x100];
void* g_fakeLoadedChildProtos[1] = {g_fakeLoadedChildProto};
char g_fakeClonedClosureObject;
char g_fakeNewClosureObject[0x1200];
char g_fakeUpvalueObject[0x40];

int fakeClosureFn(LuauVm::State*) { return 0; }

const char* fakePushString(LuauVm::State*, const char* s) {
  g_fakeLuau.strings.push_back(s ? s : "(null)");
  return s;
}
const char* fakePushLString(LuauVm::State*, const char* s, size_t n) {
  g_fakeLuau.strings.emplace_back(s, n);
  g_fakeLuau.stack.push_back({0, g_fakeLuau.strings.back(), -1});
  return s;
}
void fakePushCClosureK(LuauVm::State*, LuauVm::CFunc fn, const char* name, int nup,
                       LuauVm::Continuation continuation) {
  g_fakeLuau.registered.push_back(name ? name : "");
  g_fakeLuau.functions.push_back(fn);
  g_fakeLuau.nupvalues.push_back(nup);
  g_fakeLuau.continuations.push_back(continuation);
  g_fakeLuau.ops.push_back(std::string("cclosure:") + (name ? name : "") + ":" +
                           std::to_string(nup));
  const void* object =
      &g_fakeClosureObjects[g_fakeLuau.functions.size() % sizeof(g_fakeClosureObjects)];
  g_fakeLuau.closurePointers.push_back(object);
  g_fakeLuau.lastPushedPointer = object;
}
void fakeSetField(LuauVm::State*, int index, const char* name) {
  const std::string text = name ? name : "";
  g_fakeLuau.ops.push_back("setfield:" + std::to_string(index) + ":" + text);
  if (index == -10002 && text != "__unitedone_genv") {
    g_fakeLuau.globals.push_back(text);
    return;
  }
  g_fakeLuau.fieldSets.emplace_back(index, text);
}
const char* fakeCheckLString(LuauVm::State*, int index, size_t* length) {
  if (index >= 1 && static_cast<size_t>(index - 1) < g_fakeLuau.argStrings.size()) {
    const std::string& value = g_fakeLuau.argStrings[static_cast<size_t>(index - 1)];
    if (length) *length = value.size();
    return value.c_str();
  }
  if (length) *length = g_fakeLuau.checkString.size();
  return g_fakeLuau.checkString.c_str();
}
int fakeCheckInteger(LuauVm::State*, int index) { return g_fakeLuau.checkInts[(index - 1) & 1]; }
void fakePushInteger(LuauVm::State*, int value) { g_fakeLuau.integers.push_back(value); }
void fakePushBoolean(LuauVm::State*, int value) {
  g_fakeLuau.booleans.push_back(value);
  g_fakeLuau.ops.push_back("pushboolean:" + std::to_string(value));
  if (g_fakeLuau.modelTables) {
    g_fakeLuau.stack.push_back({0, value ? "true" : "false", -1});
  }
}
void fakePushNumber(LuauVm::State*, double value) {
  g_fakeLuau.numbers.push_back(value);
  g_fakeLuau.ops.push_back("pushnumber");
  if (g_fakeLuau.modelTables) {
    char buffer[64];
    if (value == static_cast<double>(static_cast<long long>(value))) {
      std::snprintf(buffer, sizeof(buffer), "%lld", static_cast<long long>(value));
    } else {
      std::snprintf(buffer, sizeof(buffer), "%g", value);
    }
    g_fakeLuau.stack.push_back({0, buffer, -1});
  }
}
int fakeCheckStack(LuauVm::State*, int) {
  ++g_fakeLuau.checkStackCalls;
  g_fakeLuau.ops.push_back("checkstack");
  return 1;
}
void* fakeNewLClosure(LuauVm::State*, int nups, void* env, void* proto) {
  ++g_fakeLuau.newClosureCalls;
  g_fakeLuau.createdNups.push_back(nups);
  g_fakeLuau.createdEnvs.push_back(env);
  g_fakeLuau.createdProtos.push_back(proto);
  g_fakeLuau.ops.push_back("newlclosure:" + std::to_string(nups));
  std::memset(g_fakeNewClosureObject, 0, sizeof(g_fakeNewClosureObject));
  return g_fakeNewClosureObject;
}
void* fakeFindUpval(LuauVm::State*, void*) {
  ++g_fakeLuau.findUpvalCalls;
  g_fakeLuau.ops.push_back("findupval");
  return g_fakeUpvalueObject;
}
void fakeCloseUpvals(LuauVm::State*, void*) {
  ++g_fakeLuau.closeUpvalCalls;
  g_fakeLuau.ops.push_back("closeupvals");
}
void fakeBarrier(LuauVm::State*, void* parent, void* child) {
  g_fakeLuau.barriers.emplace_back(parent, child);
  g_fakeLuau.ops.push_back("barrier");
}
int64_t fakeIdentityCapabilities(const void* context) {
  int identity = 0;
  if (context) std::memcpy(&identity, context, sizeof(identity));
  g_fakeLuau.capabilityIdentities.push_back(identity);
  g_fakeLuau.ops.push_back("identitycaps:" + std::to_string(identity));
  static const uint64_t table[13] = {
      0x2000000000000003ULL, 0x0000000000000000ULL, 0x300000000000000bULL,
      0x2000000000000003ULL, 0x2000000000000001ULL, 0x700000000000000bULL,
      0x200000000000003fULL, 0x200000000000003fULL, 0x000000000000000cULL,
      0x6000000000000003ULL, 0x2000000000000000ULL, 0x1000000000000000ULL,
      0x000000000000000cULL,
  };
  if (identity >= 1 && identity <= 13) return static_cast<int64_t>(table[identity - 1]);
  return 0;
}
void* fakeCurrentThreadContext() {
  g_fakeLuau.ops.push_back("currentcontext");
  return g_fakeLuau.threadContext;
}
void fakeEnterThreadContext(void* snapshot, LuauVm::State* thread) {
  ++g_fakeLuau.enterContextCalls;
  g_fakeLuau.contextSnapshots.push_back(snapshot);
  g_fakeLuau.contextThreads.push_back(thread);
  g_fakeLuau.ops.push_back("entercontext");
  if (snapshot) std::memset(snapshot, 0x5a, 0x38);
}
void fakeLeaveThreadContext(void* snapshot) {
  ++g_fakeLuau.leaveContextCalls;
  g_fakeLuau.contextSnapshots.push_back(snapshot);
  g_fakeLuau.ops.push_back("leavecontext");
}
LuauVm::State* fakeToThread(LuauVm::State*, int index) {
  g_fakeLuau.ops.push_back("tothread:" + std::to_string(index));
  return static_cast<LuauVm::State*>(g_fakeLuau.toThreadResult);
}
void fakeWhere(LuauVm::State*, int level) {
  g_fakeLuau.ops.push_back("where:" + std::to_string(level));
  g_fakeLuau.stack.push_back({0, "test:1: ", -1});
}
void fakePushValue(LuauVm::State*, int index) {
  g_fakeLuau.values.push_back(index);
  g_fakeLuau.ops.push_back("pushvalue:" + std::to_string(index));
}
void fakeCheckAny(LuauVm::State*, int) {}
void fakeCheckType(LuauVm::State*, int index, int expected) {
  g_fakeLuau.checkTypeCalls.emplace_back(index, expected);
}
const char* fakeTypename(LuauVm::State*, int) { return g_fakeLuau.typeName; }
int fakeType(LuauVm::State*, int index) {
  if (index < 0) {
    if (g_fakeLuau.modelTables) {
      if (g_fakeLuau.stack.empty()) return 0;
      const int kind = g_fakeLuau.stack.back().kind;
      if (kind == 0) return 5;
      if (kind == 1) return 6;
      return 0;
    }
    // Negative indices only appear in the environment's library wrappers: the
    // fetched library table is a table, its members are functions.
    const std::string& key = g_fakeLuau.lastGetFieldKey;
    if (key == "coroutine" || key == "task" || key == "debug") return 6;
    return 7;
  }
  if (index >= 1 && static_cast<size_t>(index - 1) < g_fakeLuau.argTypes.size()) {
    return g_fakeLuau.argTypes[static_cast<size_t>(index - 1)];
  }
  return 6;
}
int fakeToboolean(LuauVm::State*, int index) {
  if (index >= 1 && static_cast<size_t>(index - 1) < g_fakeLuau.argBooleans.size()) {
    return g_fakeLuau.argBooleans[static_cast<size_t>(index - 1)];
  }
  return 1;
}
LuauVm::CFunc fakeTocFunction(LuauVm::State*, int index) {
  if (index >= 1 && static_cast<size_t>(index - 1) < g_fakeLuau.argCFunctions.size()) {
    return g_fakeLuau.argCFunctions[static_cast<size_t>(index - 1)];
  }
  return nullptr;
}
const void* fakeTopoPointer(LuauVm::State*, int index) {
  if (index == -1) return g_fakeLuau.lastPushedPointer;
  if (index >= 1 && static_cast<size_t>(index - 1) < g_fakeLuau.argPointers.size()) {
    return g_fakeLuau.argPointers[static_cast<size_t>(index - 1)];
  }
  return nullptr;
}
int fakeLoad(LuauVm::State*, const char* name, const char* data, size_t size, int) {
  g_fakeLuau.loadedName = name ? name : "";
  g_fakeLuau.loadedBytecode.assign(data ? data : "", size);
  g_fakeLuau.ops.push_back("load:" + g_fakeLuau.loadedName);
  if (g_fakeLuau.loadStatus == 0) {
    const LuauVm::Layout layout{};
    auto put = [](void* base, uint64_t offset, const auto& value) {
      std::memcpy(static_cast<char*>(base) + offset, &value, sizeof(value));
    };
    std::memset(g_fakeLoadedChunkObject, 0, sizeof(g_fakeLoadedChunkObject));
    std::memset(g_fakeLoadedProto, 0, sizeof(g_fakeLoadedProto));
    std::memset(g_fakeLoadedChildProto, 0, sizeof(g_fakeLoadedChildProto));
    put(g_fakeLoadedChunkObject, layout.closureProto, static_cast<void*>(g_fakeLoadedProto));
    put(g_fakeLoadedProto, layout.protoProtos, static_cast<void*>(g_fakeLoadedChildProtos));
    put(g_fakeLoadedProto, layout.protoProtoCount, int32_t(1));
    g_fakeLuau.lastPushedPointer = g_fakeLoadedChunkObject;
  }
  return g_fakeLuau.loadStatus;
}
const char* fakeTolstring(LuauVm::State*, int index, size_t* length) {
  static const std::string message = "load failed";
  g_fakeLuau.ops.push_back("tolstring:" + std::to_string(index));
  if (length) *length = message.size();
  return message.c_str();
}
void fakePushNil(LuauVm::State*) {
  ++g_fakeLuau.pushNilCount;
  g_fakeLuau.ops.push_back("pushnil");
  g_fakeLuau.stack.push_back({2, "", -1});
}
void fakeReplace(LuauVm::State*, int index) {
  ++g_fakeLuau.replaceCount;
  g_fakeLuau.replaceIndex = index;
  g_fakeLuau.ops.push_back("replace:" + std::to_string(index));
}
const char* fakeOptLString(LuauVm::State*, int index, const char* def, size_t* length) {
  if (index >= 1 && static_cast<size_t>(index - 1) < g_fakeLuau.argStrings.size()) {
    const std::string& value = g_fakeLuau.argStrings[static_cast<size_t>(index - 1)];
    if (length) *length = value.size();
    return value.c_str();
  }
  const char* value = def ? def : "";
  if (length) *length = std::char_traits<char>::length(value);
  return value;
}
void fakeCreateTable(LuauVm::State*, int, int) {
  g_fakeLuau.tables.emplace_back();
  g_fakeLuau.stack.push_back({1, "", static_cast<int>(g_fakeLuau.tables.size()) - 1});
}
void fakeRawSetI(LuauVm::State*, int index, int n) {
  if (g_fakeLuau.stack.empty()) return;
  const int size = static_cast<int>(g_fakeLuau.stack.size());
  const int absolute = index < 0 ? size + index : index - 1;
  if (absolute < 0 || absolute >= size) {
    g_fakeLuau.stack.pop_back();
    return;
  }
  const int tableId = g_fakeLuau.stack[static_cast<size_t>(absolute)].tableId;
  if (g_fakeLuau.stack.back().kind == 2) {
    g_fakeLuau.stack.pop_back();
    return;
  }
  const std::string value = g_fakeLuau.stack.back().text;
  g_fakeLuau.stack.pop_back();
  if (tableId >= 0 && tableId < static_cast<int>(g_fakeLuau.tables.size())) {
    auto& table = g_fakeLuau.tables[static_cast<size_t>(tableId)];
    if (static_cast<int>(table.size()) < n) table.resize(static_cast<size_t>(n));
    table[static_cast<size_t>(n - 1)] = value;
  }
}
void fakeRawGet(LuauVm::State*, int) {
  g_fakeLuau.ops.push_back("rawget");
  g_fakeLuau.stack.push_back({2, "", -1});
}
void fakeRawGetI(LuauVm::State*, int, int) {
  g_fakeLuau.ops.push_back("rawgeti");
  g_fakeLuau.stack.push_back({2, "", -1});
}
void fakeRawSet(LuauVm::State*, int) { g_fakeLuau.ops.push_back("rawset"); }
void* fakeToUserdata(LuauVm::State*, int index) {
  if (index == -1) return const_cast<void*>(g_fakeLuau.lastPushedPointer);
  if (index >= 1 && static_cast<size_t>(index - 1) < g_fakeLuau.argPointers.size()) {
    return const_cast<void*>(g_fakeLuau.argPointers[static_cast<size_t>(index - 1)]);
  }
  return nullptr;
}
void* fakeNewUserdataTagged(LuauVm::State*, size_t, int) {
  g_fakeLuau.ops.push_back("newuserdatatagged");
  return nullptr;
}
int fakeGetMetatable(LuauVm::State*, int) { return g_fakeLuau.getMetatableResult; }
int fakeSetMetatable(LuauVm::State*, int) {
  ++g_fakeLuau.setMetatableCalls;
  return g_fakeLuau.setMetatableResult;
}
int fakeGetReadonly(LuauVm::State*, int) { return g_fakeLuau.readonly; }
void fakeSetReadonly(LuauVm::State*, int index, int enabled) {
  g_fakeLuau.readonlyCalls.emplace_back(index, enabled);
  g_fakeLuau.readonly = enabled;
}
void fakeGetField(LuauVm::State*, int index, const char* key) {
  ++g_fakeLuau.getFieldCalls;
  g_fakeLuau.lastGetFieldKey = key ? key : "";
  g_fakeLuau.ops.push_back("getfield:" + std::to_string(index) + ":" + g_fakeLuau.lastGetFieldKey);
  if (!g_fakeLuau.modelTables) return;
  const auto found = g_fakeLuau.fields.find(g_fakeLuau.lastGetFieldKey);
  if (found == g_fakeLuau.fields.end()) {
    g_fakeLuau.stack.push_back({2, "", -1});
  } else if (found->second.first == 5) {
    g_fakeLuau.stack.push_back({0, found->second.second, -1});
  } else if (found->second.first == 6) {
    g_fakeLuau.stack.push_back({1, "", -1});
  } else {
    g_fakeLuau.stack.push_back({2, "", -1});
  }
}
int fakeSetFenv(LuauVm::State*, int index) {
  ++g_fakeLuau.setFenvCalls;
  g_fakeLuau.setFenvIndex = index;
  return 1;
}
int fakeGetTop(LuauVm::State*) { return g_fakeLuau.getTopValue; }
void fakeSetTop(LuauVm::State*, int index) {
  g_fakeLuau.setTopValue = index;
  g_fakeLuau.ops.push_back("settop:" + std::to_string(index));
  if (!g_fakeLuau.modelTables) return;
  const int size = static_cast<int>(g_fakeLuau.stack.size());
  int newTop = index < 0 ? size + index + 1 : index;
  if (newTop < 0) newTop = 0;
  if (newTop < size) g_fakeLuau.stack.resize(static_cast<size_t>(newTop));
}
void fakeRemove(LuauVm::State*, int index) {
  g_fakeLuau.ops.push_back("remove:" + std::to_string(index));
}
void fakeInsert(LuauVm::State*, int index) {
  g_fakeLuau.ops.push_back("insert:" + std::to_string(index));
}
void fakeCall(LuauVm::State*, int nargs, int nresults) {
  g_fakeLuau.ops.push_back("call:" + std::to_string(nargs) + ":" + std::to_string(nresults));
}
int fakeCallyieldable(LuauVm::State*, int nargs, int nresults) {
  g_fakeLuau.ops.push_back("callyieldable:" + std::to_string(nargs) + ":" +
                           std::to_string(nresults));
  return g_fakeLuau.callyieldableResult;
}
void fakeCloneFunction(LuauVm::State*, int index) {
  ++g_fakeLuau.cloneFunctionCalls;
  g_fakeLuau.ops.push_back("clonefunction:" + std::to_string(index));
  g_fakeLuau.lastPushedPointer = &g_fakeClonedClosureObject;
}
const char* fakeToString(LuauVm::State*, int index, size_t* length) {
  g_fakeLuau.ops.push_back("tostring:" + std::to_string(index));
  const int size = static_cast<int>(g_fakeLuau.stack.size());
  const int absolute = index < 0 ? size + index : index - 1;
  if (absolute < 0 || absolute >= size) {
    if (length) *length = 0;
    return nullptr;
  }
  const std::string& text = g_fakeLuau.stack[static_cast<size_t>(absolute)].text;
  if (length) *length = text.size();
  return text.c_str();
}
int fakeNext(LuauVm::State*, int index) {
  g_fakeLuau.ops.push_back("next:" + std::to_string(index));
  if (g_fakeLuau.nextIndex >= g_fakeLuau.headerPairs.size()) return 0;
  const auto& pair = g_fakeLuau.headerPairs[g_fakeLuau.nextIndex++];
  g_fakeLuau.stack.push_back({0, pair.first, -1});
  g_fakeLuau.stack.push_back({0, pair.second, -1});
  return 1;
}
const char* fakeGetUpvalue(LuauVm::State*, int index, int n) {
  g_fakeLuau.ops.push_back("getupvalue:" + std::to_string(index) + ":" + std::to_string(n));
  if (n < 1 || static_cast<size_t>(n - 1) >= g_fakeLuau.upvalueNames.size()) return nullptr;
  const std::string& name = g_fakeLuau.upvalueNames[static_cast<size_t>(n - 1)];
  g_fakeLuau.stack.push_back({0, name, -1});
  return name.c_str();
}
const char* fakeSetupValue(LuauVm::State*, int index, int n) {
  g_fakeLuau.ops.push_back("setupvalue:" + std::to_string(index) + ":" + std::to_string(n));
  if (n < 1 || static_cast<size_t>(n - 1) >= g_fakeLuau.upvalueNames.size()) return nullptr;
  return g_fakeLuau.upvalueNames[static_cast<size_t>(n - 1)].c_str();
}
int fakeError(LuauVm::State*) {
  ++g_fakeLuau.errorCount;
  g_fakeLuau.ops.push_back("error");
  if (!g_fakeLuau.strings.empty()) g_fakeLuau.errorMessage = g_fakeLuau.strings.back();
  return 0;
}

void testLuauEnvironment() {
  namespace fs = std::filesystem;
  g_fakeLuau = FakeLuauVm{};

  LuauVm::Api api;
  api.pushcclosurek = fakePushCClosureK;
  api.setfield = fakeSetField;
  api.pushstring = fakePushString;
  api.pushlstring = fakePushLString;
  api.checklstring = fakeCheckLString;
  api.checkinteger = fakeCheckInteger;
  api.pushinteger = fakePushInteger;
  api.pushboolean = fakePushBoolean;
  api.pushvalue = fakePushValue;
  api.checkany = fakeCheckAny;
  api.checktype = fakeCheckType;
  api.typename_ = fakeTypename;
  api.load = fakeLoad;
  api.tolstring = fakeTolstring;
  api.pushnil = fakePushNil;
  api.replace = fakeReplace;
  api.optlstring = fakeOptLString;
  api.type = fakeType;
  api.toboolean = fakeToboolean;
  api.tocfunction = fakeTocFunction;
  api.topointer = fakeTopoPointer;
  api.rawget = fakeRawGet;
  api.rawgeti = fakeRawGetI;
  api.rawset = fakeRawSet;
  api.touserdata = fakeToUserdata;
  api.newuserdatatagged = fakeNewUserdataTagged;
  api.getmetatable = fakeGetMetatable;
  api.setmetatable = fakeSetMetatable;
  api.getreadonly = fakeGetReadonly;
  api.setreadonly = fakeSetReadonly;
  api.createtable = fakeCreateTable;
  api.rawseti = fakeRawSetI;
  api.getfield = fakeGetField;
  api.setfenv = fakeSetFenv;
  api.gettop = fakeGetTop;
  api.settop = fakeSetTop;
  api.error = fakeError;
  api.remove = fakeRemove;
  api.call = fakeCall;
  api.insert = fakeInsert;
  api.callyieldable = fakeCallyieldable;
  api.clonefunction = fakeCloneFunction;
  api.getupvalue = fakeGetUpvalue;
  api.setupvalue = fakeSetupValue;
  api.tostring = fakeToString;
  api.next = fakeNext;
  api.pushnumber = fakePushNumber;
  api.checkstack = fakeCheckStack;
  api.newlclosure = fakeNewLClosure;
  api.findupval = fakeFindUpval;
  api.closeupvals = fakeCloseUpvals;
  api.barrier = fakeBarrier;
  api.identityCapabilities = fakeIdentityCapabilities;
  api.currentThreadContext = fakeCurrentThreadContext;
  api.enterThreadContext = fakeEnterThreadContext;
  api.leaveThreadContext = fakeLeaveThreadContext;
  api.tothread = fakeToThread;
  api.where = fakeWhere;

  int fakeState = 0;
  executor::LuauEnvironment env(api);
  CHECK(!env.installed());
  CHECK(!env.hasGlobalEnv());
  std::string reason;
  CHECK(env.install(&fakeState, &reason));
  CHECK(env.installed());
  CHECK(env.hasGlobalEnv());
  CHECK(env.installedState() == &fakeState);
  const char* const* names = executor::LuauEnvironment::globalNames();
  size_t nameCount = 0;
  while (names[nameCount]) ++nameCount;
  CHECK_EQ(nameCount, size_t(127));
  CHECK_EQ(g_fakeLuau.globals.size(), nameCount);
  for (size_t i = 0; i < g_fakeLuau.globals.size() && i < nameCount; ++i) {
    CHECK(g_fakeLuau.globals[i] == names[i]);
  }
  auto registeredIndex = [&](const char* name) -> size_t {
    for (size_t i = 0; i < g_fakeLuau.registered.size(); ++i) {
      if (g_fakeLuau.registered[i] == name) return i;
    }
    return static_cast<size_t>(-1);
  };
  // Every global is backed by a registered closure or aliases one; the
  // coroutine/task/debug wrappers are registered while the environment table
  // is built.
  for (size_t i = 0; i < nameCount; ++i) {
    const std::string name = names[i];
    if (name == "toclipboard" || name == "setrbxclipboard" || name == "http_request" ||
        name == "getidentity" || name == "getthreadcontext" || name == "get_thread_identity" ||
        name == "setidentity" || name == "setthreadcontext" || name == "set_thread_identity" ||
        name == "getscriptfunction" || name == "replaceclosure" || name == "cache" ||
        name == "http" || name == "crypt" || name == "base64" || name == "consolecreate" ||
        name == "consoledestroy" || name == "rconsolesettitle" || name == "consolesettitle" ||
        name == "consoleinput" || name == "consoleprint" || name == "dumpstring" ||
        name == "checkclosure" || name == "isourclosure" || name == "queueonteleport" ||
        name == "Drawing" || name == "WebSocket" || name == "uo") {
      continue;
    }
    CHECK(registeredIndex(names[i]) != static_cast<size_t>(-1));
  }
  CHECK_EQ(g_fakeLuau.functions.size(), g_fakeLuau.globals.size() + 46);
  CHECK_EQ(g_fakeLuau.registered.size(), g_fakeLuau.functions.size());
  CHECK_EQ(g_fakeLuau.closurePointers.size(), g_fakeLuau.functions.size());
  // getgenv table: __index wired to the game globals, anchored in the globals;
  // coroutine/task are shadowed by wrapped copies in the environment table.
  bool sawIndexMetatable = false;
  bool sawGlobalTable = false;
  bool sawGenvAnchor = false;
  bool sawCoroutineTable = false;
  bool sawTaskTable = false;
  bool sawDebugTable = false;
  bool sawGetinfoAlias = false;
  int debugUpvalueFields = 0;
  int indexMetatableCount = 0;
  for (const auto& field : g_fakeLuau.fieldSets) {
    if (field.first == -2 && field.second == "__index") {
      sawIndexMetatable = true;
      ++indexMetatableCount;
    }
    if (field.first == -2 && field.second == "_G") sawGlobalTable = true;
    if (field.first == -10002 && field.second == "__unitedone_genv") sawGenvAnchor = true;
    if (field.first == -3 && field.second == "coroutine") sawCoroutineTable = true;
    if (field.first == -3 && field.second == "task") sawTaskTable = true;
    if (field.first == -3 && field.second == "debug") sawDebugTable = true;
    if (field.first == -2 && field.second == "getinfo") sawGetinfoAlias = true;
    if (field.first == -2 && (field.second == "getupvalue" || field.second == "setupvalue" ||
                              field.second == "getupvalues" || field.second == "getconstants" ||
                              field.second == "getconstant" || field.second == "setconstant" ||
                              field.second == "getprotos" || field.second == "getproto" ||
                              field.second == "getstack" || field.second == "setstack")) {
      ++debugUpvalueFields;
    }
  }
  CHECK(sawIndexMetatable);
  CHECK(sawGlobalTable);
  CHECK(sawGenvAnchor);
  CHECK(sawCoroutineTable);
  CHECK(sawTaskTable);
  CHECK(sawDebugTable);
  CHECK(sawGetinfoAlias);
  CHECK_EQ(debugUpvalueFields, 10);
  // genv plus the wrapped coroutine, task and debug tables fall through to the
  // originals through an __index metatable.
  CHECK_EQ(indexMetatableCount, 4);
  CHECK_EQ(g_fakeLuau.setMetatableCalls, 4);
  CHECK_EQ(g_fakeLuau.setTopValue, 0);
  // The coroutine table wraps create/resume/wrap; wrap is a two-upvalue
  // closure over the wrapped create/resume so it switches thread context.
  int coroutineFields = 0;
  for (const auto& field : g_fakeLuau.fieldSets) {
    if (field.first == -2 &&
        (field.second == "create" || field.second == "resume" || field.second == "wrap")) {
      ++coroutineFields;
    }
  }
  CHECK_EQ(coroutineFields, 3);

  auto fnIndex = [&](const char* name) -> size_t { return registeredIndex(name); };
  auto fn = [&](const char* name) -> LuauVm::CFunc {
    const size_t index = fnIndex(name);
    CHECK(index != static_cast<size_t>(-1));
    return index == static_cast<size_t>(-1) ? nullptr : g_fakeLuau.functions[index];
  };

  const size_t before = g_fakeLuau.globals.size();
  CHECK(env.install(&fakeState, &reason));
  CHECK_EQ(g_fakeLuau.globals.size(), before);

  g_fakeLuau.strings.clear();
  g_fakeLuau.integers.clear();
  g_fakeLuau.booleans.clear();
  g_fakeLuau.values.clear();
  CHECK_EQ(fn("unitedone_version")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.strings.size(), size_t(1));
  CHECK(g_fakeLuau.strings[0] == "1.0");
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("unitedone_echo")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.strings.size(), size_t(1));
  CHECK(g_fakeLuau.strings[0] == "abc");
  CHECK_EQ(fn("unitedone_add")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.integers.size(), size_t(1));
  CHECK_EQ(g_fakeLuau.integers[0], 7);
  CHECK_EQ(fn("unitedone_enabled")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.size(), size_t(1));
  CHECK_EQ(g_fakeLuau.booleans[0], 1);
  CHECK_EQ(fn("unitedone_typeof")(&fakeState), 1);
  CHECK(g_fakeLuau.strings.back() == "number");
  // getgenv returns the executor environment table, getrenv the game globals.
  g_fakeLuau.getFieldCalls = 0;
  CHECK_EQ(fn("getgenv")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.getFieldCalls, 1);
  CHECK_EQ(g_fakeLuau.lastGetFieldKey, std::string("__unitedone_genv"));
  g_fakeLuau.values.clear();
  CHECK_EQ(fn("getrenv")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.values.size(), size_t(1));
  CHECK_EQ(g_fakeLuau.values[0], -10002);

  // loadstring compiles source in-process and hands the chunk to lua_load.
  LuauVm::CFunc loadstring = fn("loadstring");
  g_fakeLuau.argStrings.clear();
  g_fakeLuau.checkString = "local x = 5\nreturn x + 1";
  g_fakeLuau.loadStatus = 0;
  g_fakeLuau.loadedBytecode.clear();
  g_fakeLuau.loadedName.clear();
  g_fakeLuau.setFenvCalls = 0;
  CHECK_EQ(loadstring(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.loadedName, std::string("=loadstring"));
  CHECK(!g_fakeLuau.loadedBytecode.empty());
  CHECK(looksLikeLuauBytecode(g_fakeLuau.loadedBytecode));
  // The loaded chunk is an executor closure and runs in the executor env.
  CHECK(env.isExecutorClosure(g_fakeLoadedChunkObject));
  // The prototype tree carries the executor thread's capability mask through
  // Proto.userdata (Roblox's Lua-frame capability check ANDs it in, and its
  // per-call sandbox check for getfenv/setfenv requires the mask to be covered
  // by the calling thread's capabilities).
  {
    const LuauVm::Layout layout{};
    void* protoMask = nullptr;
    std::memcpy(&protoMask, g_fakeLoadedProto + layout.protoUserdata, sizeof(void*));
    CHECK(protoMask != nullptr);
    if (protoMask) CHECK_EQ(*static_cast<uint64_t*>(protoMask), env.protoCapabilityMask());
    CHECK(env.protoCapabilityMask() != 0);
    void* childMask = nullptr;
    std::memcpy(&childMask, g_fakeLoadedChildProto + layout.protoUserdata, sizeof(void*));
    CHECK(childMask == protoMask);
  }
  CHECK_EQ(g_fakeLuau.setFenvCalls, 1);
  CHECK_EQ(g_fakeLuau.setFenvIndex, -2);
  // With an opcode map set, loadstring encodes the chunk for the build.
  uint8_t lookup[256];
  uint8_t decode[256];
  for (int wire = 0; wire < 256; ++wire) lookup[wire] = static_cast<uint8_t>(wire * 7 + 3);
  for (int internal = 0; internal < 256; ++internal) decode[internal] = static_cast<uint8_t>(internal * 5 + 1);
  auto map = OpcodeMap::fromTables(lookup, decode);
  CHECK(map.has_value());
  if (map) {
    env.setOpcodeMap(*map);
    g_fakeLuau.loadedBytecode.clear();
    CHECK_EQ(loadstring(&fakeState), 1);
    CHECK(!g_fakeLuau.loadedBytecode.empty());
    CHECK(g_fakeLuau.loadedBytecode != std::string());
  }
  // Compile errors return nil, message and never call lua_load.
  g_fakeLuau.checkString = "local x = ";
  g_fakeLuau.loadedBytecode.clear();
  g_fakeLuau.pushNilCount = 0;
  g_fakeLuau.replaceCount = 0;
  g_fakeLuau.strings.clear();
  CHECK_EQ(loadstring(&fakeState), 2);
  CHECK(g_fakeLuau.loadedBytecode.empty());
  CHECK_EQ(g_fakeLuau.pushNilCount, 1);
  CHECK_EQ(g_fakeLuau.replaceCount, 0);
  CHECK(!g_fakeLuau.strings.empty());
  // Load failures become nil, message through lua_replace.
  g_fakeLuau.checkString = "return 1";
  g_fakeLuau.loadStatus = 1;
  g_fakeLuau.pushNilCount = 0;
  g_fakeLuau.replaceCount = 0;
  g_fakeLuau.strings.clear();
  CHECK_EQ(loadstring(&fakeState), 2);
  CHECK_EQ(g_fakeLuau.pushNilCount, 1);
  CHECK_EQ(g_fakeLuau.replaceCount, 1);
  CHECK_EQ(g_fakeLuau.replaceIndex, -3);
  CHECK(!g_fakeLuau.loadedBytecode.empty());
  g_fakeLuau.loadStatus = 0;
  g_fakeLuau.checkString = "abc";

  // applyGlobalEnvironment wires the chunk to the executor env table.
  g_fakeLuau.setFenvCalls = 0;
  g_fakeLuau.getFieldCalls = 0;
  CHECK(env.applyGlobalEnvironment(&fakeState));
  CHECK_EQ(g_fakeLuau.setFenvCalls, 1);
  CHECK_EQ(g_fakeLuau.setFenvIndex, -2);
  CHECK_EQ(g_fakeLuau.getFieldCalls, 1);
  CHECK_EQ(g_fakeLuau.lastGetFieldKey, std::string("__unitedone_genv"));

  // checkcaller: true only on threads the executor created.
  g_fakeLuau.booleans.clear();
  CHECK_EQ(fn("checkcaller")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  env.registerThread(&fakeState);
  CHECK(env.isExecutorThread(&fakeState));
  CHECK_EQ(fn("checkcaller")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 1);
  int otherThread = 0;
  CHECK(!env.isExecutorThread(&otherThread));
  CHECK_EQ(fn("checkcaller")(&otherThread), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);

  // iscclosure / islclosure through lua_tocfunction + lua_type.
  g_fakeLuau.argTypes = {7};
  g_fakeLuau.argCFunctions = {&fakeClosureFn};
  g_fakeLuau.booleans.clear();
  CHECK_EQ(fn("iscclosure")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 1);
  CHECK_EQ(fn("islclosure")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  g_fakeLuau.argCFunctions = {nullptr};
  CHECK_EQ(fn("iscclosure")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  CHECK_EQ(fn("islclosure")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 1);
  g_fakeLuau.argTypes = {6};
  CHECK_EQ(fn("iscclosure")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  CHECK_EQ(fn("islclosure")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);

  // isexecutorclosure: closures registered by install() and loadstring() count.
  g_fakeLuau.argTypes = {7};
  g_fakeLuau.argPointers = {g_fakeLuau.closurePointers[fnIndex("getgenv")]};
  CHECK_EQ(fn("isexecutorclosure")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 1);
  g_fakeLuau.argPointers = {g_fakeLoadedChunkObject};
  CHECK_EQ(fn("isexecutorclosure")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 1);
  int foreignFunction = 0;
  g_fakeLuau.argPointers = {&foreignFunction};
  CHECK_EQ(fn("isexecutorclosure")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  g_fakeLuau.argTypes = {6};
  g_fakeLuau.argPointers = {g_fakeLuau.closurePointers[fnIndex("getgenv")]};
  CHECK_EQ(fn("isexecutorclosure")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  // A Lua closure created inside a loaded chunk (its proto is part of the
  // chunk's proto tree) counts as an executor closure at a fresh address.
  {
    alignas(8) unsigned char nestedClosure[0x40] = {};
    void* childProto = g_fakeLoadedChildProto;
    std::memcpy(nestedClosure + 0x18, &childProto, sizeof(childProto));
    g_fakeLuau.argTypes = {7};
    g_fakeLuau.argPointers = {nestedClosure};
    CHECK_EQ(fn("isexecutorclosure")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.booleans.back(), 1);
    alignas(8) unsigned char foreignProto[0x100] = {};
    void* foreignProtoPointer = foreignProto;
    std::memcpy(nestedClosure + 0x18, &foreignProtoPointer, sizeof(foreignProtoPointer));
    CHECK_EQ(fn("isexecutorclosure")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.booleans.back(), 0);
    // A C closure never matches through the proto tree.
    nestedClosure[5] = 1;
    g_fakeLuau.argPointers = {nestedClosure};
    CHECK_EQ(fn("isexecutorclosure")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  }

  // getrawmetatable returns the raw metatable or nil.
  g_fakeLuau.getMetatableResult = 0;
  g_fakeLuau.pushNilCount = 0;
  CHECK_EQ(fn("getrawmetatable")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.pushNilCount, 1);
  g_fakeLuau.getMetatableResult = 1;
  g_fakeLuau.pushNilCount = 0;
  CHECK_EQ(fn("getrawmetatable")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.pushNilCount, 0);

  // setrawmetatable lifts the readonly lock around lua_setmetatable and restores it.
  g_fakeLuau.argTypes = {6, 6};
  g_fakeLuau.readonly = 1;
  g_fakeLuau.setMetatableCalls = 0;
  g_fakeLuau.readonlyCalls.clear();
  g_fakeLuau.booleans.clear();
  CHECK_EQ(fn("setrawmetatable")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.setMetatableCalls, 1);
  CHECK_EQ(g_fakeLuau.readonlyCalls.size(), size_t(2));
  CHECK_EQ(g_fakeLuau.readonlyCalls[0].first, 1);
  CHECK_EQ(g_fakeLuau.readonlyCalls[0].second, 0);
  CHECK_EQ(g_fakeLuau.readonlyCalls[1].first, 1);
  CHECK_EQ(g_fakeLuau.readonlyCalls[1].second, 1);
  CHECK_EQ(g_fakeLuau.values.back(), 1);
  // Writable tables are not touched by the readonly lift; nil removes the metatable.
  g_fakeLuau.readonly = 0;
  g_fakeLuau.readonlyCalls.clear();
  g_fakeLuau.argTypes = {6, 0};
  CHECK_EQ(fn("setrawmetatable")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.readonlyCalls.size(), size_t(0));
  CHECK_EQ(g_fakeLuau.setMetatableCalls, 2);
  // Non-table metatables are rejected before touching the VM.
  g_fakeLuau.argTypes = {6, 3};
  g_fakeLuau.errorCount = 0;
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("setrawmetatable")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.setMetatableCalls, 2);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  CHECK(g_fakeLuau.strings.back().find("table or nil") != std::string::npos);

  // isreadonly / setreadonly / makewriteable.
  g_fakeLuau.argTypes = {6};
  g_fakeLuau.readonly = 1;
  g_fakeLuau.booleans.clear();
  CHECK_EQ(fn("isreadonly")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 1);
  g_fakeLuau.readonly = 0;
  CHECK_EQ(fn("isreadonly")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  g_fakeLuau.argTypes = {6, 1};
  g_fakeLuau.argBooleans = {0, 1};
  CHECK_EQ(fn("setreadonly")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.readonly, 1);
  g_fakeLuau.argBooleans = {0, 0};
  CHECK_EQ(fn("setreadonly")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.readonly, 0);
  // setreadonly(table) defaults to true.
  g_fakeLuau.argTypes = {6, 0};
  CHECK_EQ(fn("setreadonly")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.readonly, 1);
  CHECK_EQ(fn("makewriteable")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.readonly, 0);
  bool checkedTable = false;
  for (const auto& call : g_fakeLuau.checkTypeCalls) {
    if (call.first == 1 && call.second == 6) checkedTable = true;
  }
  CHECK(checkedTable);

  // Filesystem bindings: real sandboxed files in a temp workspace.
  const fs::path workspace = fs::temp_directory_path() / "unitedone_env_workspace";
  std::error_code ec;
  fs::remove_all(workspace, ec);
  executor::SandboxFilesystem sandbox;
  CHECK(sandbox.setWorkspace(workspace).ok());
  env.setFilesystem(&sandbox);
  CHECK(env.filesystem() == &sandbox);

  g_fakeLuau.argStrings = {"a.txt", "hello"};
  CHECK_EQ(fn("writefile")(&fakeState), 0);
  auto written = sandbox.readFile("a.txt");
  CHECK(written.ok());
  if (written.ok()) CHECK_EQ(written.value(), std::string("hello"));
  g_fakeLuau.argStrings = {"a.txt", "!"};
  CHECK_EQ(fn("appendfile")(&fakeState), 0);
  g_fakeLuau.strings.clear();
  g_fakeLuau.argStrings = {"a.txt"};
  CHECK_EQ(fn("readfile")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.strings.back(), std::string("hello!"));
  // Missing files raise an error tagged with the function name.
  g_fakeLuau.strings.clear();
  g_fakeLuau.errorCount = 0;
  g_fakeLuau.argStrings = {"missing.txt"};
  CHECK_EQ(fn("readfile")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  CHECK(g_fakeLuau.strings.back().find("readfile:") != std::string::npos);
  // makefolder / isfolder / isfile.
  g_fakeLuau.argStrings = {"sub"};
  CHECK_EQ(fn("makefolder")(&fakeState), 0);
  g_fakeLuau.booleans.clear();
  CHECK_EQ(fn("isfolder")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 1);
  g_fakeLuau.argStrings = {"a.txt"};
  CHECK_EQ(fn("isfolder")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  CHECK_EQ(fn("isfile")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 1);
  g_fakeLuau.argStrings = {"sub"};
  CHECK_EQ(fn("isfile")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  g_fakeLuau.argStrings = {"missing.txt"};
  CHECK_EQ(fn("isfile")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  // listfiles returns a 1-based array of workspace-relative paths.
  g_fakeLuau.stack.clear();
  g_fakeLuau.tables.clear();
  g_fakeLuau.argStrings.clear();
  CHECK_EQ(fn("listfiles")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.tables.size(), size_t(1));
  if (!g_fakeLuau.tables.empty()) {
    CHECK_EQ(g_fakeLuau.tables[0].size(), size_t(2));
    CHECK_EQ(g_fakeLuau.tables[0][0], std::string("a.txt"));
    CHECK_EQ(g_fakeLuau.tables[0][1], std::string("sub"));
  }
  g_fakeLuau.stack.clear();
  g_fakeLuau.tables.clear();
  g_fakeLuau.argStrings = {"sub"};
  CHECK_EQ(fn("listfiles")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.tables.size(), size_t(1));
  if (!g_fakeLuau.tables.empty()) CHECK_EQ(g_fakeLuau.tables[0].size(), size_t(0));
  // listfiles on a missing folder returns an empty table; escaping paths raise.
  g_fakeLuau.stack.clear();
  g_fakeLuau.tables.clear();
  g_fakeLuau.argStrings = {"nope"};
  CHECK_EQ(fn("listfiles")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.tables.size(), size_t(1));
  if (!g_fakeLuau.tables.empty()) CHECK_EQ(g_fakeLuau.tables[0].size(), size_t(0));
  g_fakeLuau.errorCount = 0;
  g_fakeLuau.strings.clear();
  g_fakeLuau.argStrings = {"../escape.txt"};
  CHECK_EQ(fn("readfile")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  CHECK(g_fakeLuau.strings.back().find("readfile:") != std::string::npos);
  // delfile / delfolder.
  g_fakeLuau.argStrings = {"a.txt"};
  CHECK_EQ(fn("delfile")(&fakeState), 0);
  auto gone = sandbox.exists("a.txt");
  CHECK(gone.ok() && !gone.value());
  g_fakeLuau.errorCount = 0;
  CHECK_EQ(fn("delfile")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  g_fakeLuau.argStrings = {"sub"};
  CHECK_EQ(fn("delfolder")(&fakeState), 0);
  auto folderGone = sandbox.exists("sub");
  CHECK(folderGone.ok() && !folderGone.value());
  // Without a workspace the filesystem functions raise instead of touching disk.
  executor::SandboxFilesystem unset;
  env.setFilesystem(&unset);
  g_fakeLuau.errorCount = 0;
  g_fakeLuau.strings.clear();
  g_fakeLuau.argStrings = {"a.txt"};
  CHECK_EQ(fn("readfile")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  CHECK(g_fakeLuau.strings.back().find("workspace") != std::string::npos);
  env.setFilesystem(&sandbox);

  // newcclosure wraps the function in a new yieldable C closure.
  g_fakeLuau.ops.clear();
  g_fakeLuau.checkTypeCalls.clear();
  CHECK_EQ(fn("newcclosure")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.checkTypeCalls.size(), size_t(1));
  CHECK_EQ(g_fakeLuau.checkTypeCalls[0].first, 1);
  CHECK_EQ(g_fakeLuau.checkTypeCalls[0].second, 7);
  CHECK_EQ(g_fakeLuau.ops.size(), size_t(2));
  CHECK_EQ(g_fakeLuau.ops[0], std::string("pushvalue:1"));
  CHECK_EQ(g_fakeLuau.ops[1], std::string("cclosure:newcclosure:1"));
  CHECK(g_fakeLuau.continuations.back() != nullptr);
  CHECK_EQ(g_fakeLuau.nupvalues.back(), 1);
  CHECK(env.isExecutorClosure(g_fakeLuau.lastPushedPointer));
  // The wrapper forwards every call to its upvalue through lua_callyieldable.
  g_fakeLuau.ops.clear();
  g_fakeLuau.getTopValue = 2;
  g_fakeLuau.callyieldableResult = 3;
  CHECK_EQ(g_fakeLuau.functions.back()(&fakeState), 3);
  CHECK_EQ(g_fakeLuau.ops.size(), size_t(3));
  CHECK_EQ(g_fakeLuau.ops[0], std::string("pushvalue:-10003"));
  CHECK_EQ(g_fakeLuau.ops[1], std::string("insert:1"));
  CHECK_EQ(g_fakeLuau.ops[2], std::string("callyieldable:2:-1"));

  // clonefunction: Lua closures go through lua_clonefunction, C closures get a
  // fresh yieldable wrapper.
  alignas(16) unsigned char foreignCloneTarget[64] = {};
  g_fakeLuau.ops.clear();
  g_fakeLuau.checkTypeCalls.clear();
  g_fakeLuau.argTypes = {7};
  g_fakeLuau.argCFunctions = {nullptr};
  g_fakeLuau.argPointers = {foreignCloneTarget};
  CHECK_EQ(fn("clonefunction")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.checkTypeCalls.size(), size_t(1));
  CHECK_EQ(g_fakeLuau.checkTypeCalls[0].second, 7);
  CHECK_EQ(g_fakeLuau.ops.size(), size_t(1));
  CHECK_EQ(g_fakeLuau.ops[0], std::string("clonefunction:1"));
  CHECK_EQ(g_fakeLuau.cloneFunctionCalls, 1);
  CHECK(!env.isExecutorClosure(&g_fakeClonedClosureObject));
  // Cloning an executor closure registers the clone as an executor closure.
  g_fakeLuau.ops.clear();
  g_fakeLuau.argPointers = {g_fakeLuau.closurePointers[fnIndex("getgenv")]};
  CHECK_EQ(fn("clonefunction")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.ops.size(), size_t(1));
  CHECK_EQ(g_fakeLuau.ops[0], std::string("clonefunction:1"));
  CHECK_EQ(g_fakeLuau.cloneFunctionCalls, 2);
  CHECK(env.isExecutorClosure(&g_fakeClonedClosureObject));
  // C closures are wrapped instead of cloned.
  g_fakeLuau.ops.clear();
  g_fakeLuau.argCFunctions = {&fakeClosureFn};
  g_fakeLuau.argPointers = {&foreignCloneTarget};
  CHECK_EQ(fn("clonefunction")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.ops.size(), size_t(2));
  CHECK_EQ(g_fakeLuau.ops[0], std::string("pushvalue:1"));
  CHECK_EQ(g_fakeLuau.ops[1], std::string("cclosure:clonefunction:1"));
  CHECK_EQ(g_fakeLuau.cloneFunctionCalls, 2);
  CHECK(g_fakeLuau.continuations.back() != nullptr);
  CHECK(!env.isExecutorClosure(g_fakeLuau.lastPushedPointer));
  g_fakeLuau.argCFunctions.clear();
  g_fakeLuau.argPointers.clear();

  // loadfile compiles a workspace script into a function running in the env.
  CHECK(sandbox.writeFile("script.luau", "return 40 + 2").ok());
  g_fakeLuau.argStrings = {"script.luau"};
  g_fakeLuau.loadStatus = 0;
  g_fakeLuau.loadedName.clear();
  g_fakeLuau.loadedBytecode.clear();
  g_fakeLuau.setFenvCalls = 0;
  CHECK_EQ(fn("loadfile")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.loadedName, std::string("@script.luau"));
  CHECK(looksLikeLuauBytecode(g_fakeLuau.loadedBytecode));
  CHECK_EQ(g_fakeLuau.setFenvCalls, 1);
  CHECK(env.isExecutorClosure(g_fakeLoadedChunkObject));
  // Missing files return nil, message and never call lua_load.
  g_fakeLuau.argStrings = {"missing.luau"};
  g_fakeLuau.pushNilCount = 0;
  g_fakeLuau.loadedName.clear();
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("loadfile")(&fakeState), 2);
  CHECK_EQ(g_fakeLuau.pushNilCount, 1);
  CHECK(g_fakeLuau.loadedName.empty());
  CHECK(g_fakeLuau.strings.back().find("loadfile:") != std::string::npos);
  // Compile errors return nil, message.
  CHECK(sandbox.writeFile("bad.luau", "local x = ").ok());
  g_fakeLuau.argStrings = {"bad.luau"};
  g_fakeLuau.pushNilCount = 0;
  g_fakeLuau.loadedName.clear();
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("loadfile")(&fakeState), 2);
  CHECK_EQ(g_fakeLuau.pushNilCount, 1);
  CHECK(g_fakeLuau.loadedName.empty());
  CHECK(g_fakeLuau.strings.back().find(':') != std::string::npos);
  // lua_load failures pop the error object and report the stringified error.
  g_fakeLuau.argStrings = {"script.luau"};
  g_fakeLuau.loadStatus = 1;
  g_fakeLuau.pushNilCount = 0;
  g_fakeLuau.setTopValue = -1;
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("loadfile")(&fakeState), 2);
  CHECK_EQ(g_fakeLuau.pushNilCount, 1);
  CHECK_EQ(g_fakeLuau.setTopValue, -3);
  CHECK_EQ(g_fakeLuau.strings.back(), std::string("load failed"));
  g_fakeLuau.loadStatus = 0;
  // Without a workspace loadfile reports nil, message.
  env.setFilesystem(&unset);
  g_fakeLuau.argStrings = {"script.luau"};
  g_fakeLuau.pushNilCount = 0;
  g_fakeLuau.loadedName.clear();
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("loadfile")(&fakeState), 2);
  CHECK_EQ(g_fakeLuau.pushNilCount, 1);
  CHECK(g_fakeLuau.loadedName.empty());
  CHECK(g_fakeLuau.strings.back().find("workspace") != std::string::npos);
  env.setFilesystem(&sandbox);
  // dofile runs the loaded chunk and returns its results.
  g_fakeLuau.argStrings = {"script.luau"};
  g_fakeLuau.setFenvCalls = 0;
  g_fakeLuau.ops.clear();
  g_fakeLuau.getTopValue = 1;
  CHECK_EQ(fn("dofile")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.setFenvCalls, 1);
  const size_t dofileOps = g_fakeLuau.ops.size();
  CHECK(dofileOps >= 4);
  if (dofileOps >= 4) {
    CHECK_EQ(g_fakeLuau.ops[dofileOps - 4], std::string("pushvalue:-1"));
    CHECK_EQ(g_fakeLuau.ops[dofileOps - 3], std::string("replace:1"));
    CHECK_EQ(g_fakeLuau.ops[dofileOps - 2], std::string("settop:1"));
    CHECK_EQ(g_fakeLuau.ops.back(), std::string("call:0:-1"));
  }
  // dofile raises when the script cannot be loaded.
  g_fakeLuau.argStrings = {"missing.luau"};
  g_fakeLuau.errorCount = 0;
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("dofile")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  CHECK(g_fakeLuau.strings.back().find("loadfile:") != std::string::npos);
  g_fakeLuau.getTopValue = 0;

  // Clipboard and activity bindings raise / report inactive without a platform.
  g_fakeLuau.argStrings = {"copy me"};
  g_fakeLuau.errorCount = 0;
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("setclipboard")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  CHECK(g_fakeLuau.strings.back().find("clipboard") != std::string::npos);
  g_fakeLuau.errorCount = 0;
  CHECK_EQ(fn("getclipboard")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  g_fakeLuau.booleans.clear();
  CHECK_EQ(fn("isrbxactive")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  CHECK_EQ(fn("isgameactive")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  // Injected platform handlers back setclipboard/getclipboard/isrbxactive.
  std::string clipboard;
  bool clipboardOk = true;
  bool active = true;
  executor::LuauEnvironment::Platform platform;
  platform.readClipboard = [&]() { return clipboard; };
  platform.writeClipboard = [&](std::string_view text) {
    if (!clipboardOk) return false;
    clipboard.assign(text);
    return true;
  };
  platform.isActive = [&]() { return active; };
  env.setPlatform(platform);
  CHECK_EQ(fn("setclipboard")(&fakeState), 0);
  CHECK_EQ(clipboard, std::string("copy me"));
  clipboard = "from clipboard";
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("getclipboard")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.strings.back(), std::string("from clipboard"));
  g_fakeLuau.argStrings = {"via toclipboard"};
  CHECK_EQ(fn("setclipboard")(&fakeState), 0);
  CHECK_EQ(clipboard, std::string("via toclipboard"));
  clipboardOk = false;
  g_fakeLuau.errorCount = 0;
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("setclipboard")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  CHECK(g_fakeLuau.strings.back().find("failed") != std::string::npos);
  clipboardOk = true;
  g_fakeLuau.booleans.clear();
  CHECK_EQ(fn("isrbxactive")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 1);
  active = false;
  CHECK_EQ(fn("isgameactive")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  env.setPlatform(executor::LuauEnvironment::Platform{});

  // rconsole* / consoleclear / messagebox through injected platform hooks.
  {
    std::string consoleText;
    int consoleKind = -1;
    int consoleClears = 0;
    std::string consoleTitle;
    std::string boxText;
    std::string boxTitle;
    executor::LuauEnvironment::Platform consolePlatform;
    consolePlatform.consoleWrite = [&](std::string_view text, int kind) {
      consoleText.assign(text);
      consoleKind = kind;
    };
    consolePlatform.consoleClear = [&]() { ++consoleClears; };
    consolePlatform.consoleName = [&](std::string_view name) { consoleTitle.assign(name); };
    consolePlatform.consoleInput = []() { return std::string("typed line"); };
    consolePlatform.messageBox = [&](std::string_view text, std::string_view title) {
      boxText.assign(text);
      boxTitle.assign(title);
    };
    env.setPlatform(consolePlatform);
    g_fakeLuau.argStrings = {"hello console"};
    CHECK_EQ(fn("rconsoleprint")(&fakeState), 0);
    CHECK_EQ(consoleKind, 0);
    CHECK_EQ(consoleText, std::string("hello console"));
    CHECK_EQ(fn("rconsoleinfo")(&fakeState), 0);
    CHECK_EQ(consoleKind, 1);
    CHECK_EQ(fn("rconsolewarn")(&fakeState), 0);
    CHECK_EQ(consoleKind, 2);
    CHECK_EQ(fn("rconsoleerr")(&fakeState), 0);
    CHECK_EQ(consoleKind, 3);
    CHECK_EQ(fn("rconsoleclear")(&fakeState), 0);
    CHECK_EQ(consoleClears, 1);
    CHECK_EQ(fn("consoleclear")(&fakeState), 0);
    CHECK_EQ(consoleClears, 2);
    g_fakeLuau.argStrings = {"UnitedOne Console"};
    CHECK_EQ(fn("rconsolename")(&fakeState), 0);
    CHECK_EQ(consoleTitle, std::string("UnitedOne Console"));
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("rconsoleinput")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.strings.back(), std::string("typed line"));
    g_fakeLuau.argStrings = {"box text", "box title"};
    CHECK_EQ(fn("messagebox")(&fakeState), 0);
    CHECK_EQ(boxText, std::string("box text"));
    CHECK_EQ(boxTitle, std::string("box title"));
    env.setPlatform(executor::LuauEnvironment::Platform{});
    // Without a platform console output is a no-op, input is empty and
    // messagebox raises.
    g_fakeLuau.argStrings = {"ignored"};
    CHECK_EQ(fn("rconsoleprint")(&fakeState), 0);
    CHECK_EQ(fn("rconsoleclear")(&fakeState), 0);
    g_fakeLuau.argStrings.clear();
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("rconsoleinput")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.strings.back(), std::string(""));
    g_fakeLuau.argStrings = {"box text"};
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(fn("messagebox")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK(g_fakeLuau.strings.back().find("messagebox") != std::string::npos);
  }

  // Console aliases, setrbxclipboard alias and rconsolecreate/destroy.
  {
    auto hasGlobalField = [&](const std::string& name) {
      for (const auto& global : g_fakeLuau.globals) {
        if (global == name) return true;
      }
      return false;
    };
    CHECK(hasGlobalField("consolecreate"));
    CHECK(hasGlobalField("consoledestroy"));
    CHECK(hasGlobalField("rconsolesettitle"));
    CHECK(hasGlobalField("consolesettitle"));
    CHECK(hasGlobalField("consoleinput"));
    CHECK(hasGlobalField("consoleprint"));
    CHECK(hasGlobalField("setrbxclipboard"));
    CHECK_EQ(fn("rconsolecreate")(&fakeState), 0);
    int destroys = 0;
    executor::LuauEnvironment::Platform destroyPlatform;
    destroyPlatform.consoleClear = [&]() { ++destroys; };
    env.setPlatform(destroyPlatform);
    CHECK_EQ(fn("rconsoledestroy")(&fakeState), 0);
    CHECK_EQ(destroys, 1);
    env.setPlatform(executor::LuauEnvironment::Platform{});
  }

  // getscripthash hashes the script Source string (SHA-256 hex).
  {
    g_fakeLuau.modelTables = true;
    g_fakeLuau.argTypes = {8};
    g_fakeLuau.fields["Source"] = {5, "print('hi')"};
    g_fakeLuau.strings.clear();
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(fn("getscripthash")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.errorCount, 0);
    CHECK_EQ(g_fakeLuau.strings.size(), size_t(1));
    CHECK_EQ(g_fakeLuau.strings.back().size(), size_t(64));
    const std::string firstHash = g_fakeLuau.strings.back();
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getscripthash")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.strings.back(), firstHash);
    g_fakeLuau.fields["Source"] = {5, "print('bye')"};
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getscripthash")(&fakeState), 1);
    CHECK(g_fakeLuau.strings.back() != firstHash);
    g_fakeLuau.fields["Source"] = {6, ""};
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getscripthash")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK(g_fakeLuau.strings.back().find("source") != std::string::npos);
    g_fakeLuau.argTypes = {6};
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getscripthash")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK(g_fakeLuau.strings.back().find("script instance") != std::string::npos);
    g_fakeLuau.modelTables = false;
    g_fakeLuau.argTypes.clear();
    g_fakeLuau.fields.erase("Source");
  }

  // getcustomasset publishes a workspace file through the platform hook.
  {
    CHECK(sandbox.writeFile("asset.txt", "hello asset").ok());
    std::string assetPath;
    std::string assetData;
    bool assetOk = true;
    executor::LuauEnvironment::Platform assetPlatform;
    assetPlatform.customAsset = [&](std::string_view path, std::string_view data,
                                    std::string& url, std::string& error) {
      assetPath.assign(path);
      assetData.assign(data);
      if (!assetOk) {
        error = "publish failed";
        return false;
      }
      url = "rbxasset://unitedone/asset.txt";
      return true;
    };
    env.setPlatform(assetPlatform);
    g_fakeLuau.argStrings = {"asset.txt"};
    g_fakeLuau.strings.clear();
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(fn("getcustomasset")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.errorCount, 0);
    CHECK_EQ(assetPath, std::string("asset.txt"));
    CHECK_EQ(assetData, std::string("hello asset"));
    CHECK_EQ(g_fakeLuau.strings.back(), std::string("rbxasset://unitedone/asset.txt"));
    assetOk = false;
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getcustomasset")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK(g_fakeLuau.strings.back().find("publish failed") != std::string::npos);
    assetOk = true;
    g_fakeLuau.argStrings = {"missing.txt"};
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getcustomasset")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    env.setPlatform(executor::LuauEnvironment::Platform{});
    g_fakeLuau.argStrings = {"asset.txt"};
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getcustomasset")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
  }

  // getscriptbytecode copies the encrypted bytecode blob of a script instance.
  {
    alignas(16) unsigned char classNameStorage[32] = {};
    std::memcpy(classNameStorage, "LocalScript", 11);
    classNameStorage[23] = 11;
    alignas(16) unsigned char classDescriptor[32] = {};
    void* classNamePointer = classNameStorage;
    std::memcpy(classDescriptor + 8, &classNamePointer, sizeof(classNamePointer));
    alignas(16) unsigned char scriptInstance[0x200] = {};
    void* classDescriptorPointer = classDescriptor;
    std::memcpy(scriptInstance + 0x18, &classDescriptorPointer, sizeof(classDescriptorPointer));
    const char blob[] = "\x9b\x4a\x9f\xb5\x00\x01\x02\x03";
    alignas(16) unsigned char bytecode[64] = {};
    const void* blobPointer = blob;
    std::memcpy(bytecode + 0x18, &blobPointer, sizeof(blobPointer));
    const uint32_t blobSize = 8;
    std::memcpy(bytecode + 0x20, &blobSize, sizeof(blobSize));
    void* bytecodePointer = bytecode;
    std::memcpy(scriptInstance + 0x168, &bytecodePointer, sizeof(bytecodePointer));
    void* scriptPointer = scriptInstance;
    g_fakeLuau.argTypes = {8};
    g_fakeLuau.argPointers = {&scriptPointer};
    g_fakeLuau.strings.clear();
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(fn("getscriptbytecode")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.errorCount, 0);
    CHECK_EQ(g_fakeLuau.strings.size(), size_t(1));
    CHECK_EQ(g_fakeLuau.strings.back(), std::string(blob, 8));
    // ModuleScript reads the bytecode pointer at its own instance offset.
    std::memcpy(classNameStorage, "ModuleScript", 12);
    classNameStorage[23] = 12;
    alignas(16) unsigned char moduleInstance[0x200] = {};
    std::memcpy(moduleInstance + 0x18, &classDescriptorPointer, sizeof(classDescriptorPointer));
    std::memcpy(moduleInstance + 0x110, &bytecodePointer, sizeof(bytecodePointer));
    void* modulePointer = moduleInstance;
    g_fakeLuau.argPointers = {&modulePointer};
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getscriptbytecode")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.strings.back(), std::string(blob, 8));
    // A script without compiled bytecode yields an empty string.
    void* noBytecode = nullptr;
    std::memcpy(scriptInstance + 0x168, &noBytecode, sizeof(noBytecode));
    g_fakeLuau.argPointers = {&scriptPointer};
    g_fakeLuau.strings.clear();
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(fn("getscriptbytecode")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.errorCount, 0);
    CHECK_EQ(g_fakeLuau.strings.back(), std::string());
    // Non-script instances raise.
    std::memcpy(classNameStorage, "Part", 4);
    classNameStorage[23] = 4;
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getscriptbytecode")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK(g_fakeLuau.strings.back().find("script instance") != std::string::npos);
    // Non-userdata arguments raise.
    g_fakeLuau.argTypes = {6};
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getscriptbytecode")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    g_fakeLuau.argTypes.clear();
    g_fakeLuau.argPointers.clear();
  }

  // getfflag / setfflag / setfpscap through injected game hooks.
  {
    std::optional<std::string> flagValue;
    std::string setFlagName;
    std::string setFlagValue;
    bool setFlagResult = true;
    double frameDelay = -1.0;
    bool setDelayResult = true;
    executor::LuauEnvironment::GameHooks hooks;
    hooks.getFFlag = [&](std::string_view name) -> std::optional<std::string> {
      if (name != "TaskSchedulerTargetFps" && name != "DFIntTaskSchedulerTargetFps") {
        return std::nullopt;
      }
      return flagValue;
    };
    hooks.setFFlag = [&](std::string_view name, std::string_view value) {
      setFlagName.assign(name);
      setFlagValue.assign(value);
      return setFlagResult;
    };
    hooks.setFrameDelay = [&](double seconds) {
      frameDelay = seconds;
      return setDelayResult;
    };
    env.setGameHooks(hooks);

    g_fakeLuau.argStrings = {"TaskSchedulerTargetFps"};
    flagValue = std::string("true");
    g_fakeLuau.booleans.clear();
    CHECK_EQ(fn("getfflag")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.booleans.back(), 1);
    flagValue = std::string("false");
    CHECK_EQ(fn("getfflag")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.booleans.back(), 0);
    flagValue = std::string("240");
    g_fakeLuau.numbers.clear();
    CHECK_EQ(fn("getfflag")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.numbers.back(), 240.0);
    flagValue = std::string("hello");
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getfflag")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.strings.back(), std::string("hello"));
    flagValue = std::nullopt;
    g_fakeLuau.pushNilCount = 0;
    CHECK_EQ(fn("getfflag")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.pushNilCount, 1);
    g_fakeLuau.argStrings = {"DFIntTaskSchedulerTargetFps"};
    flagValue = std::string("true");
    CHECK_EQ(fn("getfflag")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.booleans.back(), 1);

    // setfflag: boolean, number and string values are forwarded as strings.
    g_fakeLuau.argStrings = {"DFIntTaskSchedulerTargetFps", ""};
    g_fakeLuau.argTypes = {5, 1};
    g_fakeLuau.argBooleans = {0, 1};
    g_fakeLuau.booleans.clear();
    CHECK_EQ(fn("setfflag")(&fakeState), 1);
    CHECK_EQ(setFlagName, std::string("DFIntTaskSchedulerTargetFps"));
    CHECK_EQ(setFlagValue, std::string("true"));
    CHECK_EQ(g_fakeLuau.booleans.back(), 1);
    g_fakeLuau.argTypes = {5, 3};
    g_fakeLuau.checkInts[1] = 120;
    CHECK_EQ(fn("setfflag")(&fakeState), 1);
    CHECK_EQ(setFlagValue, std::string("120"));
    setFlagResult = false;
    g_fakeLuau.booleans.clear();
    CHECK_EQ(fn("setfflag")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.booleans.back(), 0);
    setFlagResult = true;
    g_fakeLuau.argTypes = {5, 0};
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(fn("setfflag")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);

    // setfpscap: fps 60 -> 1/60 s, 0 -> 0 (uncapped), invalid fps raises.
    g_fakeLuau.argTypes.clear();
    g_fakeLuau.checkInts[0] = 60;
    CHECK_EQ(fn("setfpscap")(&fakeState), 0);
    CHECK(frameDelay > 0.01666 && frameDelay < 0.01667);
    g_fakeLuau.checkInts[0] = 0;
    CHECK_EQ(fn("setfpscap")(&fakeState), 0);
    CHECK_EQ(frameDelay, 0.0);
    setDelayResult = false;
    g_fakeLuau.checkInts[0] = 120;
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(fn("setfpscap")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    setDelayResult = true;
    g_fakeLuau.checkInts[0] = -1;
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(fn("setfpscap")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    env.setGameHooks(executor::LuauEnvironment::GameHooks{});
    g_fakeLuau.checkInts[0] = 60;
    g_fakeLuau.pushNilCount = 0;
    CHECK_EQ(fn("getfflag")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.pushNilCount, 1);
    g_fakeLuau.argTypes = {5, 1};
    g_fakeLuau.argBooleans = {0, 1};
    g_fakeLuau.booleans.clear();
    CHECK_EQ(fn("setfflag")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.booleans.back(), 0);
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(fn("setfpscap")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
  }

  // identifyexecutor / getexecutorname.
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("identifyexecutor")(&fakeState), 2);
  CHECK_EQ(g_fakeLuau.strings.size(), size_t(2));
  CHECK_EQ(g_fakeLuau.strings[0], std::string("UnitedOne"));
  CHECK_EQ(g_fakeLuau.strings[1], std::string("1.0"));
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("getexecutorname")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.strings.size(), size_t(1));
  CHECK_EQ(g_fakeLuau.strings[0], std::string("UnitedOne"));

  // uo.*: UnitedOne's own API surface (info, bytes, json, time, memory, fn).
  {
    auto lastIndex = [&](const char* name) -> size_t {
      for (size_t i = g_fakeLuau.registered.size(); i > 0; --i) {
        if (g_fakeLuau.registered[i - 1] == name) return i - 1;
      }
      return static_cast<size_t>(-1);
    };
    auto uoFn = [&](const char* name) -> LuauVm::CFunc {
      const size_t index = lastIndex(name);
      CHECK(index != static_cast<size_t>(-1));
      return index == static_cast<size_t>(-1) ? nullptr : g_fakeLuau.functions[index];
    };
    for (const char* field :
         {"name", "version", "build", "platform", "info", "time", "bytes", "json", "mem", "fn",
          "instance", "now", "highres", "bench", "hex", "unhex", "encode", "decode", "base",
          "modules", "read", "write", "readstring", "find", "readu8", "readu64", "writef64",
          "protect", "isprotected", "path", "children", "descendants", "serialize"}) {
      bool found = false;
      for (const auto& entry : g_fakeLuau.fieldSets) {
        if (entry.second == field) {
          found = true;
          break;
        }
      }
      CHECK(found);
    }
    auto sawString = [&](const std::string& text) {
      for (const auto& value : g_fakeLuau.strings) {
        if (value == text) return true;
      }
      return false;
    };
    g_fakeLuau.strings.clear();
    g_fakeLuau.fieldSets.clear();
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(uoFn("info")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.errorCount, 0);
    CHECK(sawString("UnitedOne"));
    CHECK(sawString("1.0"));
    CHECK(sawString("dev"));
    CHECK(sawString(std::string(platformName(hostPlatform()))));
    for (const char* key : {"name", "version", "build", "platform", "executor"}) {
      bool found = false;
      for (const auto& entry : g_fakeLuau.fieldSets) {
        if (entry.second == key) found = true;
      }
      CHECK(found);
    }
    g_fakeLuau.argStrings = {std::string("\x01\xab\xff", 3)};
    g_fakeLuau.strings.clear();
    CHECK_EQ(uoFn("hex")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.strings.back(), std::string("01abff"));
    g_fakeLuau.argStrings = {"01abff"};
    g_fakeLuau.strings.clear();
    CHECK_EQ(uoFn("unhex")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.strings.back(), std::string("\x01\xab\xff", 3));
    g_fakeLuau.argStrings = {"0g"};
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(uoFn("unhex")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    g_fakeLuau.argTypes = {5};
    g_fakeLuau.stack = {{0, "abc", -1}};
    g_fakeLuau.strings.clear();
    CHECK_EQ(uoFn("encode")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.strings.back(), std::string("\"abc\""));
    g_fakeLuau.argStrings = {"42"};
    g_fakeLuau.numbers.clear();
    CHECK_EQ(uoFn("decode")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.numbers.back(), 42.0);
    g_fakeLuau.argStrings = {"{"};
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(uoFn("decode")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    g_fakeLuau.argTypes.clear();
    g_fakeLuau.argStrings.clear();
    g_fakeLuau.stack.clear();
    g_fakeLuau.numbers.clear();
    CHECK_EQ(uoFn("now")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.numbers.size(), size_t(1));
    CHECK(g_fakeLuau.numbers.back() > 1700000000.0);
    g_fakeLuau.numbers.clear();
    CHECK_EQ(uoFn("highres")(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.numbers.size(), size_t(1));
    CHECK(g_fakeLuau.numbers.back() >= 0.0);
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(uoFn("isprotected")(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
  }

  // getupvalue / setupvalue / getupvalues through lua_getupvalue / lua_setupvalue.
  g_fakeLuau.upvalueNames = {"first", "second"};
  g_fakeLuau.checkInts[1] = 1;
  g_fakeLuau.strings.clear();
  g_fakeLuau.ops.clear();
  CHECK_EQ(fn("getupvalue")(&fakeState), 2);
  CHECK_EQ(g_fakeLuau.ops.size(), size_t(1));
  CHECK_EQ(g_fakeLuau.ops[0], std::string("getupvalue:1:1"));
  CHECK_EQ(g_fakeLuau.strings.back(), std::string("first"));
  g_fakeLuau.checkInts[1] = 9;
  g_fakeLuau.pushNilCount = 0;
  CHECK_EQ(fn("getupvalue")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.pushNilCount, 1);
  g_fakeLuau.checkInts[1] = 2;
  g_fakeLuau.values.clear();
  g_fakeLuau.strings.clear();
  g_fakeLuau.ops.clear();
  CHECK_EQ(fn("setupvalue")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.values.back(), 3);
  CHECK_EQ(g_fakeLuau.ops[0], std::string("pushvalue:3"));
  CHECK_EQ(g_fakeLuau.ops[1], std::string("setupvalue:1:2"));
  CHECK_EQ(g_fakeLuau.strings.back(), std::string("second"));
  g_fakeLuau.checkInts[1] = 9;
  g_fakeLuau.pushNilCount = 0;
  CHECK_EQ(fn("setupvalue")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.pushNilCount, 1);
  g_fakeLuau.stack.clear();
  g_fakeLuau.tables.clear();
  CHECK_EQ(fn("getupvalues")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.tables.size(), size_t(1));
  if (!g_fakeLuau.tables.empty()) {
    CHECK_EQ(g_fakeLuau.tables[0].size(), size_t(2));
    CHECK_EQ(g_fakeLuau.tables[0][0], std::string("first"));
    CHECK_EQ(g_fakeLuau.tables[0][1], std::string("second"));
  }
  g_fakeLuau.upvalueNames.clear();
  g_fakeLuau.checkInts[1] = 4;

  // debug.getconstants / getconstant / setconstant / getprotos / getproto walk
  // the Closure -> Proto layout through the configurable LuauVm::Layout.
  {
    const LuauVm::Layout layout{};
    alignas(8) unsigned char fakeClosure[0x40] = {};
    alignas(8) unsigned char fakeCClosure[0x40] = {};
    alignas(8) unsigned char fakeProto[0x100] = {};
    alignas(8) unsigned char fakeChildProto[0x100] = {};
    alignas(8) unsigned char fakeConstants[5 * 16] = {};
    alignas(8) unsigned char fakePrintString[0x40] = {};
    alignas(8) unsigned char fakeHelloString[0x40] = {};
    alignas(8) unsigned char fakeReplacementString[0x40] = {};
    void* fakeChildProtos[1] = {fakeChildProto};
    void* fakeEnv = reinterpret_cast<void*>(0x1234);
    auto put = [](void* base, uint64_t offset, const auto& value) {
      std::memcpy(static_cast<char*>(base) + offset, &value, sizeof(value));
    };
    put(fakeClosure, layout.closureProto, static_cast<void*>(fakeProto));
    put(fakeClosure, layout.closureEnv, fakeEnv);
    put(fakeCClosure, layout.closureIsC, uint8_t(1));
    put(fakePrintString, layout.tstringLength, uint32_t(5));
    std::memcpy(fakePrintString + layout.tstringData, "print", 5);
    const char* hello = "Hello, world!";
    put(fakeHelloString, layout.tstringLength, uint32_t(std::strlen(hello)));
    std::memcpy(fakeHelloString + layout.tstringData, hello, std::strlen(hello));
    std::memcpy(fakeReplacementString + layout.tstringData, "replaced", 8);
    put(fakeReplacementString, layout.tstringLength, uint32_t(8));
    // Constants: [1] "print", [2] nil, [3] "Hello, world!", [4] 50000, [5] true.
    put(fakeConstants + 0 * 16, 0, static_cast<const void*>(fakePrintString));
    put(fakeConstants + 0 * 16, layout.tvalueTag, uint32_t(5));
    put(fakeConstants + 1 * 16, layout.tvalueTag, uint32_t(0));
    put(fakeConstants + 2 * 16, 0, static_cast<const void*>(fakeHelloString));
    put(fakeConstants + 2 * 16, layout.tvalueTag, uint32_t(5));
    put(fakeConstants + 3 * 16, 0, double(50000));
    put(fakeConstants + 3 * 16, layout.tvalueTag, uint32_t(3));
    put(fakeConstants + 4 * 16, 0, uint32_t(1));
    put(fakeConstants + 4 * 16, layout.tvalueTag, uint32_t(1));
    put(fakeProto, layout.protoConstants, static_cast<void*>(fakeConstants));
    put(fakeProto, layout.protoConstantCount, int32_t(5));
    put(fakeProto, layout.protoProtos, static_cast<void*>(fakeChildProtos));
    put(fakeProto, layout.protoProtoCount, int32_t(1));
    put(fakeChildProto, layout.protoNups, uint8_t(0));

    alignas(16) unsigned char fakeStateBytes[0x100] = {};
    auto* state = reinterpret_cast<LuauVm::State*>(fakeStateBytes);
    g_fakeLuau.argTypes = {7};
    g_fakeLuau.argPointers = {static_cast<void*>(fakeClosure)};

    // getconstants returns a 1-based array of constants.
    g_fakeLuau.modelTables = true;
    g_fakeLuau.stack.clear();
    g_fakeLuau.tables.clear();
    g_fakeLuau.numbers.clear();
    g_fakeLuau.booleans.clear();
    g_fakeLuau.strings.clear();
    g_fakeLuau.ops.clear();
    CHECK_EQ(fn("getconstants")(state), 1);
    CHECK_EQ(g_fakeLuau.tables.size(), size_t(1));
    if (!g_fakeLuau.tables.empty()) {
      const auto& table = g_fakeLuau.tables[0];
      CHECK_EQ(table.size(), size_t(5));
      if (table.size() == 5) {
        CHECK_EQ(table[0], std::string("print"));
        CHECK_EQ(table[2], std::string("Hello, world!"));
        CHECK_EQ(table[3], std::string("50000"));
        CHECK_EQ(table[4], std::string("true"));
      }
    }
    CHECK_EQ(g_fakeLuau.numbers.size(), size_t(1));
    CHECK_EQ(g_fakeLuau.numbers.back(), 50000.0);
    g_fakeLuau.modelTables = false;

    // getconstant by index; out-of-range and nil constants push nil.
    g_fakeLuau.checkInts[1] = 3;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getconstant")(state), 1);
    CHECK_EQ(g_fakeLuau.strings.back(), std::string("Hello, world!"));
    g_fakeLuau.checkInts[1] = 4;
    g_fakeLuau.numbers.clear();
    CHECK_EQ(fn("getconstant")(state), 1);
    CHECK_EQ(g_fakeLuau.numbers.back(), 50000.0);
    g_fakeLuau.checkInts[1] = 5;
    g_fakeLuau.booleans.clear();
    CHECK_EQ(fn("getconstant")(state), 1);
    CHECK_EQ(g_fakeLuau.booleans.back(), 1);
    g_fakeLuau.checkInts[1] = 2;
    g_fakeLuau.pushNilCount = 0;
    CHECK_EQ(fn("getconstant")(state), 1);
    CHECK_EQ(g_fakeLuau.pushNilCount, 1);
    g_fakeLuau.checkInts[1] = 9;
    g_fakeLuau.pushNilCount = 0;
    CHECK_EQ(fn("getconstant")(state), 1);
    CHECK_EQ(g_fakeLuau.pushNilCount, 1);

    // Function/table constants (e.g. resolved GETIMPORT values) are copied as
    // raw TValues onto the stack.
    alignas(8) unsigned char fakeFnClosure[0x40] = {};
    alignas(8) unsigned char fakeFnProto[0x100] = {};
    alignas(8) unsigned char fakeFnConstants[16] = {};
    put(fakeFnClosure, layout.closureProto, static_cast<void*>(fakeFnProto));
    put(fakeFnConstants, 0, reinterpret_cast<const void*>(0x5678));
    put(fakeFnConstants, layout.tvalueTag, uint32_t(7));
    put(fakeFnProto, layout.protoConstants, static_cast<void*>(fakeFnConstants));
    put(fakeFnProto, layout.protoConstantCount, int32_t(1));
    put(fakeStateBytes, layout.stateTop, reinterpret_cast<char*>(fakeStateBytes + 0x80));
    g_fakeLuau.checkInts[1] = 1;
    g_fakeLuau.argPointers = {static_cast<void*>(fakeFnClosure)};
    CHECK_EQ(fn("getconstant")(state), 1);
    void* rawValue = nullptr;
    std::memcpy(&rawValue, fakeStateBytes + 0x80, sizeof(void*));
    CHECK(rawValue == reinterpret_cast<void*>(0x5678));
    uint32_t rawTag = 0;
    std::memcpy(&rawTag, fakeStateBytes + 0x80 + layout.tvalueTag, sizeof(uint32_t));
    CHECK_EQ(rawTag, uint32_t(7));
    char* rawTop = nullptr;
    std::memcpy(&rawTop, fakeStateBytes + layout.stateTop, sizeof(char*));
    CHECK(rawTop == reinterpret_cast<char*>(fakeStateBytes + 0x90));
    g_fakeLuau.argPointers = {static_cast<void*>(fakeClosure)};
    g_fakeLuau.checkInts[1] = 3;

    // C closures are rejected with an error.
    g_fakeLuau.argPointers = {static_cast<void*>(fakeCClosure)};
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getconstants")(state), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK(g_fakeLuau.strings.back().find("C closures") != std::string::npos);
    g_fakeLuau.argPointers = {static_cast<void*>(fakeClosure)};

    // setconstant copies the raw TValue of argument 3 and applies the barrier
    // only for GC values.
    const uint64_t baseOffset = 0x40;
    put(fakeStateBytes, layout.stateBase,
        reinterpret_cast<const char*>(fakeStateBytes + baseOffset));
    put(fakeStateBytes + baseOffset + 2 * 16, 0,
        static_cast<const void*>(fakeReplacementString));
    put(fakeStateBytes + baseOffset + 2 * 16, layout.tvalueTag, uint32_t(5));
    g_fakeLuau.checkInts[1] = 1;
    g_fakeLuau.barriers.clear();
    CHECK_EQ(fn("setconstant")(state), 0);
    void* replaced = nullptr;
    std::memcpy(&replaced, fakeConstants + 0 * 16, sizeof(void*));
    CHECK(replaced == static_cast<void*>(fakeReplacementString));
    uint32_t replacedTag = 0;
    std::memcpy(&replacedTag, fakeConstants + 0 * 16 + layout.tvalueTag, sizeof(uint32_t));
    CHECK_EQ(replacedTag, uint32_t(5));
    CHECK_EQ(g_fakeLuau.barriers.size(), size_t(1));
    if (!g_fakeLuau.barriers.empty()) {
      CHECK(g_fakeLuau.barriers[0].first == static_cast<void*>(fakeProto));
      CHECK(g_fakeLuau.barriers[0].second == static_cast<void*>(fakeReplacementString));
    }
    put(fakeStateBytes + baseOffset + 2 * 16, 0, double(7));
    put(fakeStateBytes + baseOffset + 2 * 16, layout.tvalueTag, uint32_t(3));
    g_fakeLuau.barriers.clear();
    g_fakeLuau.checkInts[1] = 4;
    CHECK_EQ(fn("setconstant")(state), 0);
    double replacedNumber = 0;
    std::memcpy(&replacedNumber, fakeConstants + 3 * 16, sizeof(double));
    CHECK_EQ(replacedNumber, 7.0);
    CHECK(g_fakeLuau.barriers.empty());
    g_fakeLuau.checkInts[1] = 99;
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("setconstant")(state), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK(g_fakeLuau.strings.back().find("out of range") != std::string::npos);

    // getprotos returns fresh closures for each nested proto.
    put(fakeStateBytes, layout.stateTop, reinterpret_cast<char*>(fakeStateBytes + 0x80));
    g_fakeLuau.checkInts[1] = 1;
    g_fakeLuau.newClosureCalls = 0;
    g_fakeLuau.findUpvalCalls = 0;
    g_fakeLuau.closeUpvalCalls = 0;
    g_fakeLuau.createdProtos.clear();
    g_fakeLuau.createdEnvs.clear();
    g_fakeLuau.createdNups.clear();
    g_fakeLuau.argTypes = {7};
    g_fakeLuau.argPointers = {static_cast<void*>(fakeClosure)};
    g_fakeLuau.ops.clear();
    CHECK_EQ(fn("getprotos")(state), 1);
    CHECK_EQ(g_fakeLuau.newClosureCalls, 1);
    CHECK(g_fakeLuau.createdProtos.back() == static_cast<void*>(fakeChildProto));
    CHECK(g_fakeLuau.createdEnvs.back() == fakeEnv);
    CHECK_EQ(g_fakeLuau.createdNups.back(), 0);
    CHECK_EQ(g_fakeLuau.findUpvalCalls, 0);
    void* pushedClosure = nullptr;
    std::memcpy(&pushedClosure, fakeStateBytes + 0x80, sizeof(void*));
    CHECK(pushedClosure == static_cast<void*>(g_fakeNewClosureObject));
    uint32_t pushedTag = 0;
    std::memcpy(&pushedTag, fakeStateBytes + 0x80 + layout.tvalueTag, sizeof(uint32_t));
    CHECK_EQ(pushedTag, uint32_t(7));
    char* topAfter = nullptr;
    std::memcpy(&topAfter, fakeStateBytes + layout.stateTop, sizeof(char*));
    CHECK(topAfter == reinterpret_cast<char*>(fakeStateBytes + 0x90));

    // getproto without activated returns the closure; activated wraps it in a table.
    g_fakeLuau.argTypes = {7, 0, 0};
    g_fakeLuau.newClosureCalls = 0;
    CHECK_EQ(fn("getproto")(state), 1);
    CHECK_EQ(g_fakeLuau.newClosureCalls, 1);
    // Missing optional argument arrives as LUA_TNONE (-1), not nil.
    g_fakeLuau.argTypes = {7, 0, -1};
    g_fakeLuau.newClosureCalls = 0;
    CHECK_EQ(fn("getproto")(state), 1);
    CHECK_EQ(g_fakeLuau.newClosureCalls, 1);
    g_fakeLuau.argTypes = {7, 0, 1};
    g_fakeLuau.argBooleans = {0, 0, 1};
    g_fakeLuau.newClosureCalls = 0;
    CHECK_EQ(fn("getproto")(state), 1);
    CHECK_EQ(g_fakeLuau.newClosureCalls, 1);
    g_fakeLuau.checkInts[1] = 2;
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getproto")(state), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK(g_fakeLuau.strings.back().find("out of range") != std::string::npos);
    // Protos with upvalues get closed nil upvalues (findupval + close).
    put(fakeChildProto, layout.protoNups, uint8_t(2));
    put(fakeStateBytes, layout.stateTop, reinterpret_cast<char*>(fakeStateBytes + 0x80));
    g_fakeLuau.checkInts[1] = 1;
    g_fakeLuau.argTypes = {7, 0, 0};
    g_fakeLuau.newClosureCalls = 0;
    g_fakeLuau.findUpvalCalls = 0;
    g_fakeLuau.closeUpvalCalls = 0;
    CHECK_EQ(fn("getproto")(state), 1);
    CHECK_EQ(g_fakeLuau.createdNups.back(), 2);
    CHECK_EQ(g_fakeLuau.findUpvalCalls, 2);
    CHECK_EQ(g_fakeLuau.closeUpvalCalls, 2);
    void* upvalueRef = nullptr;
    std::memcpy(&upvalueRef, g_fakeNewClosureObject + layout.closureUpvalues, sizeof(void*));
    CHECK(upvalueRef == static_cast<void*>(g_fakeUpvalueObject));
    uint32_t upvalueTag = 0;
    std::memcpy(&upvalueTag,
                g_fakeNewClosureObject + layout.closureUpvalues + layout.tvalueTag,
                sizeof(uint32_t));
    CHECK_EQ(upvalueTag, uint32_t(0xf));
    std::memcpy(&upvalueTag,
                g_fakeNewClosureObject + layout.closureUpvalues + layout.tvalueSize +
                    layout.tvalueTag,
                sizeof(uint32_t));
    CHECK_EQ(upvalueTag, uint32_t(0xf));
    std::memcpy(&topAfter, fakeStateBytes + layout.stateTop, sizeof(char*));
    CHECK(topAfter == reinterpret_cast<char*>(fakeStateBytes + 0x90));
    put(fakeChildProto, layout.protoNups, uint8_t(0));
    g_fakeLuau.argTypes.clear();
    g_fakeLuau.argPointers.clear();
    g_fakeLuau.argBooleans.clear();
    g_fakeLuau.checkInts[1] = 4;
  }

  // debug.getstack / debug.setstack walk the CallInfo array (stride 0x30).
  {
    const LuauVm::Layout layout{};
    alignas(16) unsigned char fakeStateBytes[0x200] = {};
    auto* state = reinterpret_cast<LuauVm::State*>(fakeStateBytes);
    auto put = [](void* base, uint64_t offset, const auto& value) {
      std::memcpy(static_cast<char*>(base) + offset, &value, sizeof(value));
    };
    alignas(8) unsigned char fakeString[0x40] = {};
    alignas(8) unsigned char fakeArgString[0x40] = {};
    alignas(8) unsigned char fakeCallerClosure[0x40] = {};
    alignas(8) unsigned char fakeCClosure[0x40] = {};
    put(fakeString, layout.tstringLength, uint32_t(2));
    std::memcpy(fakeString + layout.tstringData, "ab", 2);
    put(fakeArgString, layout.tstringLength, uint32_t(7));
    std::memcpy(fakeArgString + layout.tstringData, "success", 7);
    put(fakeCClosure, layout.closureIsC, uint8_t(1));
    // Caller frame registers: [0] "ab", [1] 6, [2] nil, [3] true.
    put(fakeStateBytes + 0x100, 0, static_cast<const void*>(fakeString));
    put(fakeStateBytes + 0x100, layout.tvalueTag, uint32_t(5));
    put(fakeStateBytes + 0x110, 0, double(6));
    put(fakeStateBytes + 0x110, layout.tvalueTag, uint32_t(3));
    put(fakeStateBytes + 0x120, layout.tvalueTag, uint32_t(0));
    put(fakeStateBytes + 0x130, 0, uint32_t(1));
    put(fakeStateBytes + 0x130, layout.tvalueTag, uint32_t(1));
    // base_ci = 0x20 (caller Lua frame), ci = 0x50 (this C frame).
    put(fakeStateBytes + 0x20, layout.callInfoBase,
        reinterpret_cast<char*>(fakeStateBytes + 0x100));
    put(fakeStateBytes + 0x20, layout.callInfoFunc,
        reinterpret_cast<char*>(fakeStateBytes + 0xf0));
    put(fakeStateBytes + 0xf0, 0, static_cast<void*>(fakeCallerClosure));
    put(fakeStateBytes + 0x50, layout.callInfoFunc,
        reinterpret_cast<char*>(fakeStateBytes + 0x140));
    put(fakeStateBytes + 0x140, 0, static_cast<void*>(fakeCClosure));
    put(fakeStateBytes + 0x50, layout.callInfoBase,
        reinterpret_cast<char*>(fakeStateBytes + 0x150));
    put(fakeStateBytes, layout.stateCi, reinterpret_cast<char*>(fakeStateBytes + 0x50));
    put(fakeStateBytes, layout.stateBaseCi, reinterpret_cast<char*>(fakeStateBytes + 0x20));
    put(fakeStateBytes, layout.stateBase, reinterpret_cast<const char*>(fakeStateBytes + 0x150));
    put(fakeStateBytes, layout.stateTop, reinterpret_cast<char*>(fakeStateBytes + 0x1b0));
    // Argument 3 of the C call: "success".
    put(fakeStateBytes + 0x150 + 2 * 16, 0, static_cast<const void*>(fakeArgString));
    put(fakeStateBytes + 0x150 + 2 * 16, layout.tvalueTag, uint32_t(5));

    // getstack(1, 1) -> register 0 of the caller ("ab").
    g_fakeLuau.argTypes = {0, 3};
    g_fakeLuau.checkInts[0] = 1;
    g_fakeLuau.checkInts[1] = 1;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getstack")(state), 1);
    CHECK_EQ(g_fakeLuau.strings.back(), std::string("ab"));
    g_fakeLuau.checkInts[1] = 2;
    g_fakeLuau.numbers.clear();
    CHECK_EQ(fn("getstack")(state), 1);
    CHECK_EQ(g_fakeLuau.numbers.back(), 6.0);
    g_fakeLuau.checkInts[1] = 4;
    g_fakeLuau.booleans.clear();
    CHECK_EQ(fn("getstack")(state), 1);
    CHECK_EQ(g_fakeLuau.booleans.back(), 1);
    g_fakeLuau.checkInts[1] = 9;
    g_fakeLuau.pushNilCount = 0;
    CHECK_EQ(fn("getstack")(state), 1);
    CHECK_EQ(g_fakeLuau.pushNilCount, 1);
    // getstack(1) -> table of the four live registers (nil or LUA_TNONE).
    g_fakeLuau.argTypes = {0, 0};
    g_fakeLuau.modelTables = true;
    g_fakeLuau.stack.clear();
    g_fakeLuau.tables.clear();
    CHECK_EQ(fn("getstack")(state), 1);
    CHECK_EQ(g_fakeLuau.tables.size(), size_t(1));
    if (!g_fakeLuau.tables.empty()) {
      const auto& table = g_fakeLuau.tables[0];
      CHECK_EQ(table.size(), size_t(4));
      if (table.size() == 4) {
        CHECK_EQ(table[0], std::string("ab"));
        CHECK_EQ(table[1], std::string("6"));
        CHECK_EQ(table[3], std::string("true"));
      }
    }
    g_fakeLuau.modelTables = false;
    g_fakeLuau.argTypes = {0, -1};
    g_fakeLuau.stack.clear();
    g_fakeLuau.tables.clear();
    g_fakeLuau.modelTables = true;
    CHECK_EQ(fn("getstack")(state), 1);
    CHECK_EQ(g_fakeLuau.tables.size(), size_t(1));
    if (!g_fakeLuau.tables.empty()) CHECK_EQ(g_fakeLuau.tables[0].size(), size_t(4));
    g_fakeLuau.modelTables = false;
    // level 0 is the C closure itself -> rejected; out-of-range levels raise.
    g_fakeLuau.argTypes = {0, 3};
    g_fakeLuau.checkInts[0] = 0;
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getstack")(state), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK(g_fakeLuau.strings.back().find("C closures") != std::string::npos);
    g_fakeLuau.checkInts[0] = 5;
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("getstack")(state), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK(g_fakeLuau.strings.back().find("level out of range") != std::string::npos);
    // setstack(1, 1, "success") overwrites register 0 with argument 3's TValue.
    g_fakeLuau.checkInts[0] = 1;
    g_fakeLuau.checkInts[1] = 1;
    CHECK_EQ(fn("setstack")(state), 0);
    void* overwritten = nullptr;
    std::memcpy(&overwritten, fakeStateBytes + 0x100, sizeof(void*));
    CHECK(overwritten == static_cast<void*>(fakeArgString));
    uint32_t overwrittenTag = 0;
    std::memcpy(&overwrittenTag, fakeStateBytes + 0x100 + layout.tvalueTag, sizeof(uint32_t));
    CHECK_EQ(overwrittenTag, uint32_t(5));
    g_fakeLuau.checkInts[1] = 9;
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(fn("setstack")(state), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK(g_fakeLuau.strings.back().find("index out of range") != std::string::npos);
    g_fakeLuau.argTypes.clear();
    g_fakeLuau.checkInts[0] = 3;
    g_fakeLuau.checkInts[1] = 4;
  }

  // getthreadidentity / setthreadidentity read/write the Roblox thread data
  // (L + StateThreadData -> int identity at +ThreadDataIdentity, capability
  // mask at +ThreadDataCapabilities) and re-apply the OS thread's security
  // context when it currently belongs to the thread.
  {
    const LuauVm::Layout layout{};
    alignas(16) unsigned char fakeStateBytes[0x80] = {};
    auto* state = reinterpret_cast<LuauVm::State*>(fakeStateBytes);
    alignas(16) unsigned char fakeThreadData[0xb8] = {};
    alignas(16) unsigned char fakeContext[0x40] = {};
    auto put = [](void* base, uint64_t offset, const auto& value) {
      std::memcpy(static_cast<char*>(base) + offset, &value, sizeof(value));
    };
    auto get = [](const void* base, uint64_t offset, auto& out) {
      std::memcpy(&out, static_cast<const char*>(base) + offset, sizeof(out));
    };
    put(fakeStateBytes, layout.stateThreadData, static_cast<void*>(fakeThreadData));
    put(fakeThreadData, layout.threadDataIdentity, int32_t(8));
    put(fakeThreadData, layout.threadDataCapabilities, uint64_t(0x203fffffffffff3fULL));
    g_fakeLuau.threadContext = fakeContext;

    // getthreadidentity -> the identity stored in the thread data (8).
    g_fakeLuau.integers.clear();
    CHECK_EQ(fn("getthreadidentity")(state), 1);
    CHECK_EQ(g_fakeLuau.integers.back(), 8);
    // Aliases are bound to the same closure (no separate registration) and
    // appear in the globals right after their primary name.
    CHECK_EQ(fnIndex("getidentity"), static_cast<size_t>(-1));
    CHECK_EQ(fnIndex("getthreadcontext"), static_cast<size_t>(-1));
    CHECK_EQ(fnIndex("get_thread_identity"), static_cast<size_t>(-1));
    CHECK_EQ(fnIndex("setidentity"), static_cast<size_t>(-1));
    CHECK_EQ(fnIndex("setthreadcontext"), static_cast<size_t>(-1));
    CHECK_EQ(fnIndex("set_thread_identity"), static_cast<size_t>(-1));
    {
      const std::vector<std::string> expected = {
          "getthreadidentity", "getidentity", "getthreadcontext", "get_thread_identity",
          "setthreadidentity", "setidentity", "setthreadcontext", "set_thread_identity"};
      size_t start = g_fakeLuau.globals.size();
      for (size_t i = 0; i < g_fakeLuau.globals.size(); ++i) {
        if (g_fakeLuau.globals[i] == "getthreadidentity") {
          start = i;
          break;
        }
      }
      CHECK(start + expected.size() <= g_fakeLuau.globals.size());
      for (size_t i = 0; i < expected.size() && start + i < g_fakeLuau.globals.size(); ++i) {
        CHECK_EQ(g_fakeLuau.globals[start + i], expected[i]);
      }
    }

    // Without thread data the identity reads as 0.
    put(fakeStateBytes, layout.stateThreadData, static_cast<void*>(nullptr));
    g_fakeLuau.integers.clear();
    CHECK_EQ(fn("getthreadidentity")(state), 1);
    CHECK_EQ(g_fakeLuau.integers.back(), 0);
    put(fakeStateBytes, layout.stateThreadData, static_cast<void*>(fakeThreadData));

    // setthreadidentity(2): identity + capability mask from the identity table.
    g_fakeLuau.checkInts[0] = 2;
    g_fakeLuau.capabilityIdentities.clear();
    g_fakeLuau.enterContextCalls = 0;
    put(fakeContext, layout.threadContextState, static_cast<void*>(&fakeContext));
    CHECK_EQ(fn("setthreadidentity")(state), 0);
    int32_t identity = 0;
    uint64_t caps = 0;
    get(fakeThreadData, layout.threadDataIdentity, identity);
    get(fakeThreadData, layout.threadDataCapabilities, caps);
    CHECK_EQ(identity, 2);
    CHECK_EQ(caps, uint64_t(0x003fffffffffff00ULL));
    CHECK_EQ(g_fakeLuau.capabilityIdentities.size(), size_t(1));
    CHECK_EQ(g_fakeLuau.capabilityIdentities[0], 2);
    // The security context belongs to another thread -> not re-applied.
    CHECK_EQ(g_fakeLuau.enterContextCalls, 0);
    // setthreadidentity(8) with the context owned by this thread -> re-applied.
    g_fakeLuau.checkInts[0] = 8;
    put(fakeContext, layout.threadContextState, static_cast<void*>(state));
    CHECK_EQ(fn("setthreadidentity")(state), 0);
    get(fakeThreadData, layout.threadDataIdentity, identity);
    get(fakeThreadData, layout.threadDataCapabilities, caps);
    CHECK_EQ(identity, 8);
    CHECK_EQ(caps, uint64_t(0x203fffffffffff3fULL));
    CHECK_EQ(g_fakeLuau.enterContextCalls, 1);
    CHECK_EQ(g_fakeLuau.contextThreads.back(), state);
    // Arbitrary identities are accepted (sUNC sets 999999): the identity bits
    // are dropped while the sandbox capabilities stay.
    g_fakeLuau.checkInts[0] = 999999;
    CHECK_EQ(fn("setthreadidentity")(state), 0);
    get(fakeThreadData, layout.threadDataIdentity, identity);
    get(fakeThreadData, layout.threadDataCapabilities, caps);
    CHECK_EQ(identity, 999999);
    CHECK_EQ(caps, uint64_t(0x003fffffffffff00ULL));
    // Identity 3 grants RobloxPlace (0xb) plus the high identity bits.
    g_fakeLuau.checkInts[0] = 3;
    CHECK_EQ(fn("setthreadidentity")(state), 0);
    get(fakeThreadData, layout.threadDataCapabilities, caps);
    CHECK_EQ(caps, uint64_t(0x303fffffffffff0bULL));
    // Without thread data setthreadidentity is a no-op.
    put(fakeStateBytes, layout.stateThreadData, static_cast<void*>(nullptr));
    g_fakeLuau.enterContextCalls = 0;
    g_fakeLuau.checkInts[0] = 5;
    CHECK_EQ(fn("setthreadidentity")(state), 0);
    CHECK_EQ(g_fakeLuau.enterContextCalls, 0);

    // initializeThreadIdentity gives a new executor thread the default
    // identity and the unsandboxed script capabilities plus its table entry.
    alignas(16) unsigned char newStateBytes[0x80] = {};
    auto* newState = reinterpret_cast<LuauVm::State*>(newStateBytes);
    alignas(16) unsigned char newThreadData[0xb8] = {};
    put(newStateBytes, layout.stateThreadData, static_cast<void*>(newThreadData));
    CHECK(env.initializeThreadIdentity(newState, 8));
    get(newThreadData, layout.threadDataIdentity, identity);
    get(newThreadData, layout.threadDataCapabilities, caps);
    CHECK_EQ(identity, 8);
    CHECK_EQ(caps, uint64_t(0x203fffffffffff3fULL));
    CHECK(env.initializeThreadIdentity(newState, 2));
    get(newThreadData, layout.threadDataCapabilities, caps);
    CHECK_EQ(caps, uint64_t(0x003fffffffffff00ULL));
    alignas(16) unsigned char bareStateBytes[0x80] = {};
    CHECK(!env.initializeThreadIdentity(bareStateBytes, 8));

    // enterThreadContext / leaveThreadContext push and pop the thread's
    // security context (no thread data -> nothing applied).
    alignas(16) unsigned char snapshot[0x40] = {};
    g_fakeLuau.enterContextCalls = 0;
    g_fakeLuau.leaveContextCalls = 0;
    CHECK(env.enterThreadContext(newState, snapshot));
    CHECK_EQ(g_fakeLuau.enterContextCalls, 1);
    CHECK_EQ(g_fakeLuau.contextThreads.back(), newState);
    CHECK_EQ(g_fakeLuau.contextSnapshots.back(), static_cast<void*>(snapshot));
    env.leaveThreadContext(snapshot);
    CHECK_EQ(g_fakeLuau.leaveContextCalls, 1);
    CHECK_EQ(g_fakeLuau.contextSnapshots.back(), static_cast<void*>(snapshot));
    CHECK(!env.enterThreadContext(bareStateBytes, snapshot));
    CHECK_EQ(g_fakeLuau.enterContextCalls, 1);
    g_fakeLuau.threadContext = nullptr;

    // coroutine.resume switches into the resumed coroutine's thread context
    // and restores the caller's context afterwards.
    alignas(16) unsigned char coStateBytes[0x80] = {};
    auto* coState = reinterpret_cast<LuauVm::State*>(coStateBytes);
    alignas(16) unsigned char coThreadData[0xb8] = {};
    put(coStateBytes, layout.stateThreadData, static_cast<void*>(coThreadData));
    g_fakeLuau.argTypes = {9};
    g_fakeLuau.toThreadResult = coState;
    g_fakeLuau.getTopValue = 2;
    g_fakeLuau.enterContextCalls = 0;
    g_fakeLuau.leaveContextCalls = 0;
    g_fakeLuau.ops.clear();
    CHECK_EQ(fn("resume")(&fakeState), 2);
    CHECK_EQ(g_fakeLuau.enterContextCalls, 1);
    CHECK_EQ(g_fakeLuau.contextThreads.back(), coState);
    CHECK_EQ(g_fakeLuau.leaveContextCalls, 1);
    {
      int enterIndex = -1;
      int callIndex = -1;
      int leaveIndex = -1;
      for (size_t i = 0; i < g_fakeLuau.ops.size(); ++i) {
        if (g_fakeLuau.ops[i] == "entercontext") enterIndex = static_cast<int>(i);
        if (g_fakeLuau.ops[i] == "call:2:-1") callIndex = static_cast<int>(i);
        if (g_fakeLuau.ops[i] == "leavecontext") leaveIndex = static_cast<int>(i);
      }
      CHECK(enterIndex >= 0 && callIndex > enterIndex && leaveIndex > callIndex);
    }
    // Not a coroutine thread -> forwarded without a context switch.
    g_fakeLuau.toThreadResult = nullptr;
    g_fakeLuau.enterContextCalls = 0;
    g_fakeLuau.leaveContextCalls = 0;
    CHECK_EQ(fn("resume")(&fakeState), 2);
    CHECK_EQ(g_fakeLuau.enterContextCalls, 0);
    CHECK_EQ(g_fakeLuau.leaveContextCalls, 0);

    // coroutine.wrap creates the coroutine through the wrapped create and
    // returns a two-upvalue invoker over the wrapped resume.
    g_fakeLuau.argTypes = {7};
    g_fakeLuau.getTopValue = 1;
    g_fakeLuau.values.clear();
    g_fakeLuau.ops.clear();
    CHECK_EQ(fn("wrap")(&fakeState), 1);
    const size_t invokeIndex = g_fakeLuau.registered.size() - 1;
    CHECK_EQ(g_fakeLuau.registered[invokeIndex], std::string("wrap"));
    CHECK_EQ(g_fakeLuau.nupvalues[invokeIndex], 2);
    CHECK_EQ(g_fakeLuau.values.size(), size_t(3));
    if (g_fakeLuau.values.size() == 3) {
      CHECK_EQ(g_fakeLuau.values[0], -10003);  // wrapped coroutine.create
      CHECK_EQ(g_fakeLuau.values[1], -1);      // coroutine thread
      CHECK_EQ(g_fakeLuau.values[2], -10004);  // wrapped coroutine.resume
    }
    {
      int insertIndex = -1;
      int callIndex = -1;
      int setTopIndex = -1;
      for (size_t i = 0; i < g_fakeLuau.ops.size(); ++i) {
        if (g_fakeLuau.ops[i] == "insert:1") insertIndex = static_cast<int>(i);
        if (g_fakeLuau.ops[i] == "call:1:1") callIndex = static_cast<int>(i);
        if (g_fakeLuau.ops[i] == "settop:1") setTopIndex = static_cast<int>(i);
      }
      CHECK(insertIndex >= 0 && callIndex > insertIndex && setTopIndex > callIndex);
    }
    auto invoke = g_fakeLuau.functions[invokeIndex];
    // Success path: resume returned true, "ok", 42 -> the results are returned.
    g_fakeLuau.modelTables = true;
    g_fakeLuau.stack.clear();
    g_fakeLuau.stack.push_back({0, "true", -1});
    g_fakeLuau.stack.push_back({0, "ok", -1});
    g_fakeLuau.stack.push_back({0, "42", -1});
    g_fakeLuau.argTypes = {1, 5, 3};
    g_fakeLuau.argBooleans = {1};
    g_fakeLuau.getTopValue = 3;
    g_fakeLuau.errorCount = 0;
    CHECK_EQ(invoke(&fakeState), 3);
    CHECK_EQ(g_fakeLuau.errorCount, 0);
    // Error path: resume returned false, "boom" -> raised with the caller's
    // position prefix, like Roblox's coroutine.wrap.
    g_fakeLuau.stack.clear();
    g_fakeLuau.stack.push_back({0, "false", -1});
    g_fakeLuau.stack.push_back({0, "boom", -1});
    g_fakeLuau.argTypes = {1, 5};
    g_fakeLuau.argBooleans = {0};
    g_fakeLuau.errorCount = 0;
    g_fakeLuau.strings.clear();
    CHECK_EQ(invoke(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.errorCount, 1);
    CHECK_EQ(g_fakeLuau.errorMessage, std::string("test:1: boom"));
    g_fakeLuau.modelTables = false;
    g_fakeLuau.argTypes.clear();
    g_fakeLuau.argBooleans.clear();
    g_fakeLuau.getTopValue = 0;
    g_fakeLuau.checkInts[0] = 3;
    g_fakeLuau.checkInts[1] = 4;
  }

  // request through the injected platform HTTP handler (http_request aliases it).
  executor::HttpRequest capturedRequest;
  executor::HttpResponse cannedResponse;
  cannedResponse.status = 200;
  cannedResponse.body = "hello body";
  cannedResponse.headers = {{"content-type", "text/plain"}, {"x-test", "1"}};
  bool httpOk = true;
  int httpCalls = 0;
  executor::LuauEnvironment::Platform httpPlatform;
  httpPlatform.httpRequest = [&](const executor::HttpRequest& request,
                                 executor::HttpResponse& response, std::string& error) {
    ++httpCalls;
    capturedRequest = request;
    if (!httpOk) {
      error = "connection refused";
      return false;
    }
    response = cannedResponse;
    return true;
  };
  env.setPlatform(httpPlatform);
  g_fakeLuau.modelTables = true;
  g_fakeLuau.fields = {
      {"Url", {5, "https://example.test/api"}},
      {"Method", {5, "post"}},
      {"Body", {5, "payload"}},
      {"Headers", {6, ""}},
  };
  g_fakeLuau.headerPairs = {{"Content-Type", "application/json"}, {"X-Custom", "abc"}};
  g_fakeLuau.nextIndex = 0;
  g_fakeLuau.stack.clear();
  g_fakeLuau.tables.clear();
  g_fakeLuau.integers.clear();
  g_fakeLuau.booleans.clear();
  g_fakeLuau.strings.clear();
  g_fakeLuau.fieldSets.clear();
  g_fakeLuau.ops.clear();
  CHECK_EQ(fn("request")(&fakeState), 1);
  CHECK_EQ(httpCalls, 1);
  CHECK_EQ(capturedRequest.url, std::string("https://example.test/api"));
  CHECK_EQ(capturedRequest.method, std::string("POST"));
  CHECK_EQ(capturedRequest.body, std::string("payload"));
  CHECK_EQ(capturedRequest.headers.size(), size_t(2));
  if (capturedRequest.headers.size() == 2) {
    CHECK_EQ(capturedRequest.headers[0].first, std::string("Content-Type"));
    CHECK_EQ(capturedRequest.headers[0].second, std::string("application/json"));
    CHECK_EQ(capturedRequest.headers[1].first, std::string("X-Custom"));
    CHECK_EQ(capturedRequest.headers[1].second, std::string("abc"));
  }
  CHECK_EQ(g_fakeLuau.booleans.back(), 1);
  CHECK_EQ(g_fakeLuau.integers.back(), 200);
  bool sawSuccess = false;
  bool sawStatus = false;
  bool sawBody = false;
  bool sawHeaders = false;
  bool sawContentType = false;
  bool sawXTest = false;
  for (const auto& field : g_fakeLuau.fieldSets) {
    if (field.second == "Success") sawSuccess = true;
    if (field.second == "StatusCode") sawStatus = true;
    if (field.second == "Body") sawBody = true;
    if (field.second == "Headers") sawHeaders = true;
    if (field.second == "content-type") sawContentType = true;
    if (field.second == "x-test") sawXTest = true;
  }
  CHECK(sawSuccess);
  CHECK(sawStatus);
  CHECK(sawBody);
  CHECK(sawHeaders);
  CHECK(sawContentType);
  CHECK(sawXTest);
  bool sawBodyText = false;
  bool sawHeaderValue = false;
  for (const auto& text : g_fakeLuau.strings) {
    if (text == "hello body") sawBodyText = true;
    if (text == "text/plain") sawHeaderValue = true;
  }
  CHECK(sawBodyText);
  CHECK(sawHeaderValue);
  // Non-2xx statuses are successful requests with Success = false.
  cannedResponse.status = 404;
  g_fakeLuau.nextIndex = 0;
  g_fakeLuau.booleans.clear();
  CHECK_EQ(fn("request")(&fakeState), 1);
  CHECK_EQ(g_fakeLuau.booleans.back(), 0);
  CHECK_EQ(g_fakeLuau.integers.back(), 404);
  cannedResponse.status = 200;
  // Transport failures raise with the handler's message.
  httpOk = false;
  g_fakeLuau.errorCount = 0;
  g_fakeLuau.strings.clear();
  g_fakeLuau.nextIndex = 0;
  CHECK_EQ(fn("request")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  CHECK(g_fakeLuau.strings.back().find("request: connection refused") != std::string::npos);
  httpOk = true;
  // Defaults: GET, no body, no headers.
  g_fakeLuau.fields = {{"Url", {5, "https://example.test/"}}};
  g_fakeLuau.nextIndex = 0;
  capturedRequest = executor::HttpRequest{};
  CHECK_EQ(fn("request")(&fakeState), 1);
  CHECK_EQ(capturedRequest.method, std::string("GET"));
  CHECK_EQ(capturedRequest.url, std::string("https://example.test/"));
  CHECK(capturedRequest.body.empty());
  CHECK(capturedRequest.headers.empty());
  // A missing Url raises before calling the handler.
  g_fakeLuau.fields = {{"Method", {5, "get"}}};
  g_fakeLuau.errorCount = 0;
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("request")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  CHECK(g_fakeLuau.strings.back().find("Url") != std::string::npos);
  // Without a platform handler the closure raises.
  env.setPlatform(executor::LuauEnvironment::Platform{});
  g_fakeLuau.fields = {{"Url", {5, "https://example.test/"}}};
  g_fakeLuau.errorCount = 0;
  g_fakeLuau.strings.clear();
  CHECK_EQ(fn("request")(&fakeState), 0);
  CHECK_EQ(g_fakeLuau.errorCount, 1);
  CHECK(g_fakeLuau.strings.back().find("not available") != std::string::npos);
  g_fakeLuau.modelTables = false;
  g_fakeLuau.fields.clear();
  g_fakeLuau.headerPairs.clear();
  g_fakeLuau.stack.clear();

  // coroutine.create/wrap and task.spawn/defer/delay wrappers.
  const size_t createIndex = registeredIndex("create");
  const size_t wrapIndex = registeredIndex("wrap");
  const size_t spawnIndex = registeredIndex("spawn");
  const size_t deferIndex = registeredIndex("defer");
  const size_t delayIndex = registeredIndex("delay");
  CHECK(createIndex != static_cast<size_t>(-1));
  CHECK(wrapIndex != static_cast<size_t>(-1));
  CHECK(spawnIndex != static_cast<size_t>(-1));
  CHECK(deferIndex != static_cast<size_t>(-1));
  CHECK(delayIndex != static_cast<size_t>(-1));
  if (createIndex != static_cast<size_t>(-1) && wrapIndex != static_cast<size_t>(-1) &&
      spawnIndex != static_cast<size_t>(-1) && deferIndex != static_cast<size_t>(-1) &&
      delayIndex != static_cast<size_t>(-1)) {
    CHECK(g_fakeLuau.continuations[createIndex] == nullptr);
    CHECK(g_fakeLuau.continuations[wrapIndex] == nullptr);
    CHECK(g_fakeLuau.continuations[spawnIndex] != nullptr);
    CHECK(g_fakeLuau.continuations[deferIndex] != nullptr);
    CHECK(g_fakeLuau.continuations[delayIndex] != nullptr);
    CHECK_EQ(g_fakeLuau.nupvalues[createIndex], 1);
    // coroutine.create(f): shim the function, then call the real create.
    LuauVm::CFunc coroutineCreate = g_fakeLuau.functions[createIndex];
    g_fakeLuau.ops.clear();
    g_fakeLuau.checkTypeCalls.clear();
    g_fakeLuau.argTypes = {7};
    g_fakeLuau.callyieldableResult = 0;
    CHECK_EQ(coroutineCreate(&fakeState), 1);
    CHECK_EQ(g_fakeLuau.checkTypeCalls.size(), size_t(1));
    CHECK_EQ(g_fakeLuau.checkTypeCalls[0].first, 1);
    CHECK_EQ(g_fakeLuau.checkTypeCalls[0].second, 7);
    CHECK_EQ(g_fakeLuau.ops.size(), size_t(6));
    CHECK_EQ(g_fakeLuau.ops[0], std::string("pushvalue:1"));
    CHECK_EQ(g_fakeLuau.ops[1], std::string("cclosure:coroutine:1"));
    CHECK_EQ(g_fakeLuau.ops[2], std::string("replace:1"));
    CHECK_EQ(g_fakeLuau.ops[3], std::string("pushvalue:-10003"));
    CHECK_EQ(g_fakeLuau.ops[4], std::string("insert:1"));
    CHECK_EQ(g_fakeLuau.ops[5], std::string("call:1:1"));
    // The shim registers the thread it runs on (checkcaller) and forwards.
    CHECK(g_fakeLuau.continuations.back() != nullptr);
    LuauVm::Continuation shimCont = g_fakeLuau.continuations.back();
    int coroutineThread = 0;
    CHECK(!env.isExecutorThread(&coroutineThread));
    g_fakeLuau.ops.clear();
    g_fakeLuau.getTopValue = 0;
    g_fakeLuau.callyieldableResult = 0;
    CHECK_EQ(g_fakeLuau.functions.back()(&coroutineThread), 0);
    CHECK(env.isExecutorThread(&coroutineThread));
    CHECK_EQ(g_fakeLuau.ops.size(), size_t(3));
    CHECK_EQ(g_fakeLuau.ops[0], std::string("pushvalue:-10003"));
    CHECK_EQ(g_fakeLuau.ops[1], std::string("insert:1"));
    CHECK_EQ(g_fakeLuau.ops[2], std::string("callyieldable:0:-1"));
    // Continuation returns the results the wrapped call left on the stack.
    g_fakeLuau.getTopValue = 2;
    CHECK_EQ(shimCont(&fakeState, 0), 2);
    CHECK_EQ(shimCont(&fakeState, -1), 2);
    // coroutine.wrap(f): creates the coroutine through the wrapped create and
    // returns a two-upvalue invoker over the wrapped resume.
    CHECK_EQ(g_fakeLuau.nupvalues[wrapIndex], 2);
    g_fakeLuau.ops.clear();
    g_fakeLuau.callyieldableResult = 0;
    g_fakeLuau.argTypes = {7};
    CHECK_EQ(g_fakeLuau.functions[wrapIndex](&fakeState), 1);
    CHECK_EQ(g_fakeLuau.ops.size() >= 4, true);
    CHECK_EQ(g_fakeLuau.ops[0], std::string("pushvalue:-10003"));
    CHECK_EQ(g_fakeLuau.ops[1], std::string("insert:1"));
    CHECK_EQ(g_fakeLuau.ops[2], std::string("call:1:1"));
    CHECK_EQ(g_fakeLuau.ops[3], std::string("settop:1"));
    // task.spawn(f, ...): shims arg 1 and yields through lua_callyieldable.
    LuauVm::CFunc taskSpawn = g_fakeLuau.functions[spawnIndex];
    g_fakeLuau.ops.clear();
    g_fakeLuau.argTypes = {7};
    g_fakeLuau.callyieldableResult = -1;
    g_fakeLuau.getTopValue = 1;
    CHECK_EQ(taskSpawn(&fakeState), -1);
    CHECK_EQ(g_fakeLuau.ops.size(), size_t(6));
    CHECK_EQ(g_fakeLuau.ops[0], std::string("pushvalue:1"));
    CHECK_EQ(g_fakeLuau.ops[1], std::string("cclosure:task:1"));
    CHECK_EQ(g_fakeLuau.ops[2], std::string("replace:1"));
    CHECK_EQ(g_fakeLuau.ops[3], std::string("pushvalue:-10003"));
    CHECK_EQ(g_fakeLuau.ops[4], std::string("insert:1"));
    CHECK_EQ(g_fakeLuau.ops[5], std::string("callyieldable:1:-1"));
    // task.delay(t, f, ...): shims arg 2.
    LuauVm::CFunc taskDelay = g_fakeLuau.functions[delayIndex];
    g_fakeLuau.ops.clear();
    g_fakeLuau.argTypes = {1, 7};
    g_fakeLuau.callyieldableResult = 0;
    g_fakeLuau.getTopValue = 2;
    CHECK_EQ(taskDelay(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.ops.size(), size_t(6));
    CHECK_EQ(g_fakeLuau.ops[0], std::string("pushvalue:2"));
    CHECK_EQ(g_fakeLuau.ops[1], std::string("cclosure:task:1"));
    CHECK_EQ(g_fakeLuau.ops[2], std::string("replace:2"));
    CHECK_EQ(g_fakeLuau.ops[3], std::string("pushvalue:-10003"));
    CHECK_EQ(g_fakeLuau.ops[4], std::string("insert:1"));
    CHECK_EQ(g_fakeLuau.ops[5], std::string("callyieldable:2:-1"));
    // Non-function arguments are forwarded to the real task.delay untouched.
    g_fakeLuau.ops.clear();
    g_fakeLuau.argTypes = {1, 1};
    g_fakeLuau.getTopValue = 2;
    CHECK_EQ(taskDelay(&fakeState), 0);
    CHECK_EQ(g_fakeLuau.ops.size(), size_t(3));
    CHECK_EQ(g_fakeLuau.ops[0], std::string("pushvalue:-10003"));
    CHECK_EQ(g_fakeLuau.ops[1], std::string("insert:1"));
    CHECK_EQ(g_fakeLuau.ops[2], std::string("callyieldable:2:-1"));
    g_fakeLuau.getTopValue = 0;
    g_fakeLuau.argTypes.clear();
  }

  fs::remove_all(workspace, ec);

  LuauVm::Api empty;
  executor::LuauEnvironment broken(empty);
  std::string missingReason;
  CHECK(!broken.install(&fakeState, &missingReason));
  CHECK(!missingReason.empty());
  CHECK(!broken.installed());
  CHECK(!broken.install(nullptr, &missingReason));

  // Without lua_load the environment still installs, minus loadstring.
  LuauVm::Api noLoad = api;
  noLoad.load = nullptr;
  g_fakeLuau.globals.clear();
  g_fakeLuau.registered.clear();
  g_fakeLuau.functions.clear();
  g_fakeLuau.closurePointers.clear();
  g_fakeLuau.fieldSets.clear();
  int secondState = 0;
  executor::LuauEnvironment basic(noLoad);
  CHECK(basic.install(&secondState, &reason));
  CHECK_EQ(g_fakeLuau.globals.size(), nameCount - 3);
  bool hasLoadstring = false;
  bool hasLoadfile = false;
  bool hasDofile = false;
  for (const auto& name : g_fakeLuau.globals) {
    if (name == "loadstring") hasLoadstring = true;
    if (name == "loadfile") hasLoadfile = true;
    if (name == "dofile") hasDofile = true;
  }
  CHECK(!hasLoadstring);
  CHECK(!hasLoadfile);
  CHECK(!hasDofile);

  // Without the filesystem entry points the environment still installs.
  LuauVm::Api noFilesystem = api;
  noFilesystem.error = nullptr;
  g_fakeLuau.globals.clear();
  g_fakeLuau.registered.clear();
  g_fakeLuau.functions.clear();
  g_fakeLuau.closurePointers.clear();
  g_fakeLuau.fieldSets.clear();
  int thirdState = 0;
  executor::LuauEnvironment noFs(noFilesystem);
  CHECK(noFs.install(&thirdState, &reason));
  // Missing luaL_error also disables loadfile/dofile, the clipboard group and request.
  CHECK_EQ(g_fakeLuau.globals.size(), nameCount - 66);
  bool hasReadfile = false;
  bool hasClipboard = false;
  for (const auto& name : g_fakeLuau.globals) {
    if (name == "readfile") hasReadfile = true;
    if (name == "setclipboard") hasClipboard = true;
  }
  CHECK(!hasReadfile);
  CHECK(!hasClipboard);
}

void testLuauCompiler() {
  // Byte-identical to upstream luau-compile --binary -O2 -g0 (release/751)
  // for the same source.
  {
    auto tiny = compileLuauSource("return 1 + 2");
    CHECK(tiny.ok);
    const char* expected =
        "0e030000011b010000010a0003410000000400030016000200000001000000000000";
    std::string hex;
    static const char* digits = "0123456789abcdef";
    for (unsigned char c : tiny.bytecode) {
      hex.push_back(digits[c >> 4]);
      hex.push_back(digits[c & 0xF]);
    }
    CHECK_EQ(hex, std::string(expected));
  }
  auto compiled = compileLuauSource("local x = 5\nif x == 5 then return x + 1 end\nreturn 0");
  CHECK(compiled.ok);
  CHECK(!compiled.bytecode.empty());
  CHECK(looksLikeLuauBytecode(compiled.bytecode));
  auto image = parseLuauBytecode(compiled.bytecode);
  CHECK(image.has_value());
  if (image) {
    CHECK_EQ(static_cast<int>(image->version), 14);
    CHECK_EQ(static_cast<int>(image->typesVersion), 3);
  }
  auto bad = compileLuauSource("local x = ");
  CHECK(!bad.ok);
  CHECK(!bad.error.empty());
  CHECK(bad.error.find(':') != std::string::npos);
  CHECK(!looksLikeLuauBytecode(bad.bytecode));

  uint8_t lookup[256];
  uint8_t decode[256];
  for (int wire = 0; wire < 256; ++wire) lookup[wire] = static_cast<uint8_t>(wire * 7 + 3);
  for (int internal = 0; internal < 256; ++internal) decode[internal] = static_cast<uint8_t>(internal * 5 + 1);
  auto map = OpcodeMap::fromTables(lookup, decode);
  CHECK(map.has_value());
  if (map && image) {
    auto encoded = encodeBytecodeForBuild(compiled.bytecode, *map);
    CHECK(encoded.has_value());
    if (encoded) {
      CHECK_EQ(encoded->size(), compiled.bytecode.size() + (compiled.bytecode.size() >= 0x118 ? 24 : 0));
      CHECK(encoded->compare(0, compiled.bytecode.size(), compiled.bytecode) != 0);
      std::string decoded(*encoded);
      for (const BytecodeProto& proto : image->protos) {
        for (size_t i = 0; i < proto.codeCount;) {
          size_t at = proto.codeOffset + i * 4;
          uint8_t std = map->decode(static_cast<uint8_t>(decoded[at]));
          decoded[at] = static_cast<char>(std);
          i += static_cast<size_t>(luauOpLength(std));
        }
      }
      CHECK(decoded.compare(0, compiled.bytecode.size(), compiled.bytecode) == 0);
    }
  }

  // Two-word comparison instructions (JUMPXEQKN / JUMPXEQKS) keep their AUX
  // constant indices through the encode/decode round trip.
  auto cmp = compileLuauSource(
      "local function check(s, n)\n"
      "  if s == \"abc\" then return n == 7 end\n"
      "  return false\n"
      "end\n"
      "return check(\"abc\", 7)");
  CHECK(cmp.ok);
  auto cmpImage = parseLuauBytecode(cmp.bytecode);
  CHECK(cmpImage.has_value());
  if (cmp.ok && cmpImage && map) {
    auto encoded = encodeBytecodeForBuild(cmp.bytecode, *map);
    CHECK(encoded.has_value());
    if (encoded) {
      std::string decoded(*encoded);
      bool sawTwoWord = false;
      for (const BytecodeProto& proto : cmpImage->protos) {
        for (size_t i = 0; i < proto.codeCount;) {
          size_t at = proto.codeOffset + i * 4;
          uint8_t std = map->decode(static_cast<uint8_t>(decoded[at]));
          if (luauOpLength(std) == 2) sawTwoWord = true;
          decoded[at] = static_cast<char>(std);
          i += static_cast<size_t>(luauOpLength(std));
        }
      }
      CHECK(sawTwoWord);
      CHECK(decoded.compare(0, cmp.bytecode.size(), cmp.bytecode) == 0);
    }
  }

  // A local initialized from a computed constant expression (a folded string
  // concatenation) stays materialized in a register so debug.getstack can
  // observe it, while literal constants still fold away and keep the constant
  // table order debug.getconstants exposes.
  {
    auto stats = [](const LuauCompileResult& result, size_t& minCode, int& loadk) {
      minCode = 0;
      loadk = 0;
      auto img = parseLuauBytecode(result.bytecode);
      if (!img) return false;
      size_t best = static_cast<size_t>(-1);
      for (const BytecodeProto& proto : img->protos) {
        int count = 0;
        for (size_t i = 0; i < proto.codeCount;) {
          uint32_t word = 0;
          std::memcpy(&word, result.bytecode.data() + proto.codeOffset + i * 4, 4);
          uint8_t op = static_cast<uint8_t>(word & 0xFF);
          if (op == 5) ++count;  // LOP_LOADK
          i += static_cast<size_t>(luauOpLength(op));
        }
        if (proto.codeCount < best) {
          best = proto.codeCount;
          minCode = proto.codeCount;
          loadk = count;
        }
      }
      return true;
    };
    auto materialized = compileLuauSource("local function f()\n  local b = \"t\" .. \"e\"\nend\nreturn f", 1, 2);
    auto foldedLiteral = compileLuauSource("local function f()\n  local b = \"te\"\nend\nreturn f", 1, 2);
    CHECK(materialized.ok);
    CHECK(foldedLiteral.ok);
    size_t minCode = 0;
    int loadk = 0;
    if (stats(materialized, minCode, loadk)) {
      CHECK_EQ(minCode, size_t(2));
      CHECK_EQ(loadk, 1);
    }
    if (stats(foldedLiteral, minCode, loadk)) {
      CHECK_EQ(minCode, size_t(1));
      CHECK_EQ(loadk, 0);
    }
  }
}

std::atomic<int> gOriginalPostResumeCalls{0};

void originalPostResume(void*) {
  gOriginalPostResumeCalls.fetch_add(1);
}

class DispatchBackend : public executor::VmBackend {
 public:
  void* slot = nullptr;
  std::thread::id prepareThread;
  std::thread::id loadThread;
  std::thread::id resumeThread;
  void* resumeFrom = nullptr;
  std::string chunk;
  std::string loaded;
  int loadCount = 0;
  int resumeStatus = 0;
  std::string error = "backend error";

  bool available(std::string&) const override { return true; }
  bool prepare(void*, std::string*) override {
    prepareThread = std::this_thread::get_id();
    return true;
  }
  void* globalState() override { return this; }
  std::optional<uintptr_t> dispatchSlot(void*) override {
    return reinterpret_cast<uintptr_t>(&slot);
  }
  void* newThread(void*, void*) override { return this; }
  int load(void*, std::string_view name, std::string_view source) override {
    loadThread = std::this_thread::get_id();
    chunk = std::string(name);
    loaded = std::string(source);
    ++loadCount;
    return 0;
  }
  int resume(void*, void* from, int) override {
    resumeThread = std::this_thread::get_id();
    resumeFrom = from;
    return resumeStatus;
  }
  std::string lastError(void*) override { return error; }
  int identity() const override { return 2; }
  void setIdentity(int) override {}
};

void testVmDispatch() {
  using Thunk = void (*)(void*);

  // Dispatcher: install, chaining, submit through the hook, uninstall.
  gOriginalPostResumeCalls = 0;
  void* slot = reinterpret_cast<void*>(&originalPostResume);
  int ran = 0;
  std::thread::id ranOn;
  void* seenFrom = nullptr;
  executor::VmThreadDispatcher dispatcher(
      [&](const executor::DispatchRequest& request, void* from) {
        ++ran;
        ranOn = std::this_thread::get_id();
        seenFrom = from;
        executor::ExecutionResult result;
        result.success = true;
        result.message = request.payload + "@" + request.chunkName;
        return result;
      });
  CHECK(executor::VmThreadDispatcher::active() == nullptr);
  CHECK(dispatcher.install(reinterpret_cast<uintptr_t>(&slot)));
  CHECK(dispatcher.installed());
  CHECK(executor::VmThreadDispatcher::active() == &dispatcher);
  CHECK(dispatcher.originalCallback() == reinterpret_cast<uintptr_t>(&originalPostResume));
  CHECK(slot != nullptr);
  CHECK(slot != reinterpret_cast<void*>(&originalPostResume));
  CHECK(dispatcher.install(reinterpret_cast<uintptr_t>(&slot)));
  CHECK(dispatcher.originalCallback() == reinterpret_cast<uintptr_t>(&originalPostResume));

  Thunk thunk = reinterpret_cast<Thunk>(slot);
  int fakeThread = 0;
  thunk(&fakeThread);
  CHECK_EQ(gOriginalPostResumeCalls.load(), 1);
  CHECK_EQ(ran, 0);

  std::atomic<bool> stop{false};
  std::thread vmThread([&] {
    while (!stop.load()) {
      void* current = *reinterpret_cast<void* volatile*>(&slot);
      reinterpret_cast<Thunk>(current)(&fakeThread);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });
  executor::ExecutionResult out;
  CHECK(dispatcher.submit({"=chunk", "print(1)"}, out, 2000));
  CHECK(out.success);
  CHECK_EQ(out.message, std::string("print(1)@=chunk"));
  CHECK_EQ(ran, 1);
  CHECK(ranOn == vmThread.get_id());
  CHECK(seenFrom == &fakeThread);
  stop.store(true);
  vmThread.join();
  CHECK(gOriginalPostResumeCalls.load() >= 2);

  dispatcher.uninstall();
  CHECK(!dispatcher.installed());
  CHECK(slot == reinterpret_cast<void*>(&originalPostResume));
  CHECK(executor::VmThreadDispatcher::active() == nullptr);

  // Timeout: the request is cancelled and never runs later.
  int cancelledRan = 0;
  executor::VmThreadDispatcher timeoutDispatcher(
      [&](const executor::DispatchRequest&, void*) {
        ++cancelledRan;
        return executor::ExecutionResult();
      });
  void* timeoutSlot = nullptr;
  CHECK(timeoutDispatcher.install(reinterpret_cast<uintptr_t>(&timeoutSlot)));
  executor::ExecutionResult timedOut;
  CHECK(!timeoutDispatcher.submit({"=x", "y"}, timedOut, 40));
  reinterpret_cast<Thunk>(timeoutSlot)(&fakeThread);
  CHECK_EQ(cancelledRan, 0);
  timeoutDispatcher.uninstall();
  CHECK(timeoutSlot == nullptr);

  // A submit issued from the VM thread runs inline instead of deadlocking.
  executor::VmThreadDispatcher* nestedPtr = nullptr;
  int nestedRan = 0;
  executor::VmThreadDispatcher nestedDispatcher(
      [&](const executor::DispatchRequest& request, void*) {
        executor::ExecutionResult inner;
        inner.success = true;
        if (request.chunkName == "=inner") {
          ++nestedRan;
          return inner;
        }
        executor::ExecutionResult innerResult;
        const bool ok = nestedPtr->submit({"=inner", "x"}, innerResult, 100);
        inner.success = ok && innerResult.success;
        inner.message = "outer";
        return inner;
      });
  nestedPtr = &nestedDispatcher;
  void* nestedSlot = nullptr;
  CHECK(nestedDispatcher.install(reinterpret_cast<uintptr_t>(&nestedSlot)));
  executor::ExecutionResult outerResult;
  std::atomic<bool> submitterDone{false};
  std::thread submitter([&] {
    nestedPtr->submit({"=outer", "y"}, outerResult, 2000);
    submitterDone.store(true);
  });
  while (!submitterDone.load()) {
    reinterpret_cast<Thunk>(nestedSlot)(&fakeThread);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  submitter.join();
  CHECK(outerResult.success);
  CHECK_EQ(outerResult.message, std::string("outer"));
  CHECK_EQ(nestedRan, 1);
  nestedDispatcher.uninstall();

  // ScriptEngine: executes through the hook on the VM thread.
  gOriginalPostResumeCalls = 0;
  auto owned = std::make_unique<DispatchBackend>();
  DispatchBackend* backend = owned.get();
  backend->slot = reinterpret_cast<void*>(&originalPostResume);
  executor::ScriptEngine engine(std::move(owned));
  engine.setDispatchTimeoutMs(2000);
  CHECK_EQ(engine.dispatchTimeoutMs(), 2000);
  CHECK(!engine.dispatchInstalled());

  std::atomic<bool> stopEngine{false};
  int engineThread = 0;
  std::thread vm([&] {
    while (!stopEngine.load()) {
      void* current = *reinterpret_cast<void* volatile*>(&backend->slot);
      reinterpret_cast<Thunk>(current)(&engineThread);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });
  auto result = engine.execute("print('hi')", "=dispatch");
  CHECK(result.ok());
  if (result.ok()) CHECK(result.value().success);
  CHECK(engine.dispatchInstalled());
  CHECK_EQ(backend->loaded, std::string("print('hi')"));
  CHECK_EQ(backend->chunk, std::string("=dispatch"));
  CHECK(backend->prepareThread == vm.get_id());
  CHECK(backend->loadThread == vm.get_id());
  CHECK(backend->resumeThread == vm.get_id());
  CHECK(backend->resumeFrom == &engineThread);
  CHECK(backend->slot != reinterpret_cast<void*>(&originalPostResume));
  CHECK(gOriginalPostResumeCalls.load() >= 1);

  const std::string bc("\x0e\x03\x00\x00\x01", 5);
  auto bytecodeResult = engine.executeBytecode(bc, "=bc");
  CHECK(bytecodeResult.ok());
  if (bytecodeResult.ok()) CHECK(bytecodeResult.value().success);
  CHECK_EQ(backend->loaded, bc);
  CHECK_EQ(backend->chunk, std::string("=bc"));
  CHECK_EQ(backend->loadCount, 2);

  backend->resumeStatus = 2;
  backend->error = "boom";
  auto failed = engine.execute("error('boom')", "=err");
  CHECK(failed.ok());
  if (failed.ok()) {
    CHECK(!failed.value().success);
    CHECK_EQ(failed.value().status, 2);
    CHECK_EQ(failed.value().message, std::string("boom"));
  }
  backend->resumeStatus = 0;

  stopEngine.store(true);
  vm.join();

  engine.setDispatchTimeoutMs(40);
  auto engineTimeout = engine.execute("print(2)", "=timeout");
  CHECK(!engineTimeout.ok());
  if (!engineTimeout.ok()) {
    CHECK_EQ(engineTimeout.error().code, static_cast<int>(kExecutionError));
    CHECK(engineTimeout.error().message.find("timed out") != std::string::npos);
  }
  CHECK_EQ(backend->loadCount, 3);
  reinterpret_cast<Thunk>(backend->slot)(&engineThread);
  CHECK_EQ(backend->loadCount, 3);
}

void testLuauCrypto() {
  using namespace unitedone::executor::crypto;
  CHECK_EQ(base64Encode("test"), std::string("dGVzdA=="));
  CHECK_EQ(base64Encode(""), std::string(""));
  CHECK_EQ(base64Encode("f"), std::string("Zg=="));
  CHECK_EQ(base64Encode("fo"), std::string("Zm8="));
  CHECK_EQ(base64Encode("foo"), std::string("Zm9v"));
  auto decoded = base64Decode("dGVzdA==");
  CHECK(decoded.has_value());
  if (decoded) CHECK_EQ(*decoded, std::string("test"));
  CHECK(!base64Decode("!!!!").has_value());
  const std::string binary("\x00\x01\xfe\xff\x7f", 5);
  auto roundTrip = base64Decode(base64Encode(binary));
  CHECK(roundTrip.has_value());
  if (roundTrip) CHECK(*roundTrip == binary);

  auto digest = [](const char* algorithm, const char* data) {
    auto value = hash(algorithm, data);
    return value ? *value : std::string("<none>");
  };
  CHECK_EQ(digest("md5", ""), std::string("d41d8cd98f00b204e9800998ecf8427e"));
  CHECK_EQ(digest("md5", "abc"), std::string("900150983cd24fb0d6963f7d28e17f72"));
  CHECK_EQ(digest("sha1", "abc"), std::string("a9993e364706816aba3e25717850c26c9cd0d89d"));
  CHECK_EQ(digest("sha256", "abc"),
           std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  CHECK_EQ(digest("sha384", ""),
           std::string("38b060a751ac96384cd9327eb1b1e36a21fdb71114be07434c0cc7bf63f6e1da274edebfe76f65fbd"
                       "51ad2f14898b95b"));
  CHECK_EQ(digest("sha512", "abc"),
           std::string("ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a8"
                       "36ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"));
  CHECK_EQ(digest("sha3-256", ""),
           std::string("a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a"));
  CHECK_EQ(digest("sha3-256", "abc"),
           std::string("3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532"));
  CHECK_EQ(digest("sha3-224", ""),
           std::string("6b4e03423667dbb73b6e15454f0eb1abd4597f9a1b078e3f5b5a6bc7"));
  CHECK_EQ(digest("sha3-512", ""),
           std::string("a69f73cca23a9ac5c8b567dc185a756e97c982164fe25859e0d1dcc1475c80a615b2123af1f5f94c"
                       "11e3e9402c3ac558f500199d95b6d3e301758586281dcd26"));
  CHECK(!hash("sha999", "abc").has_value());

  const std::string key(32, '\x11');
  std::string iv;
  auto encrypted = encrypt("test message", key, "", "CBC", &iv);
  CHECK(encrypted.has_value());
  CHECK_EQ(iv.size(), size_t(16));
  if (encrypted) {
    auto plain = decrypt(*encrypted, key, iv, "CBC");
    CHECK(plain.has_value());
    if (plain) CHECK_EQ(*plain, std::string("test message"));
  }
  auto ctr = encrypt("ctr mode plaintext", key, "", "CTR", &iv);
  CHECK(ctr.has_value());
  if (ctr) {
    auto plain = decrypt(*ctr, key, iv, "CTR");
    CHECK(plain.has_value());
    if (plain) CHECK_EQ(*plain, std::string("ctr mode plaintext"));
  }
  auto ecb = encrypt("ecb", key, "", "ECB", &iv);
  CHECK(ecb.has_value());
  CHECK(iv.empty());
  if (ecb) {
    auto plain = decrypt(*ecb, key, "", "ECB");
    CHECK(plain.has_value());
    if (plain) CHECK_EQ(*plain, std::string("ecb"));
  }
  CHECK(!encrypt("x", "short", "", "CBC", &iv).has_value());
  CHECK_EQ(randomBytes(32).size(), size_t(32));

  // NIST AES-128 ECB vector: key 000102...0f, plaintext 00112233445566778899aabbccddeeff.
  std::string nistKey, nistPlain;
  for (int i = 0; i < 16; ++i) {
    nistKey.push_back(static_cast<char>(i));
    nistPlain.push_back(static_cast<char>(i * 0x11));
  }
  auto nist = encrypt(nistPlain, nistKey, "", "ECB", &iv);
  CHECK(nist.has_value());
  if (nist) {
    // First block is the AES vector; the second block is the PKCS#7 padding block.
    const unsigned char expected[16] = {0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
                                        0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a};
    CHECK_EQ(nist->size(), size_t(32));
    CHECK(std::memcmp(nist->data(), expected, 16) == 0);
  }

  const std::string raw = "Hello, world! Hello, world! Hello, world!";
  const std::string compressed = lz4Compress(raw);
  CHECK(compressed.size() < raw.size());
  auto decompressed = lz4Decompress(compressed, raw.size());
  CHECK(decompressed.has_value());
  if (decompressed) CHECK_EQ(*decompressed, raw);
  std::string incompressible;
  for (int i = 0; i < 300; ++i) incompressible.push_back(static_cast<char>((i * 37 + 11) & 0xff));
  const std::string packed = lz4Compress(incompressible);
  auto unpacked = lz4Decompress(packed, incompressible.size());
  CHECK(unpacked.has_value());
  if (unpacked) CHECK(*unpacked == incompressible);
  CHECK_EQ(lz4Compress(""), std::string(""));
  auto empty = lz4Decompress("", 0);
  CHECK(empty.has_value());
  if (empty) CHECK_EQ(*empty, std::string(""));
  CHECK(!lz4Decompress("garbage!", 64).has_value());
}

void testGcWalk() {
  // Synthetic page-based GC heap: global_State with one page list and a
  // 32-byte stride page holding three objects (one empty slot).
  const LuauVm::Layout layout{};
  alignas(8) unsigned char state[0x100] = {};
  alignas(8) unsigned char global[0x600] = {};
  alignas(8) unsigned char page[0x2000] = {};
  auto put = [](void* base, uint64_t offset, const auto& value) {
    std::memcpy(static_cast<char*>(base) + offset, &value, sizeof(value));
  };
  put(state, layout.stateGlobal, static_cast<void*>(global));
  put(global, layout.globalStatePages, static_cast<void*>(page));
  const int32_t stride = 32;
  const int32_t limit = 0x40 + stride * 4;  // 4 slots
  put(page, layout.gcPageLimit, limit);
  put(page, layout.gcPageStride, stride);
  put(page, layout.gcPageOffset, -stride);
  put(page, layout.gcPageKind, int32_t(0));
  const uintptr_t data = reinterpret_cast<uintptr_t>(page) + 0x40;
  // slots: userdata (tt=8, tag=52), empty, closure (tt=7), string (tt=5)
  put(page, 0x40 + 0 * stride, uint8_t(8));
  put(page, 0x40 + 0 * stride + layout.gcObjectTag, uint8_t(layout.instanceUserdataTag));
  put(page, 0x40 + 2 * stride, uint8_t(7));
  put(page, 0x40 + 3 * stride, uint8_t(5));

  std::vector<std::pair<uintptr_t, int>> found;
  unitedone::executor::gc::forEachObject(layout, state, [&](const char* object, uint8_t tt) {
    found.emplace_back(reinterpret_cast<uintptr_t>(object), static_cast<int>(tt));
  });
  CHECK_EQ(found.size(), size_t(3));
  if (found.size() == 3) {
    CHECK_EQ(found[0].first, data);
    CHECK_EQ(found[0].second, 8);
    CHECK_EQ(found[1].first, data + 2 * stride);
    CHECK_EQ(found[1].second, 7);
    CHECK_EQ(found[2].first, data + 3 * stride);
    CHECK_EQ(found[2].second, 5);
  }

  // Offset page: objects start `offset` bytes into the data area.
  alignas(8) unsigned char page2[0x2000] = {};
  put(page2, layout.gcPageLimit, limit);
  put(page2, layout.gcPageStride, stride);
  put(page2, layout.gcPageOffset, stride * 1);  // first slot = data + 2 * stride
  put(page2, layout.gcPageKind, int32_t(0));
  put(page2, 0x40 + 2 * stride, uint8_t(6));
  put(page2, 0x40 + 3 * stride, uint8_t(9));
  put(page, layout.gcPageNext, static_cast<void*>(page2));
  found.clear();
  unitedone::executor::gc::forEachObject(layout, state, [&](const char* object, uint8_t tt) {
    found.emplace_back(reinterpret_cast<uintptr_t>(object), static_cast<int>(tt));
  });
  // page1 slots 0..2 (3 objects) + page2 slots 1..2 (2 objects).
  CHECK_EQ(found.size(), size_t(5));

  // libc++ alternate-layout string decoding (short and long forms).
  alignas(8) unsigned char shortString[24] = {};
  std::memcpy(shortString, "ContextActionService", 20);
  shortString[23] = 20;
  std::string text;
  CHECK(unitedone::executor::gc::readString(shortString, &text));
  CHECK_EQ(text, std::string("ContextActionService"));
  alignas(8) unsigned char longString[24] = {};
  const char* dataPointer = "a long instance name";
  put(longString, 0, dataPointer);
  put(longString, 8, uint64_t(20));
  longString[23] = 0x80;
  CHECK(unitedone::executor::gc::readString(longString, &text));
  CHECK_EQ(text, std::string("a long instance name"));
}

}  // namespace

int main() {
  const struct {
    const char* name;
    void (*fn)();
  } tests[] = {
      {"offsets builtin", testOffsetsBuiltin},
      {"offsets json round trip", testOffsetsJsonRoundTrip},
      {"offsets mobile override", testOffsetsMobileOverride},
      {"json", testJson},
      {"platform modules", testPlatformModules},
      {"self process", testSelfProcess},
      {"external process backend", testExternalProcessBackend},
      {"roblox string", testReadRobloxString},
      {"game attach real failure", testGameAttachRealFailure},
      {"offset range validation", testOffsetRangeValidation},
      {"offsets object rva", testOffsetsObjectRva},
      {"game android object rva", testGameAndroidObjectRva},
      {"self test report json", testSelfTestReportJson},
      {"pointer auth helpers", testPointerAuthHelpers},
      {"opcode map tables", testOpcodeMapTables},
      {"luau bytecode parser", testLuauBytecodeParser},
      {"c api bytecode", testCApiBytecode},
      {"sandbox filesystem", testSandboxFilesystem},
      {"environment", testEnvironment},
      {"script engine real", testScriptEngineReal},
      {"script engine bytecode", testScriptEngineBytecode},
      {"luau environment", testLuauEnvironment},
      {"luau crypto", testLuauCrypto},
      {"luau gc walk", testGcWalk},
      {"luau compiler", testLuauCompiler},
      {"vm dispatch", testVmDispatch},
      {"c api real", testCApiReal},
      {"local server", testLocalServer},
  };
  for (const auto& test : tests) {
    std::printf("[test] %s\n", test.name);
    std::fflush(stdout);
    test.fn();
  }
  std::printf("%d checks, %d failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
