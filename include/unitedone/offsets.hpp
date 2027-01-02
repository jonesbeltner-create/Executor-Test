#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "unitedone/export.hpp"
#include "unitedone/json.hpp"
#include "unitedone/status.hpp"

namespace unitedone {

// Kind of a value stored in an offset table.
//   Offset       - literal number (struct field offset, enum value, bit shift, ...)
//   Rva          - relative virtual address inside the main Roblox module (REBASE)
//   ObjectRva    - relative virtual address of a global object itself, not of a
//                  pointer slot holding it (Android dumps: FakeDataModel,
//                  VisualEngine and TaskScheduler are static singletons in .bss)
//   HyperionRva  - relative virtual address inside the Hyperion module (HREBASE)
//   String       - informational string (channel, hash, job name, ...)
enum class OffsetKind : uint8_t { Offset, Rva, ObjectRva, HyperionRva, String };

U1_API std::string_view offsetKindName(OffsetKind kind);
U1_API std::optional<OffsetKind> parseOffsetKind(std::string_view name);

// Compile-time seed emitted by tools/gen_offsets.mjs.
struct OffsetSeed {
  std::string_view path;
  OffsetKind kind;
  uint64_t value;
  std::string_view text;
};

struct OffsetEntry {
  std::string path;
  OffsetKind kind = OffsetKind::Offset;
  uint64_t value = 0;
  std::string text;
  bool overridden = false;
};

// Runtime offset database.
//
// The built-in table is generated from the Windows 0.751 reference dump.
// Mobile builds have different RVAs and live in different modules
// (Android: libroblox.so, iOS: RobloxPlayer), so the table can be populated
// or overridden at runtime from a JSON offset set:
//
//   {
//     "schema": "unitedone.offsets/1",
//     "platform": "ios",
//     "module": "RobloxPlayer",
//     "hyperion_module": "RobloxPlayer",
//     "channel": "0.751.0.7511608",
//     "hash": "version-...",
//     "entries": {
//       "DataModel.Children": 112,
//       "FakeDataModel.Pointer": { "kind": "rva", "value": 155250704 },
//       "Luau.lua_newthread": { "kind": "rva", "value": 123456 }
//     }
//   }
//
// Bare numbers are interpreted using the kind of the known path; entries with
// an explicit { "kind", "value" } object may also introduce new paths
// (for symbols that are not part of the reference dump).
class OffsetTable {
 public:
  OffsetTable();

  // Table generated from data/reference/offsets_pc_0.751.0.txt.
  static OffsetTable builtinPc();

  // Parses a standalone offset set document.
  static Result<OffsetTable> fromJson(std::string_view json);
  static Result<OffsetTable> fromJsonValue(const Json& document);

  // Applies overrides from an offset set document on top of this table.
  Result<void> applyJson(std::string_view json);
  Result<void> applyJsonValue(const Json& document);

  const std::string& platform() const { return platform_; }
  const std::string& moduleName() const { return module_; }
  const std::string& hyperionModuleName() const { return hyperionModule_; }
  const std::string& channel() const { return channel_; }
  const std::string& hash() const { return hash_; }
  const std::string& source() const { return source_; }
  size_t size() const { return entries_.size(); }
  size_t overriddenCount() const { return overridden_; }

  bool contains(std::string_view path) const;
  const OffsetEntry* entry(std::string_view path) const;
  std::optional<uint64_t> find(std::string_view path) const;

  // Returns the rebased address for Rva/HyperionRva entries, or the literal
  // value for Offset entries. String entries return std::nullopt.
  std::optional<uintptr_t> resolve(std::string_view path, uintptr_t mainBase,
                                   uintptr_t hyperionBase) const;

  std::vector<std::string> paths() const;
  std::vector<std::string> missing(std::span<const std::string_view> required) const;

  // Returns a description of every Rva / HyperionRva entry that falls outside
  // the given module size. Used at attach time to reject offset sets built
  // for a different binary before any memory is touched or function called.
  std::vector<std::string> validateRanges(uint64_t mainModuleSize,
                                          uint64_t hyperionModuleSize) const;

  std::string toJson() const;
  Json toJsonValue() const;

 private:
  Result<void> setEntry(std::string path, OffsetKind kind, uint64_t value, std::string text,
                        bool explicitKind);

  std::unordered_map<std::string, OffsetEntry> entries_;
  std::vector<std::string> order_;
  std::string platform_ = "windows";
  std::string module_ = "RobloxPlayerBeta.dll";
  std::string hyperionModule_ = "RobloxPlayerBeta.dll";
  std::string channel_;
  std::string hash_;
  std::string source_ = "builtin-pc";
  size_t overridden_ = 0;
};

}  // namespace unitedone
