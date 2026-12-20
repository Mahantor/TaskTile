// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Screen-space geometry of TaskTile's own taskbar button.
//
// Windows offers no direct API for "where is my taskbar button", but UI Automation exposes the
// shell's task buttons with their rectangles, keyed by the AppUserModel.ID of the process. The
// shutter uses that rectangle as its anchor, so the panel unrolls from the icon even when the
// request did not come from a click on the taskbar itself (hotkey, jump list, Start menu), and the
// same rectangle decides whether a click landed on the button.
#include "platform/TaskbarButton.h"

#include <objbase.h>
#include <atomic>
#include <mutex>
#include <functional>
#include <thread>
#include <oleauto.h>
#include <UIAutomation.h>

namespace tt {
namespace {

constexpr wchar_t kTaskbarClass[] = L"Shell_TrayWnd";

template <typename T>
class ComPtr {
 public:
  ComPtr() = default;
  ~ComPtr() { if (ptr_ != nullptr) ptr_->Release(); }
  ComPtr(const ComPtr&) = delete;
  ComPtr& operator=(const ComPtr&) = delete;

  T* operator->() const { return ptr_; }
  T** Put() {
    if (ptr_ != nullptr) { ptr_->Release(); ptr_ = nullptr; }
    return &ptr_;
  }
  explicit operator bool() const { return ptr_ != nullptr; }

 private:
  T* ptr_ = nullptr;
};

bool RectOf(IUIAutomationElement* element, RECT* rect) {
  RECT bounds{};
  if (element == nullptr || rect == nullptr) return false;
  if (FAILED(element->get_CurrentBoundingRectangle(&bounds))) return false;
  if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) return false;
  *rect = bounds;
  return true;
}

// The shell's automation id for a task button is "Appid:" followed by the AppUserModel.ID. The
// space after the colon comes and goes between shells, so it is ignored.
bool IsOwnButtonElement(IUIAutomationElement* element) {
  if (element == nullptr) return false;
  BSTR id = nullptr;
  if (SUCCEEDED(element->get_CurrentAutomationId(&id)) && id != nullptr) {
    std::wstring compact;
    for (const wchar_t* p = id; *p != L'\0'; ++p) {
      if (*p != L' ') compact.push_back(*p);
    }
    SysFreeString(id);
    if (compact == L"Appid:TaskTile.Launcher") return true;
  } else if (id != nullptr) {
    SysFreeString(id);
  }
  CONTROLTYPEID type = 0;
  if (FAILED(element->get_CurrentControlType(&type)) || type != UIA_ButtonControlTypeId) return false;
  BSTR name = nullptr;
  if (FAILED(element->get_CurrentName(&name)) || name == nullptr) return false;
  const bool matches = wcsncmp(name, L"TaskTile", 8) == 0;
  SysFreeString(name);
  return matches;
}

// Finds the task button of appUserModelId in the taskbar and fills rect with its screen bounds.
bool FindButtonRect(const std::wstring& appUserModelId, RECT* rect) {
  if (rect == nullptr) return false;

  ComPtr<IUIAutomation> automation;
  if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                              __uuidof(IUIAutomation),
                              reinterpret_cast<void**>(automation.Put()))) ||
      !automation) {
    return false;
  }

  ComPtr<IUIAutomationElement> root;
  if (FAILED(automation->GetRootElement(root.Put())) || !root) return false;

  ComPtr<IUIAutomationCondition> trayCondition;
  VARIANT classValue;
  VariantInit(&classValue);
  classValue.vt = VT_BSTR;
  classValue.bstrVal = SysAllocString(kTaskbarClass);
  if (classValue.bstrVal == nullptr) return false;
  const HRESULT conditionResult = automation->CreatePropertyCondition(
      UIA_ClassNamePropertyId, classValue, trayCondition.Put());
  VariantClear(&classValue);
  if (FAILED(conditionResult) || !trayCondition) return false;

  ComPtr<IUIAutomationElement> tray;
  if (FAILED(root->FindFirst(TreeScope_Children, trayCondition.operator->(), tray.Put())) || !tray) {
    return false;
  }

  // Preferred key: the automation id the shell builds from the AppUserModel.ID.
  const std::wstring automationId = L"Appid:" + appUserModelId;
  ComPtr<IUIAutomationCondition> idCondition;
  VARIANT idValue;
  VariantInit(&idValue);
  idValue.vt = VT_BSTR;
  idValue.bstrVal = SysAllocString(automationId.c_str());
  if (idValue.bstrVal == nullptr) return false;
  const HRESULT idResult = automation->CreatePropertyCondition(
      UIA_AutomationIdPropertyId, idValue, idCondition.Put());
  VariantClear(&idValue);
  if (SUCCEEDED(idResult) && idCondition) {
    ComPtr<IUIAutomationElement> button;
    if (SUCCEEDED(tray->FindFirst(TreeScope_Descendants, idCondition.operator->(), button.Put())) &&
        button && RectOf(button.operator->(), rect)) {
      return true;
    }
  }

  // Fallback: a task button whose name starts with the application name.
  ComPtr<IUIAutomationCondition> all;
  VARIANT none;
  VariantInit(&none);
  if (FAILED(automation->CreateTrueCondition(all.Put())) || !all) return false;

  ComPtr<IUIAutomationElementArray> children;
  if (FAILED(tray->FindAll(TreeScope_Descendants, all.operator->(), children.Put())) || !children) {
    return false;
  }

  int count = 0;
  if (FAILED(children->get_Length(&count))) return false;
  for (int i = 0; i < count; ++i) {
    ComPtr<IUIAutomationElement> element;
    if (FAILED(children->GetElement(i, element.Put())) || !element) continue;
    if (!IsOwnButtonElement(element.operator->())) continue;
    if (RectOf(element.operator->(), rect)) return true;
  }
  return false;
}

