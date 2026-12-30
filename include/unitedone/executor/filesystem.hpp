#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "unitedone/export.hpp"
#include "unitedone/status.hpp"

namespace unitedone::executor {

// Sandboxed file API backing the UNC readfile/writefile/listfiles family.
// All paths are relative to the workspace directory; absolute paths, drive
// prefixes and ".." traversal are rejected.
class SandboxFilesystem {
 public:
  SandboxFilesystem() = default;
  explicit SandboxFilesystem(const std::filesystem::path& workspace);

  Result<void> setWorkspace(const std::filesystem::path& workspace);
  const std::filesystem::path& workspace() const { return workspace_; }
  bool hasWorkspace() const { return !workspace_.empty(); }

  Result<std::filesystem::path> resolve(std::string_view relative) const;

  Result<std::string> readFile(std::string_view relative) const;
  Result<void> writeFile(std::string_view relative, std::string_view data, bool append = false);
  Result<void> deleteFile(std::string_view relative);
  Result<void> makeFolder(std::string_view relative);
  Result<void> deleteFolder(std::string_view relative);
  Result<bool> exists(std::string_view relative) const;
  Result<bool> isFolder(std::string_view relative) const;
  Result<std::vector<std::string>> list(std::string_view relative = {}) const;

 private:
  std::filesystem::path workspace_;
};

}  // namespace unitedone::executor
