// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "platform/PinThroughShell.h"

#include <windows.h>

#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>

#include <cstdio>
#include <utility>
#include <utility>
#include <vector>

#include "platform/TaskbarPin.h"

#include <cwctype>

namespace tt {
namespace {

template <typename T>
class Com {
 public:
  Com() = default;
  ~Com() {
    if (ptr_ != nullptr) ptr_->Release();
  }
  Com(const Com&) = delete;
  Com& operator=(const Com&) = delete;
  Com(Com&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
  Com& operator=(Com&& other) noexcept {
    if (this != &other) {
      if (ptr_ != nullptr) ptr_->Release();
      ptr_ = other.ptr_;
      other.ptr_ = nullptr;
    }
    return *this;
  }
  T* operator->() const { return ptr_; }
  T** Put() {
    if (ptr_ != nullptr) {
      ptr_->Release();
      ptr_ = nullptr;
    }
    return &ptr_;
  }
  explicit operator bool() const { return ptr_ != nullptr; }

 private:
  T* ptr_ = nullptr;
};

void SendKey(WORD virtualKey) {
  INPUT input[2]{};
  input[0].type = INPUT_KEYBOARD;
  input[0].ki.wVk = virtualKey;
  input[1].type = INPUT_KEYBOARD;
  input[1].ki.wVk = virtualKey;
  input[1].ki.dwFlags = KEYEVENTF_KEYUP;
  SendInput(2, input, sizeof(INPUT));
}

void TypeText(const std::wstring& text) {
  std::vector<INPUT> inputs;
  inputs.reserve(text.size() * 2);
  for (wchar_t ch : text) {
    INPUT down{};
    down.type = INPUT_KEYBOARD;
    down.ki.wScan = ch;
    down.ki.dwFlags = KEYEVENTF_UNICODE;
    inputs.push_back(down);
    INPUT up = down;
    up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
    inputs.push_back(up);
  }
  if (!inputs.empty()) SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
}

void ClickAt(POINT point, bool rightButton) {
  SetCursorPos(point.x, point.y);
  INPUT inputs[2]{};
  const DWORD down = rightButton ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
  const DWORD up = rightButton ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
  inputs[0].type = INPUT_MOUSE;
  inputs[0].mi.dwFlags = down;
  inputs[1].type = INPUT_MOUSE;
  inputs[1].mi.dwFlags = up;
  SendInput(2, inputs, sizeof(INPUT));
}


// Only the shell's own surfaces may be searched. Without this the scan below matched any text on
// the desktop that happened to contain "taskbar" and "pin" - including a log file open in an editor.
bool IsShellProcess(DWORD pid) {
  static std::vector<std::pair<DWORD, bool>> cache;
  for (const auto& entry : cache) {
    if (entry.first == pid) return entry.second;
  }
  bool shell = false;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (process != nullptr) {
    wchar_t path[MAX_PATH]{};
    DWORD size = MAX_PATH;
    if (QueryFullProcessImageNameW(process, 0, path, &size)) {
      const wchar_t* name = wcsrchr(path, L'\\');
      name = name != nullptr ? name + 1 : path;
      static const wchar_t* kShelling[] = {L"explorer.exe",
                                           L"StartMenuExperienceHost.exe",
                                           L"SearchHost.exe",
                                           L"SearchApp.exe",
                                           L"ShellExperienceHost.exe",
                                           L"TextInputHost.exe"};
      for (const wchar_t* candidate : kShelling) {
        if (_wcsicmp(name, candidate) == 0) {
          shell = true;
          break;
        }
      }
    }
    CloseHandle(process);
  }
  cache.emplace_back(pid, shell);
  return shell;
}

DWORD ProcessOf(IUIAutomationElement* element) {
  if (element == nullptr) return 0;
  int pid = 0;
  if (FAILED(element->get_CurrentProcessId(&pid))) return 0;
  return static_cast<DWORD>(pid);
}

// Every top-level window that belongs to the shell's own UI (Start, search, menus, taskbar).
std::vector<Com<IUIAutomationElement>> ShellUiRoots(IUIAutomation* automation) {
  std::vector<Com<IUIAutomationElement>> roots;
  Com<IUIAutomationElement> root;
  if (FAILED(automation->GetRootElement(root.Put())) || !root) return roots;
  Com<IUIAutomationCondition> all;
  if (FAILED(automation->CreateTrueCondition(all.Put())) || !all) return roots;
  Com<IUIAutomationElementArray> windows;
  if (FAILED(root->FindAll(TreeScope_Children, all.operator->(), windows.Put())) || !windows) {
    return roots;
  }
  int count = 0;
  windows->get_Length(&count);
  for (int i = 0; i < count; ++i) {
    Com<IUIAutomationElement> element;
    if (FAILED(windows->GetElement(i, element.Put())) || !element) continue;
    if (!IsShellProcess(ProcessOf(element.operator->()))) continue;
    roots.push_back(std::move(element));
  }
  return roots;
}


std::wstring NameOf(IUIAutomationElement* element);
std::vector<Com<IUIAutomationElement>> CollectPinCommands(IUIAutomation* automation, int timeoutMs);

// The Win key is not reliable here (other input software can swallow it), so the Start button on the
// taskbar is clicked instead - it is a normal UI Automation button.
bool OpenStartMenu(IUIAutomation* automation) {
  for (auto& root : ShellUiRoots(automation)) {
    Com<IUIAutomationCondition> all;
    if (FAILED(automation->CreateTrueCondition(all.Put())) || !all) continue;
    Com<IUIAutomationElementArray> elements;
    if (FAILED(root->FindAll(TreeScope_Subtree, all.operator->(), elements.Put())) || !elements) {
      continue;
    }
    int count = 0;
    elements->get_Length(&count);
    for (int i = 0; i < count; ++i) {
      Com<IUIAutomationElement> element;
      if (FAILED(elements->GetElement(i, element.Put())) || !element) continue;
      CONTROLTYPEID type = 0;
      if (FAILED(element->get_CurrentControlType(&type)) || type != UIA_ButtonControlTypeId) continue;
      BSTR automationId = nullptr;
      bool isStart = false;
      if (SUCCEEDED(element->get_CurrentAutomationId(&automationId)) && automationId != nullptr) {
        isStart = wcscmp(automationId, L"Start") == 0;
        SysFreeString(automationId);
      }
      if (!isStart && NameOf(element.operator->()) != L"Start") continue;
      RECT bounds{};
      if (FAILED(element->get_CurrentBoundingRectangle(&bounds))) continue;
      if (bounds.right <= bounds.left) continue;
      ClickAt(POINT{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2}, false);
      return true;
    }
  }
  SendKey(VK_LWIN);   // last resort
  return false;
}

// Waits until a window owned by `processName` is on screen (the Start menu animates in).
bool WaitForShellWindow(IUIAutomation* automation, const wchar_t* processName, int timeoutMs) {
  const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
  while (GetTickCount64() < deadline) {
    for (auto& root : ShellUiRoots(automation)) {
      HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                   ProcessOf(root.operator->()));
      if (process == nullptr) continue;
      wchar_t path[MAX_PATH]{};
      DWORD size = MAX_PATH;
      bool match = false;
      if (QueryFullProcessImageNameW(process, 0, path, &size)) {
        const wchar_t* name = wcsrchr(path, L'\\');
        name = name != nullptr ? name + 1 : path;
        match = _wcsicmp(name, processName) == 0;
      }
      CloseHandle(process);
      if (match) return true;
    }
    Sleep(60);
  }
  return false;
}


// Every menu entry that offers to pin this app, ignoring "Unpin from taskbar" and the disabled
// "Pinned to taskbar" status line some builds show.
std::vector<Com<IUIAutomationElement>> CollectPinCommands(IUIAutomation* automation, int timeoutMs) {
  std::vector<Com<IUIAutomationElement>> found;
  const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
  while (GetTickCount64() < deadline && found.empty()) {
    Com<IUIAutomationElement> root;
    if (SUCCEEDED(automation->GetRootElement(root.Put())) && root) {
      Com<IUIAutomationCondition> all;
      if (SUCCEEDED(automation->CreateTrueCondition(all.Put())) && all) {
        Com<IUIAutomationElementArray> elements;
        if (SUCCEEDED(root->FindAll(TreeScope_Subtree, all.operator->(), elements.Put())) &&
            elements) {
          int count = 0;
          elements->get_Length(&count);
          for (int i = 0; i < count; ++i) {
            Com<IUIAutomationElement> element;
            if (FAILED(elements->GetElement(i, element.Put())) || !element) continue;
            CONTROLTYPEID type = 0;
            if (FAILED(element->get_CurrentControlType(&type)) || type != UIA_MenuItemControlTypeId) {
              continue;
            }
            const std::wstring name = NameOf(element.operator->());
            if (name.empty() || name.size() > 60) continue;
            std::wstring lower;
            for (wchar_t ch : name) lower.push_back(static_cast<wchar_t>(towlower(ch)));
            if (lower.find(L"askbar") == std::wstring::npos) continue;
            if (lower.find(L"unpin") != std::wstring::npos) continue;
            if (lower.find(L"pinned") != std::wstring::npos) continue;
            if (lower.find(L"pin") == std::wstring::npos) continue;
            BOOL enabled = FALSE;
            element->get_CurrentIsEnabled(&enabled);
            if (!enabled) continue;
            found.push_back(std::move(element));
          }
        }
      }
    }
    if (found.empty()) Sleep(50);
  }
  return found;
}

std::wstring NameOf(IUIAutomationElement* element) {
  BSTR name = nullptr;
  if (element == nullptr || FAILED(element->get_CurrentName(&name)) || name == nullptr) return {};
  std::wstring result(name);
  SysFreeString(name);
  return result;
}

bool InvokeElement(IUIAutomation* automation, IUIAutomationElement* element) {
  if (element == nullptr) return false;
  // Preferred: the element's own Invoke pattern - no coordinates, no timing.
  Com<IUIAutomationInvokePattern> invoke;
  if (SUCCEEDED(element->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(invoke.Put()))) &&
      invoke) {
    if (SUCCEEDED(invoke->Invoke())) return true;
  }
  // Menus inside the Start menu are often plain clickable items: use their rectangle.
  RECT bounds{};
  if (FAILED(element->get_CurrentBoundingRectangle(&bounds))) return false;
  if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) return false;
  POINT centre{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
  ClickAt(centre, false);
  return true;
}

// Searches the desktop for a list item or button with that name. The control type matters: a plain
// text element with the same name (a desktop icon label, a log line in an editor) must not match.
Com<IUIAutomationElement> WaitForName(IUIAutomation* automation, const std::wstring& needle,
                                      int timeoutMs) {
  const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
  while (GetTickCount64() < deadline) {
    Com<IUIAutomationElement> root;
    if (SUCCEEDED(automation->GetRootElement(root.Put())) && root) {
      Com<IUIAutomationCondition> all;
      if (SUCCEEDED(automation->CreateTrueCondition(all.Put())) && all) {
        Com<IUIAutomationElementArray> elements;
        if (SUCCEEDED(root->FindAll(TreeScope_Subtree, all.operator->(), elements.Put())) &&
            elements) {
          int count = 0;
          elements->get_Length(&count);
          for (int i = 0; i < count; ++i) {
            Com<IUIAutomationElement> element;
            if (FAILED(elements->GetElement(i, element.Put())) || !element) continue;
            CONTROLTYPEID type = 0;
            if (FAILED(element->get_CurrentControlType(&type))) continue;
            if (type != UIA_ListItemControlTypeId && type != UIA_ButtonControlTypeId &&
                type != UIA_MenuItemControlTypeId && type != UIA_DataItemControlTypeId &&
                type != UIA_TextControlTypeId) {
              continue;
            }
            if (NameOf(element.operator->()) != needle) continue;
            BOOL enabled = FALSE;
            element->get_CurrentIsEnabled(&enabled);
            if (!enabled) continue;
            RECT bounds{};
            if (FAILED(element->get_CurrentBoundingRectangle(&bounds))) continue;
            if (bounds.right - bounds.left < 40) continue;   // desktop labels are narrower
            if (bounds.top > 1000) continue;                 // a taskbar button, not a search result
            return element;
          }
        }
      }
    }
    Sleep(60);
  }
  return {};
}

}  // namespace

