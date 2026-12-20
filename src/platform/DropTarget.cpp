// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "platform/DropTarget.h"

#include "common/Util.h"

#include <shellapi.h>

#include <filesystem>

namespace tt {
namespace {

constexpr DWORD kAllowedEffects = DROPEFFECT_COPY | DROPEFFECT_LINK;

}  // namespace

std::vector<std::wstring> ExtractDroppedPaths(IDataObject* data) {
  std::vector<std::wstring> paths;
  if (data == nullptr) return paths;

  FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
  STGMEDIUM medium{};
  if (FAILED(data->GetData(&format, &medium))) return paths;

  HDROP drop = static_cast<HDROP>(GlobalLock(medium.hGlobal));
  if (drop != nullptr) {
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
      const UINT length = DragQueryFileW(drop, i, nullptr, 0);
      if (length == 0) continue;
      std::wstring path(length + 1, L'\0');
      const UINT copied = DragQueryFileW(drop, i, path.data(), length + 1);
      if (copied > 0) {
        path.resize(copied);
        paths.push_back(std::move(path));
      }
    }
    GlobalUnlock(medium.hGlobal);
  }
  ReleaseStgMedium(&medium);
  return paths;
}

DropTarget::DropTarget(HWND hwnd, DropCallback onDrop, HoverCallback onHover)
    : hwnd_(hwnd), onDrop_(std::move(onDrop)), onHover_(std::move(onHover)) {}

DropTarget* DropTarget::Create(HWND hwnd, DropCallback onDrop, HoverCallback onHover) {
  if (hwnd == nullptr) return nullptr;
  auto* target = new DropTarget(hwnd, std::move(onDrop), std::move(onHover));
  if (FAILED(RegisterDragDrop(hwnd, target))) {
    delete target;
    return nullptr;
  }
  return target;
}

void DropTarget::Detach() {
  if (hwnd_ != nullptr) {
    RevokeDragDrop(hwnd_);
    hwnd_ = nullptr;
  }
  onDrop_ = nullptr;
  onHover_ = nullptr;
}

HRESULT DropTarget::QueryInterface(REFIID riid, void** object) {
  if (object == nullptr) return E_POINTER;
  if (riid == IID_IUnknown || riid == IID_IDropTarget) {
    *object = static_cast<IDropTarget*>(this);
    AddRef();
    return S_OK;
  }
  *object = nullptr;
  return E_NOINTERFACE;
}

ULONG DropTarget::AddRef() { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }

ULONG DropTarget::Release() {
  const LONG refs = InterlockedDecrement(&refs_);
  if (refs == 0) delete this;
  return static_cast<ULONG>(refs);
}

bool DropTarget::HasSupportedFile(IDataObject* data) const {
  for (const std::wstring& path : ExtractDroppedPaths(data)) {
    if (IsSupportedPath(std::filesystem::path(path))) return true;
  }
  return false;
}

HRESULT DropTarget::DragEnter(IDataObject* data, DWORD, POINTL, DWORD* effect) {
  const bool acceptable = data != nullptr && HasSupportedFile(data);
  if (effect != nullptr) *effect = acceptable ? DROPEFFECT_COPY : DROPEFFECT_NONE;
  if (acceptable && !hovering_) {
    hovering_ = true;
    if (onHover_) onHover_(true);
  }
  return S_OK;
}

HRESULT DropTarget::DragOver(DWORD, POINTL, DWORD* effect) {
  if (effect != nullptr) *effect = hovering_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
  return S_OK;
}

HRESULT DropTarget::DragLeave() {
  if (hovering_) {
    hovering_ = false;
    if (onHover_) onHover_(false);
  }
  return S_OK;
}

HRESULT DropTarget::Drop(IDataObject* data, DWORD, POINTL, DWORD* effect) {
  if (effect != nullptr) *effect = DROPEFFECT_COPY;
  const bool wasHovering = hovering_;
  hovering_ = false;
  if (wasHovering && onHover_) onHover_(false);
  if (data == nullptr) return S_OK;

  std::vector<std::wstring> supported;
  for (std::wstring& path : ExtractDroppedPaths(data)) {
    if (IsSupportedPath(std::filesystem::path(path))) supported.push_back(std::move(path));
  }
  if (!supported.empty() && onDrop_) onDrop_(std::move(supported));
  return S_OK;
}

}  // namespace tt
