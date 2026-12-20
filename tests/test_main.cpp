// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "TestHarness.h"

#include <windows.h>

#include <cstdio>
#include <string>

namespace tt {
namespace testing {
namespace {
int g_failures = 0;
}  // namespace

std::vector<TestCase>& Registry() {
  static std::vector<TestCase> registry;
  return registry;
}

void Fail(const char* file, int line, const std::string& message) {
  ++g_failures;
  std::fprintf(stderr, "  FAIL %s:%d  %s\n", file, line, message.c_str());
}

int FailureCount() { return g_failures; }

int RunAll() {
  int executed = 0;
  for (const auto& test : Registry()) {
    const int before = g_failures;
    std::printf("[ RUN  ] %s\n", test.name);
    test.fn();
    ++executed;
    if (g_failures == before) {
      std::printf("[  OK  ] %s\n", test.name);
    } else {
      std::printf("[ FAIL ] %s\n", test.name);
    }
  }
  std::printf("\n%d tests, %d failure(s)\n", executed, g_failures);
  return g_failures == 0 ? 0 : 1;
}

}  // namespace testing
}  // namespace tt

int main() {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  return tt::testing::RunAll();
}