// The UI Automation round trip costs tens to hundreds of milliseconds - it talks to explorer, and
// on a busy shell it can take much longer. Running it on the UI thread stops the message loop, and
// Windows shows the "loading" cursor over our window while it waits. So the query runs on a worker
// and the UI thread only ever reads the last answer.
std::function<void(const std::wstring&)> g_buttonRectLogger;

struct ButtonRectCache {
  std::mutex lock;
  RECT rect{};
  ULONGLONG tick = 0;
  bool valid = false;
  std::atomic<bool> refreshing{false};
};

ButtonRectCache& Cache() {
  static ButtonRectCache cache;
  return cache;
}

void RefreshInBackground() {
  ButtonRectCache& cache = Cache();
  if (cache.refreshing.exchange(true)) return;  // one query at a time
  std::thread([&cache] {
    // COM is per thread: the worker owns its own apartment, and it goes away with the thread.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    RECT found{};
    const bool ok = FindButtonRect(L"TaskTile.Launcher", &found);
    if (g_buttonRectLogger != nullptr) {
      g_buttonRectLogger(std::wstring(L"Taskbar button: background rect refresh ") +
                         (ok ? L"found " + std::to_wstring(found.left) + L"," +
                                   std::to_wstring(found.top)
                             : L"FAILED (com=0x" +
                                   std::to_wstring(static_cast<unsigned long>(com)) + L")"));
    }
    if (SUCCEEDED(com)) CoUninitialize();
    if (ok) {
      std::lock_guard<std::mutex> guard(cache.lock);
      cache.rect = found;
      cache.tick = GetTickCount64();
      cache.valid = true;
    }
    cache.refreshing.store(false);
  }).detach();
}

}  // namespace

void RequestTaskbarButtonRectRefresh() { RefreshInBackground(); }

void SetTaskbarButtonLogger(std::function<void(const std::wstring&)> logger) {
  g_buttonRectLogger = std::move(logger);
}

