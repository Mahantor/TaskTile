// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Named-mutex single instance guard.
#pragma once

#include <windows.h>

namespace tt {

class SingleInstance {
 public:
  SingleInstance() = default;
  ~SingleInstance();
  SingleInstance(const SingleInstance&) = delete;
  SingleInstance& operator=(const SingleInstance&) = delete;

  // Returns false when another instance already owns the mutex.
  bool Acquire(const wchar_t* name);

 private:
  HANDLE mutex_ = nullptr;
};

}  // namespace tt
