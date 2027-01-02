#include "unitedone/offsets.hpp"

#include <algorithm>
#include <cstdio>

#include "unitedone/offsets_pc_0_751_0.hpp"

namespace unitedone {

std::string_view offsetKindName(OffsetKind kind) {
  switch (kind) {
    case OffsetKind::Offset: return "offset";
    case OffsetKind::Rva: return "rva";
    case OffsetKind::ObjectRva: return "object_rva";
    case OffsetKind::HyperionRva: return "hyperion_rva";
    case OffsetKind::String: return "string";
  }
  return "offset";
}

std::optional<OffsetKind> parseOffsetKind(std::string_view name) {
  if (name == "offset") return OffsetKind::Offset;
  if (name == "rva") return OffsetKind::Rva;
  if (name == "object_rva") return OffsetKind::ObjectRva;
  if (name == "hyperion_rva") return OffsetKind::HyperionRva;
  if (name == "string") return OffsetKind::String;
  return std::nullopt;
}

OffsetTable::OffsetTable() = default;

namespace {

const OffsetSeed* findBuiltinSeed(std::string_view path) {
  for (const OffsetSeed& seed : offsets::pc_0_751_0::kSeeds) {
    if (seed.path == path) return &seed;
  }
  return nullptr;
}

}  // namespace

OffsetTable OffsetTable::builtinPc() {
  OffsetTable table;
  table.platform_ = std::string(offsets::pc_0_751_0::kPlatform);
  table.module_ = std::string(offsets::pc_0_751_0::kModule);
  table.hyperionModule_ = std::string(offsets::pc_0_751_0::kHyperionModule);
  table.channel_ = std::string(offsets::pc_0_751_0::kChannel);
  table.hash_ = std::string(offsets::pc_0_751_0::kHash);
  table.source_ = "builtin-pc";
  table.entries_.reserve(offsets::pc_0_751_0::kSeedCount);
  table.order_.reserve(offsets::pc_0_751_0::kSeedCount);
  for (const OffsetSeed& seed : offsets::pc_0_751_0::kSeeds) {
    OffsetEntry entry;
    entry.path = std::string(seed.path);
    entry.kind = seed.kind;
    entry.value = seed.value;
    entry.text = std::string(seed.text);
    table.order_.emplace_back(entry.path);
    table.entries_.emplace(entry.path, std::move(entry));
  }
  return table;
}

Result<OffsetTable> OffsetTable::fromJson(std::string_view json) {
  auto document = Json::parse(json);
  if (!document) return Result<OffsetTable>(document.error());
  return fromJsonValue(document.value());
}

Result<OffsetTable> OffsetTable::fromJsonValue(const Json& document) {
  // Start from the built-in schema so bare numeric entries inherit the known
  // kind (offset / rva / hyperion_rva) of each path, then apply the document.
  OffsetTable table = builtinPc();
  table.source_ = "json";
  table.overridden_ = 0;
  for (auto& item : table.entries_) item.second.overridden = false;
  auto status = table.applyJsonValue(document);
  if (!status) return Result<OffsetTable>(status.error());
  return table;
}

Result<void> OffsetTable::applyJson(std::string_view json) {
  auto document = Json::parse(json);
  if (!document) return Result<void>(document.error());
  return applyJsonValue(document.value());
}

Result<void> OffsetTable::applyJsonValue(const Json& document) {
  if (!document.isObject()) {
    return Result<void>::failure(kInvalidOffsets, "offset set must be a JSON object");
  }
  if (const Json* schema = document.find("schema")) {
    if (!schema->isString() || schema->asString() != "unitedone.offsets/1") {
      return Result<void>::failure(kInvalidOffsets,
                                   "unsupported offset set schema (expected unitedone.offsets/1)");
    }
  }
  const std::string previousPlatform = platform_;
  const auto applyString = [&](const char* key, std::string& target) -> Result<void> {
    const Json* value = document.find(key);
    if (!value) return Result<void>();
    if (!value->isString() || value->asString().empty()) {
      return Result<void>::failure(kInvalidOffsets,
                                   std::string("offset set field '") + key + "' must be a non-empty string");
    }
    target = value->asString();
    return Result<void>();
  };
  if (auto status = applyString("platform", platform_); !status) return status;
  // Values from another platform's table (e.g. the built-in PC dump) must not
  // leak into a document for a different platform: their RVAs point at a
  // different binary. Keep only the schema (path -> kind) for bare numbers.
  if (platform_ != previousPlatform) {
    entries_.clear();
    order_.clear();
    overridden_ = 0;
  }
  if (auto status = applyString("module", module_); !status) return status;
  if (auto status = applyString("hyperion_module", hyperionModule_); !status) return status;
  if (const Json* value = document.find("channel")) {
    if (value->isString()) channel_ = value->asString();
  }
  if (const Json* value = document.find("hash")) {
    if (value->isString()) hash_ = value->asString();
  }

  const Json* entries = document.find("entries");
  if (!entries) return Result<void>();
  if (!entries->isObject()) {
    return Result<void>::failure(kInvalidOffsets, "offset set 'entries' must be an object");
  }

  for (const auto& member : entries->members()) {
    const std::string& path = member.first;
    const Json& raw = member.second;
    OffsetKind kind = OffsetKind::Offset;
    uint64_t value = 0;
    std::string text;
    bool explicitKind = false;

    if (raw.isNumber()) {
      if (!raw.isInteger()) {
        return Result<void>::failure(kInvalidOffsets,
                                     "offset '" + path + "' must be a non-negative integer");
      }
      value = raw.asUint();
      if (const OffsetEntry* known = entry(path)) {
        kind = known->kind;
      } else if (const OffsetSeed* seed = findBuiltinSeed(path)) {
        kind = seed->kind;
        explicitKind = true;
      } else {
        return Result<void>::failure(
            kInvalidOffsets,
            "unknown offset path '" + path +
                "' (use { \"kind\": ..., \"value\": ... } to add new entries)");
      }
    } else if (raw.isString()) {
      kind = OffsetKind::String;
      text = raw.asString();
      explicitKind = true;
    } else if (raw.isObject()) {
      const Json* kindValue = raw.find("kind");
      if (!kindValue || !kindValue->isString()) {
        return Result<void>::failure(kInvalidOffsets,
                                     "offset '" + path + "' object requires a string 'kind'");
      }
      auto parsedKind = parseOffsetKind(kindValue->asString());
      if (!parsedKind) {
        return Result<void>::failure(kInvalidOffsets,
                                     "offset '" + path + "' has unknown kind '" +
                                         kindValue->asString() + "'");
      }
      kind = *parsedKind;
      explicitKind = true;
      const Json* rawValue = raw.find("value");
      if (!rawValue) {
        return Result<void>::failure(kInvalidOffsets,
                                     "offset '" + path + "' object requires a 'value'");
      }
      if (kind == OffsetKind::String) {
        if (!rawValue->isString()) {
          return Result<void>::failure(kInvalidOffsets,
                                       "string offset '" + path + "' requires a string value");
        }
        text = rawValue->asString();
      } else {
        if (!rawValue->isNumber() || !rawValue->isInteger()) {
          return Result<void>::failure(kInvalidOffsets,
                                       "numeric offset '" + path + "' requires an integer value");
        }
        value = rawValue->asUint();
      }
    } else {
      return Result<void>::failure(kInvalidOffsets,
                                   "offset '" + path + "' has an unsupported JSON value");
    }

    auto status = setEntry(path, kind, value, std::move(text), explicitKind);
    if (!status) return status;
  }
  return Result<void>();
}

Result<void> OffsetTable::setEntry(std::string path, OffsetKind kind, uint64_t value,
                                   std::string text, bool explicitKind) {
  auto it = entries_.find(path);
  if (it == entries_.end()) {
    if (!explicitKind) {
      return Result<void>::failure(kInvalidOffsets, "unknown offset path '" + path + "'");
    }
    OffsetEntry entry;
    entry.path = path;
    entry.kind = kind;
    entry.value = value;
    entry.text = std::move(text);
    entry.overridden = true;
    order_.push_back(path);
    entries_.emplace(std::move(path), std::move(entry));
    ++overridden_;
    return Result<void>();
  }
  OffsetEntry& entry = it->second;
  if (explicitKind) entry.kind = kind;
  entry.value = value;
  if (kind == OffsetKind::String) entry.text = std::move(text);
  if (!entry.overridden) {
    entry.overridden = true;
    ++overridden_;
  }
  if (path == "LiveChannel" && !entry.text.empty()) channel_ = entry.text;
  if (path == "LiveHash" && !entry.text.empty()) hash_ = entry.text;
  return Result<void>();
}

bool OffsetTable::contains(std::string_view path) const {
  return entries_.find(std::string(path)) != entries_.end();
}

const OffsetEntry* OffsetTable::entry(std::string_view path) const {
  auto it = entries_.find(std::string(path));
  return it == entries_.end() ? nullptr : &it->second;
}

std::optional<uint64_t> OffsetTable::find(std::string_view path) const {
  const OffsetEntry* found = entry(path);
  if (!found) return std::nullopt;
  return found->value;
}

std::optional<uintptr_t> OffsetTable::resolve(std::string_view path, uintptr_t mainBase,
                                              uintptr_t hyperionBase) const {
  const OffsetEntry* found = entry(path);
  if (!found) return std::nullopt;
  switch (found->kind) {
    case OffsetKind::Offset:
      return static_cast<uintptr_t>(found->value);
    case OffsetKind::Rva:
    case OffsetKind::ObjectRva:
      return mainBase + static_cast<uintptr_t>(found->value);
    case OffsetKind::HyperionRva:
      return hyperionBase + static_cast<uintptr_t>(found->value);
    case OffsetKind::String:
      return std::nullopt;
  }
  return std::nullopt;
}

std::vector<std::string> OffsetTable::paths() const {
  return order_;
}

std::vector<std::string> OffsetTable::missing(std::span<const std::string_view> required) const {
  std::vector<std::string> result;
  for (const std::string_view path : required) {
    if (entries_.find(std::string(path)) == entries_.end()) {
      result.emplace_back(path);
    }
  }
  return result;
}

namespace {

std::string hexValue(uint64_t value) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "0x%llx", static_cast<unsigned long long>(value));
  return std::string(buffer);
}

}  // namespace

