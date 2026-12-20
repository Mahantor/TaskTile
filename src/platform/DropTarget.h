// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Shell drop target (IDropTarget) used by the tile and the launcher.
#pragma once

#include <windows.h>
#include <oleidl.h>

#include <functional>
#include <string>
#include <vector>

namespace tt {

std::vector<std::wstring> ExtractDroppedPaths(IDataObject* data);

class DropTarget : public IDropTarget {
 public:
  using DropCallback = std::function<void(std::vector<std::wstring>)>;
  using HoverCallback = std::function<void(bool hovering)>;

  // Registers itself with RegisterDragDrop; ownership stays with the caller.
  static DropTarget* Create(HWND hwnd, DropCallback onDrop, HoverCallback onHover);
  void Detach();

  // IUnknown
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override;
  ULONG STDMETHODCALLTYPE AddRef() override;
  ULONG STDMETHODCALLTYPE Release() override;

  // IDropTarget
  HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD keyState, POINTL point,
                                      DWORD* effect) override;
  HRESULT STDMETHODCALLTYPE DragOver(DWORD keyState, POINTL point, DWORD* effect) override;
  HRESULT STDMETHODCALLTYPE DragLeave() override;
  HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD keyState, POINTL point,
                                 DWORD* effect) override;

 private:
  DropTarget(HWND hwnd, DropCallback onDrop, HoverCallback onHover);
  ~DropTarget() = default;
  bool HasSupportedFile(IDataObject* data) const;

  LONG refs_ = 1;
  HWND hwnd_ = nullptr;
  DropCallback onDrop_;
  HoverCallback onHover_;
  bool hovering_ = false;
};

}  // namespace tt