bool CachedButtonRect(RECT* rect, ULONGLONG maxAgeMs) {
  if (rect == nullptr) return false;
  ButtonRectCache& cache = Cache();
  {
    std::lock_guard<std::mutex> guard(cache.lock);
    if (cache.valid && GetTickCount64() - cache.tick <= maxAgeMs) {
      *rect = cache.rect;
      return true;
    }
    if (cache.valid) *rect = cache.rect;  // stale but usable: better than nothing while the query runs
  }
  RefreshInBackground();
  bool have = false;
  {
    std::lock_guard<std::mutex> guard(cache.lock);
    have = cache.valid;
    if (have) *rect = cache.rect;
  }
  return have;
}

bool FindTaskbarButtonCenter(const std::wstring& appUserModelId, POINT* center) {
  if (center == nullptr) return false;
  RECT rect{};
  if (!CachedButtonRect(&rect, 1500)) {
    // No rectangle yet: the caller falls back to the pointer position instead of waiting.
    if (appUserModelId == L"TaskTile.Launcher") RefreshInBackground();
    return false;
  }
  center->x = rect.left + (rect.right - rect.left) / 2;
  center->y = rect.top + (rect.bottom - rect.top) / 2;
  return true;
}

bool FindTaskbarButtonRect(const std::wstring& appUserModelId, RECT* rect) {
  // Explicit, synchronous query: used at startup, before any window is on screen.
  return FindButtonRect(appUserModelId, rect);
}

bool GetTaskbarButtonRectCached(RECT* rect, unsigned long long maxAgeMs) {
  return CachedButtonRect(rect, static_cast<ULONGLONG>(maxAgeMs));
}

bool IsPointOverTaskbar(POINT point) {
  // Windows 11 draws the task buttons inside XAML islands whose window chain does not reach
  // Shell_TrayWnd, so asking WindowFromPoint which class is under the cursor answers "not the
  // taskbar" as often as not. The taskbar's own rectangle is what the user means.
  static const wchar_t* const kClasses[] = {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"};
  for (const wchar_t* name : kClasses) {
    const HWND tray = FindWindowW(name, nullptr);
    if (tray == nullptr) continue;
    RECT rect{};
    if (!GetWindowRect(tray, &rect)) continue;
    if (PtInRect(&rect, point) != FALSE) return true;
  }
  return false;
}

namespace {

// A button rectangle has to look like a taskbar button: a small box sitting inside the taskbar.
// UIA occasionally answers with a pane-sized rectangle (or with the launcher's own window), and a
// stale answer like that made a click inside the open shutter look like a click on the icon.
bool LooksLikeTaskbarButton(const RECT& rect) {
  const int width = rect.right - rect.left;
  const int height = rect.bottom - rect.top;
  if (width < 20 || width > 160 || height < 20 || height > 120) return false;
  HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
  if (taskbar == nullptr) taskbar = FindWindowW(L"Shell_SecondaryTrayWnd", nullptr);
  RECT band{};
  if (taskbar != nullptr && GetWindowRect(taskbar, &band) != FALSE) {
    POINT centre{(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
    if (PtInRect(&band, centre) == FALSE) return false;
  }
  HWND launcher = FindWindowW(L"TaskTile.Launcher", nullptr);
  if (launcher != nullptr) {
    RECT panel{};
    if (GetWindowRect(launcher, &panel) != FALSE &&
        std::abs(panel.left - rect.left) < 4 && std::abs(panel.top - rect.top) < 4 &&
        std::abs(panel.right - rect.right) < 4 && std::abs(panel.bottom - rect.bottom) < 4) {
      return false;
    }
  }
  return true;
}

}  // namespace

bool IsPointOverOwnTaskbarButton(POINT point, bool refreshIfStale) {
  // ElementFromPoint reports the taskbar pane for the buttons themselves, so the hit test is done
  // against the button's rectangle instead. A stale answer is better than a slow one while a drag
  // is running, so the cache is only refreshed when the caller allows it.
  const ULONGLONG maxAge = refreshIfStale ? 1500 : 60000;
  RECT rect{};
  if (!CachedButtonRect(&rect, static_cast<ULONGLONG>(maxAge))) return false;
  if (!LooksLikeTaskbarButton(rect)) return false;
  return PtInRect(&rect, point) != FALSE;
}

}  // namespace tt