bool PinThroughShell::PinFromStartMenu(const std::wstring& appName, std::wstring* detail,
                                     bool dryRun) {
  if (!dryRun && TaskbarPin::IsPinnedToTaskbar()) {
    if (detail) *detail = L"already pinned";
    return true;
  }
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  Com<IUIAutomation> automation;
  if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(automation.Put())))) {
    if (detail) *detail = L"UI Automation is unavailable";
    if (SUCCEEDED(com)) CoUninitialize();
    return false;
  }
  const ULONGLONG started = GetTickCount64();
  auto finish = [&](const wchar_t* text) {
    if (detail) *detail = text;
    SendKey(VK_ESCAPE);
    if (SUCCEEDED(com)) CoUninitialize();
    return false;
  };

  // 1) open the Start menu: the Win key first, its own button as the fallback, and only go on once
  //    a Start window is really on screen.
  SendKey(VK_LWIN);
  if (!WaitForShellWindow(automation.operator->(), L"StartMenuExperienceHost.exe", 1200)) {
    OpenStartMenu(automation.operator->());
    if (!WaitForShellWindow(automation.operator->(), L"StartMenuExperienceHost.exe", 1500)) {
      return finish(L"the Start menu did not open");
    }
  }
  Sleep(150);
  TypeText(appName);

  // 2) the result: any element named after the app that is not one of our own windows
  Com<IUIAutomationElement> item = WaitForName(automation.operator->(), appName, 2000);
  if (!item) return finish(L"the Start menu did not show the app");

  // 3) its context menu - the keyboard first (the result is already selected), then a right-click
  {
    INPUT keys[4]{};
    keys[0].type = INPUT_KEYBOARD;
    keys[0].ki.wVk = VK_SHIFT;
    keys[1].type = INPUT_KEYBOARD;
    keys[1].ki.wVk = VK_F10;
    keys[2].type = INPUT_KEYBOARD;
    keys[2].ki.wVk = VK_F10;
    keys[2].ki.dwFlags = KEYEVENTF_KEYUP;
    keys[3].type = INPUT_KEYBOARD;
    keys[3].ki.wVk = VK_SHIFT;
    keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, keys, sizeof(INPUT));
  }
  Sleep(350);
  std::vector<Com<IUIAutomationElement>> commands = CollectPinCommands(automation.operator->(), 900);
  if (commands.empty()) {
    RECT bounds{};
    if (SUCCEEDED(item->get_CurrentBoundingRectangle(&bounds)) && bounds.right > bounds.left) {
      ClickAt(POINT{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2}, true);
      commands = CollectPinCommands(automation.operator->(), 1400);
    }
  }
  if (commands.empty()) return finish(L"no pin command appeared in the menu");

  if (dryRun) {
    const std::wstring label = NameOf(commands.front().operator->());
    SendKey(VK_ESCAPE);
    if (SUCCEEDED(com)) CoUninitialize();
    if (detail) {
      *detail = L"ready to press \"" + label + L"\" after " +
                std::to_wstring(GetTickCount64() - started) + L" ms";
    }
    return false;
  }

  // 4) press it, then believe only the real pin
  for (auto& command : commands) {
    const std::wstring label = NameOf(command.operator->());
    InvokeElement(automation.operator->(), command.operator->());
    for (int attempt = 0; attempt < 12; ++attempt) {
      Sleep(80);
      if (TaskbarPin::IsPinnedToTaskbar()) {
        SendKey(VK_ESCAPE);
        if (SUCCEEDED(com)) CoUninitialize();
        if (detail) {
          *detail = L"pinned through \"" + label + L"\" in " +
                    std::to_wstring(GetTickCount64() - started) + L" ms";
        }
        return true;
      }
    }
    Sleep(150);
  }
  return finish(L"the pin command did not leave a pin behind");
}