std::vector<std::string> OffsetTable::validateRanges(uint64_t mainModuleSize,
                                                     uint64_t hyperionModuleSize) const {
  std::vector<std::string> issues;
  for (const std::string& path : order_) {
    const OffsetEntry& entry = entries_.at(path);
    if ((entry.kind == OffsetKind::Rva || entry.kind == OffsetKind::ObjectRva) &&
        entry.value >= mainModuleSize) {
      issues.push_back(path + " (" + hexValue(entry.value) + ") is outside module '" + module_ +
                       "' (size " + hexValue(mainModuleSize) + ")");
    }
    if (entry.kind == OffsetKind::HyperionRva && entry.value >= hyperionModuleSize) {
      issues.push_back(path + " (" + hexValue(entry.value) + ") is outside module '" +
                       hyperionModule_ + "' (size " + hexValue(hyperionModuleSize) + ")");
    }
  }
  return issues;
}

Json OffsetTable::toJsonValue() const {
  Json document = Json::object();
  document.set("schema", Json("unitedone.offsets/1"));
  document.set("platform", Json(platform_));
  document.set("module", Json(module_));
  document.set("hyperion_module", Json(hyperionModule_));
  document.set("channel", Json(channel_));
  document.set("hash", Json(hash_));
  Json entries = Json::object();
  for (const std::string& path : order_) {
    const OffsetEntry& entry = entries_.at(path);
    switch (entry.kind) {
      case OffsetKind::Offset:
        entries.set(path, Json(entry.value));
        break;
      case OffsetKind::Rva:
      case OffsetKind::ObjectRva:
      case OffsetKind::HyperionRva: {
        Json object = Json::object();
        object.set("kind", Json(offsetKindName(entry.kind)));
        object.set("value", Json(entry.value));
        entries.set(path, std::move(object));
        break;
      }
      case OffsetKind::String:
        entries.set(path, Json(entry.text));
        break;
    }
  }
  document.set("entries", std::move(entries));
  return document;
}

std::string OffsetTable::toJson() const {
  return toJsonValue().dump(2);
}

}  // namespace unitedone
