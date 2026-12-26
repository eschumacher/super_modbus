#pragma once

#include <optional>
#include <utility>
#include "../core/status.hpp"
#include "../core/exception_code.hpp"

/**
 * @file result.hpp
 * @brief What a blocking call returns: the value, or why there is none.
 */

namespace supermb {

/**
 * @brief The outcome of a request: a value of type T, or the reason it failed.
 *
 * @code
 * auto registers = master.ReadHoldingRegisters(1, 0, 10);
 * if (registers) {
 *   use(*registers);                        // std::vector<uint16_t>
 * } else if (registers.status() == supermb::core::Status::kException) {
 *   report(registers.exception());          // the device refused: illegal address, busy, ...
 * } else {
 *   report(registers.status());             // timeout, transport failure, malformed response, ...
 * }
 * @endcode
 *
 * It reads like std::optional (`if (result)`, `*result`, `result->`, `value()`, `value_or()`), and compares equal to
 * a value if it holds that value.
 */
template <typename T>
class [[nodiscard]] Result {
 public:
  /** @brief Success. */
  Result(T value)  // NOLINT(google-explicit-constructor): lets a function return the value itself
      : value_(std::move(value)) {}
  /** @brief Failure; `status` is not kOk. */
  Result(core::Status status, ExceptionCode exception = ExceptionCode::kNone)  // NOLINT(google-explicit-constructor)
      : status_(status),
        exception_(exception) {}

  [[nodiscard]] bool ok() const noexcept { return value_.has_value(); }
  [[nodiscard]] bool has_value() const noexcept { return value_.has_value(); }
  explicit operator bool() const noexcept { return value_.has_value(); }

  /** @brief kOk, or why there is no value: kTimeout, kException, kTransportError, kInvalidArgument, ... */
  [[nodiscard]] core::Status status() const noexcept { return status_; }
  /** @brief The device's exception code if status() is kException, otherwise ExceptionCode::kNone. */
  [[nodiscard]] ExceptionCode exception() const noexcept { return exception_; }

  /** @brief The value; only if ok(), which is for the caller to check, as with std::optional. */
  // NOLINTBEGIN(bugprone-unchecked-optional-access)
  [[nodiscard]] T &operator*() & { return *value_; }
  [[nodiscard]] const T &operator*() const & { return *value_; }
  [[nodiscard]] T &&operator*() && { return std::move(*value_); }
  [[nodiscard]] T *operator->() { return &*value_; }
  [[nodiscard]] const T *operator->() const { return &*value_; }
  // NOLINTEND(bugprone-unchecked-optional-access)
  /** @brief The value; throws std::bad_optional_access if there is none. */
  [[nodiscard]] T &value() & { return value_.value(); }
  [[nodiscard]] const T &value() const & { return value_.value(); }
  [[nodiscard]] T &&value() && { return std::move(value_).value(); }
  /** @brief The value, or `fallback` if there is none. */
  template <typename U>
  [[nodiscard]] T value_or(U &&fallback) const & {
    return value_.value_or(std::forward<U>(fallback));
  }

  friend bool operator==(const Result &left, const Result &right) {
    return left.status_ == right.status_ && left.exception_ == right.exception_ && left.value_ == right.value_;
  }
  friend bool operator!=(const Result &left, const Result &right) { return !(left == right); }
  /** @brief True if the result holds a value equal to `right`. */
  friend bool operator==(const Result &left, const T &right) {
    return left.value_.has_value() && *left.value_ == right;
  }
  friend bool operator==(const T &left, const Result &right) { return right == left; }
  friend bool operator!=(const Result &left, const T &right) { return !(left == right); }
  friend bool operator!=(const T &left, const Result &right) { return !(right == left); }

 private:
  std::optional<T> value_;
  core::Status status_{core::Status::kOk};
  ExceptionCode exception_{ExceptionCode::kNone};
};

/** @brief The outcome of a request that returns nothing, such as a write: done, or why not. */
template <>
class [[nodiscard]] Result<void> {
 public:
  /** @brief Success. */
  Result() = default;
  /** @brief Success if `status` is kOk, otherwise failure. */
  Result(core::Status status, ExceptionCode exception = ExceptionCode::kNone)  // NOLINT(google-explicit-constructor)
      : status_(status),
        exception_(exception) {}
  /** @brief Whether a request that returns a value worked, without the value. */
  template <typename T>
  Result(const Result<T> &other)  // NOLINT(google-explicit-constructor)
      : status_(other.status()),
        exception_(other.exception()) {}

  [[nodiscard]] bool ok() const noexcept { return status_ == core::Status::kOk; }
  explicit operator bool() const noexcept { return ok(); }

  /** @brief kOk, or why it failed: kTimeout, kException, kTransportError, kInvalidArgument, ... */
  [[nodiscard]] core::Status status() const noexcept { return status_; }
  /** @brief The device's exception code if status() is kException, otherwise ExceptionCode::kNone. */
  [[nodiscard]] ExceptionCode exception() const noexcept { return exception_; }

  friend bool operator==(const Result &left, const Result &right) {
    return left.status_ == right.status_ && left.exception_ == right.exception_;
  }
  friend bool operator!=(const Result &left, const Result &right) { return !(left == right); }

 private:
  core::Status status_{core::Status::kOk};
  ExceptionCode exception_{ExceptionCode::kNone};
};

}  // namespace supermb
