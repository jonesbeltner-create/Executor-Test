#include "unitedone/bytecode.hpp"

#include <cstring>

namespace unitedone {
namespace {

class Reader {
 public:
  explicit Reader(std::string_view data) : data_(data) {}

  size_t offset() const { return offset_; }
  bool atEnd() const { return ok_ && offset_ == data_.size(); }

  bool readU8(uint8_t& out) {
    if (!ok_ || data_.size() - offset_ < 1) return fail();
    out = static_cast<uint8_t>(data_[offset_++]);
    return true;
  }

  bool readU32(uint32_t& out) {
    if (!ok_ || data_.size() - offset_ < 4) return fail();
    unsigned char b[4];
    std::memcpy(b, data_.data() + offset_, 4);
    offset_ += 4;
    out = uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24);
    return true;
  }

  // Luau readVarInt: little-endian 7-bit groups, 0x80 continuation, at most 5 bytes.
  bool readVarInt(uint32_t& out) {
    uint32_t result = 0;
    for (unsigned shift = 0; shift < 35; shift += 7) {
      uint8_t byte = 0;
      if (!readU8(byte)) return false;
      if (shift == 28 && (byte & 0x7F) > 0x0F) return fail();
      result |= uint32_t(byte & 0x7F) << shift;
      if (!(byte & 0x80)) {
        out = result;
        return true;
      }
    }
    return fail();
  }

  bool skip(size_t count) {
    if (!ok_ || count > data_.size() - offset_) return fail();
    offset_ += count;
    return true;
  }

  bool seekTo(size_t target) {
    if (!ok_ || target > data_.size()) return fail();
    offset_ = target;
    return true;
  }

  bool fail() {
    ok_ = false;
    return false;
  }

 private:
  std::string_view data_;
  size_t offset_ = 0;
  bool ok_ = true;
};

bool skipConstants(Reader& r, uint32_t count, uint32_t stringCount) {
  for (uint32_t i = 0; i < count; ++i) {
    uint8_t tag = 0;
    if (!r.readU8(tag)) return false;
    switch (tag) {
      case 0:  // LBC_CONSTANT_NIL
        break;
      case 1: {  // LBC_CONSTANT_BOOLEAN
        uint8_t value = 0;
        if (!r.readU8(value)) return false;
        break;
      }
      case 2:  // LBC_CONSTANT_NUMBER (double)
        if (!r.skip(8)) return false;
        break;
      case 3: {  // LBC_CONSTANT_STRING (string table index)
        uint32_t id = 0;
        if (!r.readVarInt(id) || id > stringCount) return false;
        break;
      }
      case 4: {  // LBC_CONSTANT_IMPORT
        uint32_t id = 0;
        if (!r.readU32(id)) return false;
        break;
      }
      case 5: {  // LBC_CONSTANT_TABLE (key count + key indices)
        uint32_t keys = 0;
        if (!r.readVarInt(keys)) return false;
        for (uint32_t k = 0; k < keys; ++k) {
          uint32_t key = 0;
          if (!r.readVarInt(key)) return false;
        }
        break;
      }
      case 6: {  // LBC_CONSTANT_CLOSURE
        uint32_t id = 0;
        if (!r.readVarInt(id)) return false;
        break;
      }
      case 7:  // LBC_CONSTANT_VECTOR (4 floats)
        if (!r.skip(16)) return false;
        break;
      case 8: {  // LBC_CONSTANT_TABLE_WITH_CONSTANTS (key + int32 constant index)
        uint32_t keys = 0;
        if (!r.readVarInt(keys)) return false;
        for (uint32_t k = 0; k < keys; ++k) {
          uint32_t key = 0;
          if (!r.readVarInt(key) || !r.skip(4)) return false;
        }
        break;
      }
      case 9:  // LBC_CONSTANT_INTEGER_DEPRECATED (int64)
        if (!r.skip(8)) return false;
        break;
      case 10: {  // LBC_CONSTANT_CLASS_SHAPE
        uint32_t classId = 0;
        uint32_t numProperties = 0;
        uint32_t numMethods = 0;
        uint8_t privateFields = 0;
        uint8_t privateMethods = 0;
        if (!r.readVarInt(classId) || !r.readU8(privateFields) || !r.readU8(privateMethods) ||
            !r.readVarInt(numProperties) || !r.readVarInt(numMethods)) {
          return false;
        }
        const uint32_t membersWithoutPrivateMethods =
            numMethods + numProperties - privateMethods;
        const uint32_t publicFields = numProperties - privateFields;
        const uint32_t publicMethods = membersWithoutPrivateMethods - numProperties;
        for (uint32_t k = 0; k < publicFields + publicMethods; ++k) {
          uint32_t member = 0;
          if (!r.readVarInt(member)) return false;
        }
        break;
      }
      case 11:  // LBC_CONSTANT_VECTORD (4 doubles)
        if (!r.skip(32)) return false;
        break;
      default:
        return false;
    }
  }
  return true;
}

// A valid map is a permutation over 0..255, so every byte has a mapping and
// 0xFF is an ordinary opcode value, not a sentinel. Invalid maps leave the
// instructions untouched and report every instruction as unmapped.
size_t remapInstructions(uint32_t* code, size_t count, const uint8_t* table, bool valid) {
  if (!code || !valid) return count;
  for (size_t i = 0; i < count; ++i) {
    uint8_t opcode = static_cast<uint8_t>(code[i] & 0xFFu);
    code[i] = (code[i] & 0xFFFFFF00u) | table[opcode];
  }
  return 0;
}

}  // namespace

