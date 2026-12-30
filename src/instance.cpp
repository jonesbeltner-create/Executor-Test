#include "unitedone/instance.hpp"

#include <algorithm>
#include <unordered_set>

#include "unitedone/game.hpp"

namespace unitedone {

namespace {

constexpr size_t kMaxChildren = 200000;
constexpr size_t kMaxHierarchyDepth = 128;

}  // namespace

Instance::Instance(const Game* game, uintptr_t address) : game_(game), address_(address) {}

std::optional<std::string> Instance::name() const {
  if (!valid()) return std::nullopt;
  const Process& process = game_->process();
  auto nameOffset = game_->field("Instance.Name");
  if (!nameOffset) return std::nullopt;
  const uintptr_t dataPointerOffset = game_->field("Instance.NameString").value_or(8);
  const uintptr_t fieldAddress = address_ + static_cast<uintptr_t>(*nameOffset);

  // Layout in the reference dump: Instance.Name (0x68) points to a std::string
  // object and Instance.NameString (0x8) is the offset of its char* inside.
  if (auto object = process.readPointer(fieldAddress)) {
    const uintptr_t pointer = stripPointer(*object);
    if (pointer != 0 && process.isReadable(pointer, 1)) {
      if (auto text =
              readRobloxString(process, pointer, static_cast<uintptr_t>(dataPointerOffset))) {
        return text;
      }
    }
  }
  // Fallback: std::string stored inline at Instance.Name.
  return readRobloxString(process, fieldAddress, static_cast<uintptr_t>(dataPointerOffset));
}

std::optional<std::string> Instance::className() const {
  if (!valid()) return std::nullopt;
  const Process& process = game_->process();

  // Optional direct class-name string on the instance.
  if (auto direct = game_->field("Instance.ClassName")) {
    if (auto name = readRobloxString(process, address_ + static_cast<uintptr_t>(*direct), 8)) {
      return name;
    }
  }

  // Optional class descriptor layout:
  //   Instance.ClassDescriptor -> descriptor
  //   ClassDescriptor.Name          (std::string)
  //   ClassDescriptor.NameCString   (const char*)
  auto descriptorOffset = game_->field("Instance.ClassDescriptor");
  if (!descriptorOffset) return std::nullopt;
  auto descriptor = process.readPointer(address_ + static_cast<uintptr_t>(*descriptorOffset));
  if (!descriptor || *descriptor == 0 || !process.isReadable(*descriptor, 1)) return std::nullopt;

  if (auto nameOffset = game_->field("ClassDescriptor.Name")) {
    if (auto name = readRobloxString(process, *descriptor + static_cast<uintptr_t>(*nameOffset), 8)) {
      return name;
    }
  }
  if (auto cstringOffset = game_->field("ClassDescriptor.NameCString")) {
    if (auto name = process.readCString(*descriptor + static_cast<uintptr_t>(*cstringOffset))) {
      return name;
    }
    if (auto pointer = process.readPointer(*descriptor + static_cast<uintptr_t>(*cstringOffset))) {
      if (auto name = process.readCString(*pointer)) return name;
    }
  }
  return std::nullopt;
}

std::optional<Instance> Instance::parent() const {
  if (!valid()) return std::nullopt;
  auto parentOffset = game_->field("Instance.Parent");
  if (!parentOffset) return std::nullopt;
  auto parent = game_->process().readPointer(address_ + static_cast<uintptr_t>(*parentOffset));
  if (!parent || *parent == 0) return std::nullopt;
  const uintptr_t pointer = stripPointer(*parent);
  if (!game_->process().isReadable(pointer, 1)) return std::nullopt;
  return Instance(game_, pointer);
}

std::vector<Instance> Instance::children() const {
  std::vector<Instance> result;
  if (!valid()) return result;
  auto childrenOffset = game_->field("DataModel.Children");
  if (!childrenOffset) childrenOffset = game_->field("Instance.Children");
  if (!childrenOffset) return result;

  const Process& process = game_->process();
  const uintptr_t container = address_ + static_cast<uintptr_t>(*childrenOffset);
  auto begin = process.readPointer(container);
  auto end = process.readPointer(container + sizeof(uintptr_t));
  if (!begin || !end || *begin == 0 || *end <= *begin) return result;

  const uintptr_t span = *end - *begin;
  size_t stride = game_->options().childrenStride;
  if (stride == 0 || span % stride != 0) {
    if (span % sizeof(uintptr_t) == 0) {
      stride = sizeof(uintptr_t);
    } else {
      return result;
    }
  }
  const uintptr_t count = span / stride;
  if (count == 0 || count > kMaxChildren) return result;

  result.reserve(static_cast<size_t>(count));
  for (uintptr_t i = 0; i < count; ++i) {
    auto child = process.readPointer(*begin + i * stride);
    if (!child || *child == 0) continue;
    const uintptr_t pointer = stripPointer(*child);
    if (!process.isReadable(pointer, 1)) continue;
    result.emplace_back(game_, pointer);
  }
  return result;
}

std::vector<Instance> Instance::descendants() const {
  std::vector<Instance> result;
  if (!valid()) return result;
  std::vector<Instance> queue;
  queue.push_back(*this);
  size_t index = 0;
  while (index < queue.size() && result.size() < kMaxChildren) {
    const Instance current = queue[index++];
    for (const Instance& child : current.children()) {
      result.push_back(child);
      queue.push_back(child);
      if (result.size() >= kMaxChildren) break;
    }
  }
  return result;
}

std::optional<Instance> Instance::findFirstChild(std::string_view name, bool recursive) const {
  for (const Instance& child : children()) {
    if (auto childName = child.name()) {
      if (*childName == name) return child;
    }
    if (recursive) {
      if (auto nested = child.findFirstChild(name, true)) return nested;
    }
  }
  return std::nullopt;
}

std::optional<Instance> Instance::findFirstChildOfClass(std::string_view className,
                                                         bool recursive) const {
  for (const Instance& child : children()) {
    if (auto childClass = child.className()) {
      if (*childClass == className) return child;
    }
    if (recursive) {
      if (auto nested = child.findFirstChildOfClass(className, true)) return nested;
    }
  }
  return std::nullopt;
}

bool Instance::isA(std::string_view targetClass) const {
  if (!valid()) return false;
  if (targetClass == "Instance" || targetClass == "Object") return true;
  auto own = className();
  if (!own) return false;
  if (*own == targetClass) return true;

  // Optional superclass chain: ClassDescriptor.SuperClass + ClassDescriptor.Name.
  auto descriptorOffset = game_->field("Instance.ClassDescriptor");
  auto nameOffset = game_->field("ClassDescriptor.Name");
  auto superOffset = game_->field("ClassDescriptor.SuperClass");
  if (!descriptorOffset || !nameOffset || !superOffset) return false;

  const Process& process = game_->process();
  auto descriptor = process.readPointer(address_ + static_cast<uintptr_t>(*descriptorOffset));
  for (size_t depth = 0; descriptor && *descriptor != 0 && depth < 64; ++depth) {
    if (!process.isReadable(*descriptor, 1)) break;
    if (auto name = readRobloxString(process, *descriptor + static_cast<uintptr_t>(*nameOffset), 8)) {
      if (*name == targetClass) return true;
    }
    auto next = process.readPointer(*descriptor + static_cast<uintptr_t>(*superOffset));
    if (!next || *next == 0 || *next == *descriptor) break;
    descriptor = next;
  }
  return false;
}

bool Instance::isDescendantOf(const Instance& ancestor) const {
  if (!valid() || !ancestor.valid()) return false;
  auto current = *this;
  for (size_t depth = 0; depth < kMaxHierarchyDepth; ++depth) {
    if (current == ancestor) return true;
    auto next = current.parent();
    if (!next) return false;
    current = *next;
  }
  return false;
}

std::string Instance::path() const {
  std::vector<std::string> parts;
  auto current = *this;
  for (size_t depth = 0; depth < kMaxHierarchyDepth && current.valid(); ++depth) {
    auto part = current.name();
    parts.push_back(part ? *part : "?");
    auto next = current.parent();
    if (!next) break;
    current = *next;
  }
  std::reverse(parts.begin(), parts.end());
  std::string out;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i != 0) out += '.';
    out += parts[i];
  }
  return out;
}

}  // namespace unitedone
