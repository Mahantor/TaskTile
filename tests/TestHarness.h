// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Minimal self-contained test harness: no third-party test framework is needed for
// the handful of unit tests this project ships.
#pragma once

#include <string>
#include <vector>

namespace tt {
namespace testing {

struct TestCase {
  const char* name;
  void (*fn)();
};

std::vector<TestCase>& Registry();
int RunAll();

struct Registrar {
  Registrar(const char* name, void (*fn)()) { Registry().push_back({name, fn}); }
};

// Reported by CHECK macros; keeps running so one failure does not mask others.
void Fail(const char* file, int line, const std::string& message);
int FailureCount();

}  // namespace testing
}  // namespace tt

#define TT_CONCAT_INNER(a, b) a##b
#define TT_CONCAT(a, b) TT_CONCAT_INNER(a, b)

#define TEST(name)                                                      \
  static void name();                                                   \
  static ::tt::testing::Registrar TT_CONCAT(registrar_, __LINE__)(#name, name); \
  static void name()

#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) ::tt::testing::Fail(__FILE__, __LINE__, "CHECK failed: " #cond); \
  } while (false)

#define CHECK_EQ(actual, expected)                                       \
  do {                                                                  \
    const auto& a_ = (actual);                                          \
    const auto& e_ = (expected);                                        \
    if (!(a_ == e_)) {                                                  \
      ::tt::testing::Fail(__FILE__, __LINE__,                            \
                          std::string("CHECK_EQ failed: " #actual " != " #expected)); \
    }                                                                   \
  } while (false)

#define CHECK_NEAR(actual, expected, tolerance)                          \
  do {                                                                  \
    const double a_ = (actual);                                         \
    const double e_ = (expected);                                       \
    const double d_ = a_ > e_ ? a_ - e_ : e_ - a_;                      \
    if (!(d_ <= (tolerance))) {                                         \
      ::tt::testing::Fail(__FILE__, __LINE__,                            \
                          std::string("CHECK_NEAR failed: " #actual));   \
    }                                                                   \
  } while (false)
