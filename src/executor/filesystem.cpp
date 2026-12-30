#include "unitedone/executor/filesystem.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace unitedone::executor {

namespace {

std::string lowerCopy(std::string text) {
  for (char& ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  return text;
}

bool pathIsInside(const std::filesystem::path& base, const std::filesystem::path& target) {
  auto baseIt = base.begin();
  auto targetIt = target.begin();
  for (; baseIt != base.end(); ++baseIt, ++targetIt) {
    if (targetIt == target.end()) return false;
    std::string a = baseIt->string();
    std::string b = targetIt->string();
#if defined(_WIN32)
    a = lowerCopy(a);
    b = lowerCopy(b);
#endif
    if (a != b) return false;
  }
  return true;
}

}  // namespace

SandboxFilesystem::SandboxFilesystem(const std::filesystem::path& workspace) {
  workspace_ = workspace.lexically_normal();
}

Result<void> SandboxFilesystem::setWorkspace(const std::filesystem::path& workspace) {
  if (workspace.empty()) {
    return Result<void>::failure(kInvalidArgument, "workspace directory cannot be empty");
  }
  std::error_code ec;
  std::filesystem::create_directories(workspace, ec);
  if (ec) {
    return Result<void>::failure(kIoError,
                                 "cannot create workspace directory: " + ec.message());
  }
  workspace_ = std::filesystem::weakly_canonical(workspace, ec);
  if (ec) workspace_ = workspace.lexically_normal();
  return Result<void>();
}

Result<std::filesystem::path> SandboxFilesystem::resolve(std::string_view relative) const {
  if (workspace_.empty()) {
    return Result<std::filesystem::path>::failure(
        kInvalidArgument, "workspace directory is not set (call setWorkspace first)");
  }
  std::string normalized(relative);
  if (normalized.find('\0') != std::string::npos) {
    return Result<std::filesystem::path>::failure(kPermissionDenied, "path contains a NUL byte");
  }
  for (char& ch : normalized) {
    if (ch == '\\') ch = '/';
  }
  if (!normalized.empty() && normalized.front() == '/') {
    return Result<std::filesystem::path>::failure(kPermissionDenied,
                                                  "absolute paths are not allowed: " +
                                                      std::string(relative));
  }

  std::filesystem::path target = workspace_;
  size_t start = 0;
  while (start <= normalized.size()) {
    const size_t end = normalized.find('/', start);
    const size_t stop = end == std::string::npos ? normalized.size() : end;
    const std::string_view segment(normalized.data() + start, stop - start);
    if (!segment.empty() && segment != ".") {
      if (segment == "..") {
        return Result<std::filesystem::path>::failure(
            kPermissionDenied, "path escapes the workspace: " + std::string(relative));
      }
      if (segment.find(':') != std::string_view::npos) {
        return Result<std::filesystem::path>::failure(
            kPermissionDenied, "drive prefixes are not allowed: " + std::string(relative));
      }
      target /= std::string(segment);
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }

  std::error_code ec;
  std::filesystem::path canonicalBase = std::filesystem::weakly_canonical(workspace_, ec);
  if (ec) canonicalBase = workspace_.lexically_normal();
  std::filesystem::path canonicalTarget = std::filesystem::weakly_canonical(target, ec);
  if (ec) canonicalTarget = target.lexically_normal();
  if (!pathIsInside(canonicalBase, canonicalTarget)) {
    return Result<std::filesystem::path>::failure(
        kPermissionDenied, "path escapes the workspace: " + std::string(relative));
  }
  return canonicalTarget;
}

Result<std::string> SandboxFilesystem::readFile(std::string_view relative) const {
  auto path = resolve(relative);
  if (!path) return Result<std::string>(path.error());
  std::error_code ec;
  if (!std::filesystem::exists(*path, ec) || std::filesystem::is_directory(*path, ec)) {
    return Result<std::string>::failure(kNotFound, "file not found: " + std::string(relative));
  }
  std::ifstream stream(*path, std::ios::binary);
  if (!stream) {
    return Result<std::string>::failure(kIoError, "cannot open file: " + std::string(relative));
  }
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  if (stream.bad()) {
    return Result<std::string>::failure(kIoError, "failed reading file: " + std::string(relative));
  }
  return buffer.str();
}

Result<void> SandboxFilesystem::writeFile(std::string_view relative, std::string_view data,
                                          bool append) {
  auto path = resolve(relative);
  if (!path) return Result<void>(path.error());
  std::error_code ec;
  if (std::filesystem::is_directory(*path, ec)) {
    return Result<void>::failure(kInvalidArgument,
                                 "cannot write to a directory: " + std::string(relative));
  }
  if (path->has_parent_path()) {
    std::filesystem::create_directories(path->parent_path(), ec);
    if (ec) {
      return Result<void>::failure(kIoError, "cannot create parent directory: " + ec.message());
    }
  }
  std::ios::openmode mode = std::ios::binary | (append ? std::ios::app : std::ios::trunc);
  std::ofstream stream(*path, mode);
  if (!stream) {
    return Result<void>::failure(kIoError, "cannot open file for writing: " + std::string(relative));
  }
  stream.write(data.data(), static_cast<std::streamsize>(data.size()));
  if (!stream) {
    return Result<void>::failure(kIoError, "failed writing file: " + std::string(relative));
  }
  return Result<void>();
}

Result<void> SandboxFilesystem::deleteFile(std::string_view relative) {
  auto path = resolve(relative);
  if (!path) return Result<void>(path.error());
  std::error_code ec;
  if (!std::filesystem::exists(*path, ec)) {
    return Result<void>::failure(kNotFound, "file not found: " + std::string(relative));
  }
  if (std::filesystem::is_directory(*path, ec)) {
    return Result<void>::failure(kInvalidArgument, "path is a directory: " + std::string(relative));
  }
  if (!std::filesystem::remove(*path, ec) || ec) {
    return Result<void>::failure(kIoError, "cannot delete file: " + ec.message());
  }
  return Result<void>();
}

Result<void> SandboxFilesystem::makeFolder(std::string_view relative) {
  auto path = resolve(relative);
  if (!path) return Result<void>(path.error());
  std::error_code ec;
  if (std::filesystem::is_regular_file(*path, ec)) {
    return Result<void>::failure(kAlreadyExists,
                                 "a file already exists at: " + std::string(relative));
  }
  std::filesystem::create_directories(*path, ec);
  if (ec) {
    return Result<void>::failure(kIoError, "cannot create folder: " + ec.message());
  }
  return Result<void>();
}

Result<void> SandboxFilesystem::deleteFolder(std::string_view relative) {
  auto path = resolve(relative);
  if (!path) return Result<void>(path.error());
  std::error_code ec;
  if (!std::filesystem::exists(*path, ec)) {
    return Result<void>::failure(kNotFound, "folder not found: " + std::string(relative));
  }
  if (!std::filesystem::is_directory(*path, ec)) {
    return Result<void>::failure(kInvalidArgument, "path is not a folder: " + std::string(relative));
  }
  std::filesystem::path canonicalBase = std::filesystem::weakly_canonical(workspace_, ec);
  if (!ec && canonicalBase == *path) {
    return Result<void>::failure(kPermissionDenied, "cannot delete the workspace root");
  }
  std::filesystem::remove_all(*path, ec);
  if (ec) {
    return Result<void>::failure(kIoError, "cannot delete folder: " + ec.message());
  }
  return Result<void>();
}

Result<bool> SandboxFilesystem::exists(std::string_view relative) const {
  auto path = resolve(relative);
  if (!path) return Result<bool>(path.error());
  std::error_code ec;
  return std::filesystem::exists(*path, ec);
}

Result<bool> SandboxFilesystem::isFolder(std::string_view relative) const {
  auto path = resolve(relative);
  if (!path) return Result<bool>(path.error());
  std::error_code ec;
  return std::filesystem::is_directory(*path, ec);
}

Result<std::vector<std::string>> SandboxFilesystem::list(std::string_view relative) const {
  auto directory = resolve(relative);
  if (!directory) return Result<std::vector<std::string>>(directory.error());
  std::error_code ec;
  if (!std::filesystem::exists(*directory, ec) ||
      !std::filesystem::is_directory(*directory, ec)) {
    return Result<std::vector<std::string>>::failure(
        kNotFound, "folder not found: " + std::string(relative));
  }
  std::vector<std::string> entries;
  for (const auto& item : std::filesystem::directory_iterator(*directory, ec)) {
    if (ec) break;
    std::error_code relError;
    auto rel = std::filesystem::relative(item.path(), workspace_, relError);
    if (relError) continue;
    entries.push_back(rel.generic_string());
  }
  std::sort(entries.begin(), entries.end());
  return entries;
}

}  // namespace unitedone::executor
