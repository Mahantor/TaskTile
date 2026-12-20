// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "platform/SingleInstance.h"

#include "common/Util.h"

namespace tt {

SingleInstance::~SingleInstance() {
  if (mutex_ != nullptr) {
    CloseHandle(mutex_);
    mutex_ = nullptr;
  }
}

bool SingleInstance::Acquire(const wchar_t* name) {
  mutex_ = CreateMutexW(nullptr, FALSE, name);
  if (mutex_ == nullptr) {
    // Cannot create the guard at all: run anyway rather than refusing to start.
    return true;
  }
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    CloseHandle(mutex_);
    mutex_ = nullptr;
    return false;
  }
  return true;
}

}  // namespace tt