bool PinThroughShell::PinFromTaskbarButton(bool unpin, std::wstring* detail) {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  Com<IUIAutomation> automation;
  if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(automation.Put())))) {
    if (detail) *detail = L"UI Automation is unavailable";
    if (SUCCEEDED(com)) CoUninitialize();
    return false;
  }

  // 1) our own taskbar button
  Com<IUIAutomationElement> root;
  if (FAILED(automation->GetRootElement(root.Put())) || !root) {
    if (SUCCEEDED(com)) CoUninitialize();
    return false;
  }
  Com<IUIAutomationElement> button;
  const ULONGLONG deadline = GetTickCount64() + 3000;
  while (GetTickCount64() < deadline && !button) {
    Com<IUIAutomationCondition> all;
    if (SUCCEEDED(automation->CreateTrueCondition(all.Put())) && all) {
      Com<IUIAutomationElementArray> elements;
      if (SUCCEEDED(root->FindAll(TreeScope_Subtree, all.operator->(), elements.Put())) &&
          elements) {
        int count = 0;
        elements->get_Length(&count);
        for (int i = 0; i < count; ++i) {
          Com<IUIAutomationElement> element;
          if (FAILED(elements->GetElement(i, element.Put())) || !element) continue;
          CONTROLTYPEID type = 0;
          if (FAILED(element->get_CurrentControlType(&type)) || type != UIA_ButtonControlTypeId) {
            continue;
          }
          const std::wstring name = NameOf(element.operator->());
          if (name.find(L"TaskTile") == std::wstring::npos) continue;
          RECT bounds{};
          if (FAILED(element->get_CurrentBoundingRectangle(&bounds))) continue;
          if (bounds.right <= bounds.left) continue;
          button = std::move(element);
          break;
        }
      }
    }
    if (!button) Sleep(150);
  }
  if (!button) {
    if (detail) *detail = L"the TaskTile taskbar button was not found";
    if (SUCCEEDED(com)) CoUninitialize();
    return false;
  }

  // 2) its context menu
  RECT bounds{};
  if (FAILED(button->get_CurrentBoundingRectangle(&bounds))) {
    if (SUCCEEDED(com)) CoUninitialize();
    return false;
  }
  ClickAt(POINT{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2}, true);
  Sleep(700);

  Com<IUIAutomationElement> command;
  const ULONGLONG menuDeadline = GetTickCount64() + 2500;
  while (GetTickCount64() < menuDeadline && !command) {
    Com<IUIAutomationCondition> all;
    if (SUCCEEDED(automation->CreateTrueCondition(all.Put())) && all) {
      Com<IUIAutomationElementArray> elements;
      if (SUCCEEDED(root->FindAll(TreeScope_Subtree, all.operator->(), elements.Put())) &&
          elements) {
        int count = 0;
        elements->get_Length(&count);
        for (int i = 0; i < count; ++i) {
          Com<IUIAutomationElement> element;
          if (FAILED(elements->GetElement(i, element.Put())) || !element) continue;
          CONTROLTYPEID type = 0;
          if (FAILED(element->get_CurrentControlType(&type)) || type != UIA_MenuItemControlTypeId) {
            continue;
          }
          std::wstring name = NameOf(element.operator->());
          if (name.empty() || name.size() > 60) continue;
          std::wstring lower;
          for (wchar_t ch : name) lower.push_back(static_cast<wchar_t>(towlower(ch)));
          if (lower.find(L"askbar") == std::wstring::npos) continue;
          const bool isUnpin = lower.find(L"unpin") != std::wstring::npos ||
                               lower.find(L"detach") != std::wstring::npos ||
                               lower.find(L"l\u00f6sen") != std::wstring::npos;
          if (isUnpin != unpin) continue;   // never take the command opposite to the request
          if (lower.find(L"pin") == std::wstring::npos &&
              lower.find(L"anheften") == std::wstring::npos) {
            continue;
          }
          command = std::move(element);
          break;
        }
      }
    }
    if (!command) Sleep(120);
  }

  bool invoked = false;
  if (command) {
    if (detail) *detail = L"invoked \"" + NameOf(command.operator->()) + L"\"";
    invoked = InvokeElement(automation.operator->(), command.operator->());
  }
  // close the menu if it is still up
  SendKey(VK_ESCAPE);

  if (!invoked) {
    if (detail && detail->empty()) *detail = L"the pin command was not in the button's menu";
    if (SUCCEEDED(com)) CoUninitialize();
    return false;
  }
  for (int attempt = 0; attempt < 10; ++attempt) {
    Sleep(150);
    const bool pinned = TaskbarPin::IsPinnedToTaskbar();
    if (pinned != unpin) {   // the requested state is now in place
      if (detail) *detail = unpin ? L"unpinned" : L"pinned";
      if (SUCCEEDED(com)) CoUninitialize();
      return true;
    }
  }
  if (SUCCEEDED(com)) CoUninitialize();
  return false;
}

}  // namespace tt