std::optional<OpcodeMap> OpcodeMap::fromTables(const uint8_t* lookupWireToInternal,
                                               const uint8_t* decodeInternalToStandard) {
  if (!lookupWireToInternal || !decodeInternalToStandard) return std::nullopt;

  std::array<uint8_t, kOpcodeCount> wireOfInternal;
  wireOfInternal.fill(kUnmapped);
  for (int wire = 0; wire < kOpcodeCount; ++wire) {
    uint8_t internal = lookupWireToInternal[wire];
    if (wireOfInternal[internal] != kUnmapped) return std::nullopt;
    wireOfInternal[internal] = static_cast<uint8_t>(wire);
  }

  std::array<uint8_t, kOpcodeCount> internalOfStandard;
  internalOfStandard.fill(kUnmapped);
  for (int internal = 0; internal < kOpcodeCount; ++internal) {
    uint8_t standard = decodeInternalToStandard[internal];
    if (internalOfStandard[standard] != kUnmapped) return std::nullopt;
    internalOfStandard[standard] = static_cast<uint8_t>(internal);
  }

  OpcodeMap map;
  map.valid_ = true;
  map.identity_ = true;
  for (int standard = 0; standard < kOpcodeCount; ++standard) {
    uint8_t wire = wireOfInternal[internalOfStandard[standard]];
    map.standardToWire_[standard] = wire;
    map.wireToStandard_[wire] = static_cast<uint8_t>(standard);
    if (wire != standard) map.identity_ = false;
  }
  return map;
}

OpcodeMap OpcodeMap::identity() {
  OpcodeMap map;
  map.valid_ = true;
  map.identity_ = true;
  for (int i = 0; i < kOpcodeCount; ++i) {
    map.standardToWire_[i] = static_cast<uint8_t>(i);
    map.wireToStandard_[i] = static_cast<uint8_t>(i);
  }
  return map;
}

uint8_t OpcodeMap::encode(uint8_t standardOpcode) const {
  return valid_ ? standardToWire_[standardOpcode] : kUnmapped;
}

uint8_t OpcodeMap::decode(uint8_t wireOpcode) const {
  return valid_ ? wireToStandard_[wireOpcode] : kUnmapped;
}

size_t OpcodeMap::encodeInstructions(uint32_t* code, size_t count) const {
  return remapInstructions(code, count, standardToWire_.data(), valid_);
}

size_t OpcodeMap::decodeInstructions(uint32_t* code, size_t count) const {
  return remapInstructions(code, count, wireToStandard_.data(), valid_);
}

