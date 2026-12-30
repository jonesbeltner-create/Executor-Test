#pragma once

#include <string>
#include <utility>
#include <variant>

#include "unitedone/export.hpp"

namespace unitedone {

enum ErrorCode : int {
  kOk = 0,
  kNotAttached = 1,
  kModuleNotFound = 2,
  kOffsetMissing = 3,
  kInvalidOffsets = 4,
  kMemoryReadFailed = 5,
  kMemoryWriteFailed = 6,
  kInvalidArgument = 7,
  kUnsupported = 8,
  kIoError = 9,
  kPermissionDenied = 10,
  kTimeout = 11,
  kExecutionError = 12,
  kInvalidJson = 13,
  kNotFound = 14,
  kAlreadyExists = 15,
};

struct Error {
  int code = kOk;
  std::string message;
};

struct Status {
  bool ok = true;
  Error error;

  static Status success() { return Status{}; }
  static Status failure(int code, std::string message) {
    return Status{false, Error{code, std::move(message)}};
  }

  explicit operator bool() const { return ok; }
};

template <typename T>
class Result {
 public:
  Result(T value) : storage_(std::move(value)) {}
  Result(Error error) : storage_(std::move(error)) {}

  static Result failure(int code, std::string message) {
    return Result(Error{code, std::move(message)});
  }

  bool ok() const { return std::holds_alternative<T>(storage_); }
  explicit operator bool() const { return ok(); }

  T& value() & { return std::get<T>(storage_); }
  const T& value() const& { return std::get<T>(storage_); }
  T&& value() && { return std::get<T>(std::move(storage_)); }

  T* operator->() { return &value(); }
  const T* operator->() const { return &value(); }
  T& operator*() & { return value(); }
  const T& operator*() const& { return value(); }

  const Error& error() const { return std::get<Error>(storage_); }

  T valueOr(T fallback) const {
    return ok() ? std::get<T>(storage_) : std::move(fallback);
  }

 private:
  std::variant<T, Error> storage_;
};

template <>
class Result<void> {
 public:
  Result() = default;
  Result(Error error) : error_(std::move(error)), ok_(false) {}

  static Result failure(int code, std::string message) {
    return Result(Error{code, std::move(message)});
  }

  bool ok() const { return ok_; }
  explicit operator bool() const { return ok_; }
  const Error& error() const { return error_; }

 private:
  Error error_;
  bool ok_ = true;
};

}  // namespace unitedone