std::optional<BytecodeImage> parseLuauBytecode(std::string_view data) {
  Reader r(data);
  BytecodeImage image;

  if (!r.readU8(image.version)) return std::nullopt;
  if (image.version < 3 || image.version > 14) return std::nullopt;
  if (image.version >= 4) {
    if (!r.readU8(image.typesVersion)) return std::nullopt;
    if (image.typesVersion < 1 || image.typesVersion > 3) return std::nullopt;
  }

  uint32_t stringCount = 0;
  if (!r.readVarInt(stringCount) || stringCount > data.size()) return std::nullopt;
  for (uint32_t i = 0; i < stringCount; ++i) {
    uint32_t length = 0;
    if (!r.readVarInt(length) || !r.skip(length)) return std::nullopt;
  }
  image.stringCount = stringCount;

  // Userdata type remapping table (types version 3): index byte followed by a
  // string table reference, terminated by a zero index.
  if (image.typesVersion == 3) {
    uint8_t index = 0;
    if (!r.readU8(index)) return std::nullopt;
    while (index != 0) {
      uint32_t name = 0;
      if (!r.readVarInt(name) || name > stringCount) return std::nullopt;
      if (!r.readU8(index)) return std::nullopt;
    }
  }

  uint32_t protoCount = 0;
  if (!r.readVarInt(protoCount) || protoCount == 0 || protoCount > data.size()) return std::nullopt;
  image.protos.reserve(protoCount);

  for (uint32_t i = 0; i < protoCount; ++i) {
    uint32_t protoSize = 0;
    size_t protoStart = 0;
    if (image.version >= 12) {
      if (!r.readVarInt(protoSize)) return std::nullopt;
      protoStart = r.offset();
    }

    uint8_t header[4] = {};
    for (uint8_t& byte : header) {
      if (!r.readU8(byte)) return std::nullopt;
    }
    uint8_t flags = 0;
    if (image.version >= 4) {
      if (!r.readU8(flags)) return std::nullopt;
      uint32_t typesize = 0;
      if (!r.readVarInt(typesize) || !r.skip(typesize)) return std::nullopt;
    }

    BytecodeProto proto;
    uint32_t sizecode = 0;
    if (!r.readVarInt(sizecode)) return std::nullopt;
    proto.codeOffset = r.offset();
    proto.codeCount = sizecode;
    if (!r.skip(size_t(sizecode) * 4)) return std::nullopt;
    image.protos.push_back(proto);

    uint32_t sizek = 0;
    if (!r.readVarInt(sizek) || !skipConstants(r, sizek, stringCount)) return std::nullopt;

    uint32_t sizep = 0;
    if (!r.readVarInt(sizep)) return std::nullopt;
    for (uint32_t j = 0; j < sizep; ++j) {
      uint32_t fid = 0;
      if (!r.readVarInt(fid) || fid >= protoCount) return std::nullopt;
    }

    uint32_t linedefined = 0;
    if (!r.readVarInt(linedefined)) return std::nullopt;
    uint32_t debugname = 0;
    if (!r.readVarInt(debugname) || debugname > stringCount) return std::nullopt;

    uint8_t lineinfo = 0;
    if (!r.readU8(lineinfo)) return std::nullopt;
    if (lineinfo) {
      uint8_t linegaplog2 = 0;
      if (!r.readU8(linegaplog2) || linegaplog2 > 31) return std::nullopt;
      if (!r.skip(sizecode)) return std::nullopt;
      int64_t intervals = ((static_cast<int64_t>(sizecode) - 1) >> linegaplog2) + 1;
      if (intervals <= 0 || !r.skip(static_cast<size_t>(intervals) * 4)) return std::nullopt;
    }

    uint8_t debuginfo = 0;
    if (!r.readU8(debuginfo)) return std::nullopt;
    if (debuginfo) {
      uint32_t sizelocvars = 0;
      if (!r.readVarInt(sizelocvars)) return std::nullopt;
      for (uint32_t j = 0; j < sizelocvars; ++j) {
        uint32_t varname = 0;
        uint32_t startpc = 0;
        uint32_t endpc = 0;
        uint8_t reg = 0;
        if (!r.readVarInt(varname) || varname > stringCount) return std::nullopt;
        if (!r.readVarInt(startpc) || !r.readVarInt(endpc) || !r.readU8(reg)) return std::nullopt;
      }
      uint32_t sizeupvalues = 0;
      if (!r.readVarInt(sizeupvalues)) return std::nullopt;
      for (uint32_t j = 0; j < sizeupvalues; ++j) {
        uint32_t name = 0;
        if (!r.readVarInt(name) || name > stringCount) return std::nullopt;
      }
    }

    // Feedback vector slots (bytecode version 11+).
    if (image.version >= 11) {
      uint32_t feedbackSlots = 0;
      if (!r.readVarInt(feedbackSlots)) return std::nullopt;
      for (uint32_t j = 0; j < feedbackSlots; ++j) {
        uint8_t slotType = 0;
        if (!r.readU8(slotType)) return std::nullopt;
        uint32_t payload = 0;
        if (slotType == 0 || slotType == 1) {  // LFT_CALLTARGET / LFT_CONSTRUCT
          if (!r.readVarInt(payload)) return std::nullopt;
        }
      }
    }

    // Inlined function cost (bytecode version 12+, LPF_INLINABLE).
    if (image.version >= 12) {
      if ((flags & 0x08u) != 0) {
        uint64_t cost = 0;
        for (unsigned shift = 0; shift < 70; shift += 7) {
          uint8_t byte = 0;
          if (!r.readU8(byte)) return std::nullopt;
          if (shift < 64) cost |= uint64_t(byte & 0x7Fu) << shift;
          if (!(byte & 0x80u)) break;
        }
        (void)cost;
      }
      if (!r.seekTo(protoStart + protoSize)) return std::nullopt;
    }
  }

  uint32_t mainid = 0;
  if (!r.readVarInt(mainid) || mainid >= protoCount) return std::nullopt;
  image.mainProto = mainid;
  if (!r.atEnd()) return std::nullopt;
  return image;
}

bool looksLikeLuauBytecode(std::string_view data) {
  return parseLuauBytecode(data).has_value();
}

std::optional<std::string> encodeBytecodeForBuild(std::string_view bytecode, const OpcodeMap& map) {
  if (!map.valid()) return std::nullopt;
  std::optional<BytecodeImage> image = parseLuauBytecode(bytecode);
  if (!image) return std::nullopt;

  std::string out(bytecode);
  for (const BytecodeProto& proto : image->protos) {
    for (size_t i = 0; i < proto.codeCount; ++i) {
      uint8_t* instruction = reinterpret_cast<uint8_t*>(out.data()) + proto.codeOffset + i * 4;
      instruction[0] = map.encode(instruction[0]);
    }
  }
  return out;
}

}  // namespace unitedone
