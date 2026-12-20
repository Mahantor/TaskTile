// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// The vertical application menu.
#pragma once

#include "core/Settings.h"
#include "platform/DropTarget.h"
#include "platform/IconStore.h"
#include "platform/TaskbarMonitor.h"
#include "ui/Gfx.h"

#include <windows.h>

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace tt {

struct LauncherItem {
  std::wstring id;
  std::wstring name;
  std::wstring iconPath;
  int iconIndex = 0;
  bool broken = false;
};

class LauncherWindow {
 public:
  struct Callbacks {
    std::function<void(size_t index)> onActivate;
    // A row was dragged to another position: move `from` to `to`.
    std::function<void(size_t from, size_t to)> onReorder;
    std::function<void(size_t index, POINT screenPoint)> onItemContextMenu;
    std::function<void(POINT screenPoint)> onEmptyContextMenu;
    std::function<void(std::vector<std::wstring>)> onDrop;
    // The pager moved to another screen. The list for that screen has to be handed back through
    // SetItems; the window keeps showing what it has until then.
    std::function<void(int page)> onPageChanged;
    std::function<void()> onClosed;  // window is hidden, animation finished
    std::function<void()> onLayoutNeeded;
  };

  ~LauncherWindow();
  bool Create(HINSTANCE instance, Callbacks callbacks);
  void Destroy();

  HWND Hwnd() const { return hwnd_; }
  bool IsOpen() const { return open_; }
  bool IsVisible() const;
  // Raw presses never reach a layered window when the pixels there are transparent, so the hook
  // forwards them: a press inside the header band belongs to the nearest bead.
  bool HandlePagerPress(POINT screen);
  // Walks through the real sequence: stand on an empty screen, press a bead, then re-deliver the
  // same physical press after the panel grew.
  bool DebugPageGrow(int targetPage);
  // Reports where the panel and the bead strip sit, so a placement change can be verified.
  std::wstring DebugPagerPlacement() const;
  // After a bead switches pages the panel resizes, so the very same physical press is re-delivered
  // with coordinates that now sit on a row: it must not press that row.
  ULONGLONG swallowPressUntil_ = 0;
  size_t ItemCount() const { return items_.size(); }

  void SetIconStore(IconStore* store) { icons_ = store; }
  // The window that must keep the foreground while the panel is open: the invisible taskbar host.
  // Keeping the shell's foreground on that one window makes every taskbar click on it behave the
  // same way, instead of the shell trying to minimise whichever popup happens to be in front.
  void SetFocusAnchor(HWND window) { focusAnchor_ = window; }
  // Diagnostics sink; the panel itself does not own a log file.
  void SetLogger(std::function<void(const std::wstring&)> logger) { logger_ = std::move(logger); }
  // True while a mouse button is held somewhere on the desktop. A drag from Explorer that is on
  // its way to the shutter must not make the panel roll itself up on a foreground change.
  void SetPointerHeld(bool held) { pointerHeld_ = held; }
  // True while the click in flight went down on our own taskbar button. The release of that same
  // click must not count as an outside click: the panel opens on the press, and the release that
  // follows is what used to close it again a few milliseconds later.
  void SetGestureOnOwnButton(bool on) { gestureOnOwnButton_ = on; }
  bool IsGestureOnOwnButton() const { return gestureOnOwnButton_; }
  // Show the panel without taking the foreground: used when it unrolls under a drag that is
  // already in flight, where pulling the foreground away would end the drag.
  void SetPassiveOpen(bool passive) { passiveOpen_ = passive; }
  // Preview mode keeps the panel open while the settings window is in front, so size and typography
  // changes can be watched on the real shutter instead of a stand-in drawing.
  // True while the panel is parked in the bottom-right corner for the settings preview.
  bool IsCornerAnchored() const { return cornerAnchor_; }
  void SetPreviewMode(bool preview) {
    if (logger_ && previewMode_ != preview) {
      logger_(std::wstring(L"Preview: mode ") + (preview ? L"on" : L"off"));
    }
    previewMode_ = preview;
    if (!preview) cornerAnchor_ = false;
  }
  // Re-measures and re-places the panel right now, keeping the edge that touches the taskbar.
  void RelayoutNow();
  // Extracts every icon once while the panel is closed: the shell call costs tens of milliseconds
  // per item, and paying it on the first frame is what makes the shutter feel heavy.
  void WarmIcons();
  // True when the OLE drop target registered, i.e. a drag from Explorer reaches the panel.
  bool AcceptsDrops() const { return dropTarget_ != nullptr; }
  void InvalidateIcons() {
    iconBitmaps_.clear();
    Repaint();
  }
  void SetStyle(const Settings& settings, UINT dpi);
  // Loads the fonts and lays out the list once, so the first click does not pay for it.
  void WarmUp(const Settings& settings, UINT dpi);
  void SetItems(std::vector<LauncherItem> items);
  void ShowPanel(const TaskbarMonitor& monitor, bool animate);
  // The live settings preview: bottom-right of the work area, out of the way of the taskbar icon.
  void ShowPreviewAtCorner(const TaskbarMonitor& monitor, bool animate);
  // Shutter mode: the panel unrolls from the taskbar, centred on the clicked pinned icon.
  void ShowAtTaskbarPoint(POINT screenPoint, const TaskbarMonitor& monitor, bool animate);
  void Close(bool animate);
  void Repaint();
  // Pages: the list is cut into fixed screens, and the pager above the panel switches between them.
  int PageCount() const;
  // Sends a real click on page slot N of the indicator, so the hit-test path is exercised.
  bool DebugClickPage(int page);
  // Switches to screen `page` (1-based) and freezes the switch at `holdMs` of its travel, so a
  // screenshot can catch the animation halfway. Pass -1 to let the switch run and settle.
  bool DebugPageGoto(int page, int holdMs);
  // Sends real wheel notches to the panel; screens must not change, only the row scroll.
  bool DebugWheel(int notches);
  // One wheel notch while a row is held: walks it a row and returns true. False means nothing was
  // dragged, so the caller keeps its normal scrolling behaviour.
  bool HandleDragWheel(int delta);
  // Presses a row, lifts it, walks it with the wheel and drops it: returns the order that came out.
  // Proves the wheel path drives the same drag state a real mouse does.
  // release=false leaves the row in the air, so the lifted look can be captured mid-drag.
  std::wstring DebugWheelDrag(int row, int notches, bool release = true,
                              bool moveFirst = true);
  // Clicks near the middle of page slot N, offset by (dx, dy), to prove a near miss still lands.
  bool DebugClickPageOffset(int page, int dx, int dy);
  // Presses slot `from`, pulls it to slot `to` and lets go: the real mouse path, for tests.
  bool DebugBeadDrag(int from, int to);
  // Posts a press+release on one command-bar cell; returns false for a bad index.
  // Spins the refresh glyph once as the visible answer to a command-bar refresh.
  void PulseRefresh();
  bool DebugPostActionClick(int cell);
  // Test hook: press the "+" cell (if asked) and pick one row of the add sheet, synchronously.
  bool DebugAddSheetPick(int item, bool openFirst);
  // One line about the indicator: style, page count, page, and the strip it occupies.
  std::wstring DebugPagerReport() const;
  int Page() const { return page_; }
  // Moves to `page` (clamped). Returns true when the page really changed.
  bool GoToPage(int page);
  // Does the actual drawing; Repaint() only schedules it.
  void PaintNow();

  // Called by the low-level input hooks while the panel is open. Public because the hook
  // procedures are plain callbacks.
  bool IsScreenPointOverWindow(POINT screenPoint) const;
  bool IsScreenPointOverOwnProcess(POINT screenPoint) const;
  void RequestOutsideClose();
  // Answers "is this screen point on our taskbar icon?". The outside-click hook uses it so that a
  // right-click on the icon opens the menu instead of closing the shutter.
  std::function<bool(POINT)> isOwnButtonPoint;
  // While one of our popup menus is up, an outside click belongs to the menu, not to the shutter.
  void SuspendOutsideClose(bool suspend) { menuOpen_ = suspend; }
  // Our own menu, drawn inside the panel. A native TrackPopupMenu needs the foreground and refuses
  // to stay up for a WS_EX_NOACTIVATE window, which is what made "Settings" do nothing.
  // 0 Add, 1 Refresh, 2 Settings, 3 Exit - the strip above the list.
  std::function<void(int index)> onActionChoice;
  // The sheet that opens from the "+" cell: 0 = a new bead (screen), 1 = a folder, 2 = an
  // application, shortcut or file. Icon-only rows, the width of the + button.
  std::function<void(int choice)> onAddChoice;
  // A right-click arms a row with a trash glyph; pressing that glyph asks for the row to go.
  std::function<void(size_t index)> onRemoveItem;
  // The card was dragged to the other end of the shutter.
  std::function<void(bool atBottom)> onActionsMoved;
  bool IsMenuOpen() const { return menuOpen_; }
  // Records whether a SetForegroundWindow attempt was accepted: a refusal is what makes the
  // taskbar button flash.
  void LogForeground(const wchar_t* where, BOOL ok);
  void RequestEscapeClose();
  // Tick of the last close that was triggered by a click outside the panel. The caller uses it
  // to ignore the launch request that the very same click produces further down the pipeline.
  ULONGLONG LastOutsideCloseTick() const { return lastOutsideCloseTick_; }

 private:
  enum class Phase { Hidden, Opening, Open, Closing };

  struct Metrics {
    int padding = 0;       // shadow margin inside the window
    int panelLeft = 0, panelTop = 0, panelRight = 0, panelBottom = 0;
    int rowHeight = 0;
    int iconSize = 0;
    int verticalPad = 0;
    int actionsHeight = 0;   // the 2x2 command card
    int actionsTop = 0;      // absolute client y of that card
    int contentRight = 0;    // right edge of the rows: the bar and its halo get their own gutter
    int listTop = 0;         // absolute client y where the rows start
    int listBottom = 0;      // absolute client y where the rows end
    int rowsTop = 0;         // absolute client y of the first application row
    int rowsBottom = 0;      // absolute client y where the visible rows end
    int contentHeight = 0;
    int scrollMax = 0;
    // Pages: the strip above the panel, and the slice of the list shown on this page.
    int pagerLeft = 0, pagerTop = 0, pagerRight = 0, pagerBottom = 0;
    RECT pagerBand{0, 0, 0, 0};  // generous press area for the strip, above or below the panel
    int page = 0;
    int pageCount = 1;
    int rowsPerPage = 0;
    bool pagerVisible = false;
    float scale = 1.0f;
  };

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
  Metrics ComputeMetrics() const;
  SIZE PanelSize() const;
  // The action strip: index of the command under a client point, and where it is drawn.
  int ActionAt(POINT client) const;
 public:
  void ApplyActionsPlacement(const std::wstring& placement);
  // Beads above the shutter, or tucked under the four command buttons at its foot.
  void ApplyPagerPlacement(bool atBottom);
  // "Add,Refresh,Exit,Settings" -> bar order.
  void ApplyActionOrder(const std::wstring& order);
  // Replays the opening animation (settings: "see this style").
  void PreviewOpenAnimation();
  void StartThumbBend(int direction);
  void AdvanceThumbBend();
 private:
  RECT ActionsCardRect(const Metrics& metrics) const;
  // The four command buttons, in reading order (cell 0 = top-left). One place computes them, so
  // drawing and hit-testing can never disagree.
  void ActionButtons(const Metrics& metrics, RECT out[4]) const;
  // The add sheet: a popup the width of the "+" cell that opens away from the command bar, with
  // three icon-only rows (bead, folder, application/shortcut/file).
  RECT AddSheetRect(const Metrics& metrics) const;
  void AddSheetRows(const Metrics& metrics, RECT out[3]) const;
  int AddSheetItemAt(POINT client) const;
  void OpenAddSheet();
  void CloseAddSheet(bool repaint);
  void PaintAddSheet(ID2D1RenderTarget* rt, const Metrics& metrics);
  // Where the panel goes for a given anchor point, size and taskbar geometry. Shared by the open
  // path and by re-measuring, so a width change can never move the panel off its icon.
  RECT PanelRectAt(POINT screenPoint, int width, int height) const;
  // Re-measures the panel and grows or shrinks it in place, keeping the edge that touches the
  // taskbar where it is. Used when the item list changes while the shutter is open.
  void ResizeToContent();
  void PlaceWindow(const RECT& panelRect);
  int RowAt(POINT client) const;
  // Where the delete glyph of an armed row sits (client coordinates, current scroll applied).
  RECT RemoveButtonRect(const Metrics& metrics, int index) const;
  void DisarmRow();
  void EnsureSurface();
  void Paint();
  void PaintRow(const Metrics& metrics, const LauncherItem& item, int index, int top, bool hovered);
  ID2D1Bitmap* IconFor(const LauncherItem& item, int sizePx);
  void StartAnimation(bool opening);
  void AnimationTick();
  void HideImmediately();
  void InstallForegroundWatch();
  void RemoveForegroundWatch();
  void InstallInputWatch();
  void RemoveInputWatch();
  void ClampScroll();
  void UpdateHoverFromCursor();
  void AcceptDroppedPaths(std::vector<std::wstring> paths);
  // True when the OLE drop target registered, i.e. a drag from Explorer reaches the panel.

  HWND hwnd_ = nullptr;
  HWND focusAnchor_ = nullptr;
  HINSTANCE instance_ = nullptr;
  Callbacks callbacks_;
  DropTarget* dropTarget_ = nullptr;
  std::function<void(const std::wstring&)> logger_;
  LayerSurface surface_;
  IconStore* icons_ = nullptr;
  std::unordered_map<std::wstring, ComPtr<ID2D1Bitmap>> iconBitmaps_;

  Settings settings_{};
  UINT dpi_ = 96;
  std::vector<LauncherItem> items_;
  POINT panelOrigin_{0, 0};  // window top-left on screen
  int panelWidth_ = 0;
  int panelHeight_ = 0;
  // The band the bead strip adds above (or inside) the panel. It is not part of PanelSize, so the
  // resize path has to remember it: with one screen there is no strip and the window comes down.
  int pagerExtra_ = 0;
  int scroll_ = 0;
  int hoverIndex_ = -1;
  int selectedIndex_ = 0;
  int page_ = 0;
  // Screen switch: the screen being left slides out while the new one glides in from the side its
  // bead sits on, and the lit bead travels across the strip to meet it. One clock drives all three
  // so they cannot fall out of step. Short and eased, because the shutter has to feel instant.
  bool pageSlideOn_ = false;
  int pageSlideDir_ = 1;      // +1 = to a later screen (content travels left), -1 = earlier
  ULONGLONG pageSlideStarted_ = 0;
  int pageSlideFrom_ = 0;     // bead the mark left
  int pageSlideTo_ = 0;       // bead it glides to
  std::vector<LauncherItem> pageSlideOld_;  // the screen being left, kept to paint it on its way out
  int pageSlideOldScroll_ = 0;
  int pageSlideHoldMs_ = -1;  // test hook: freeze the switch at this many ms (-1 = run it)
  struct SwitchFrame {
    bool on = false;
    int dir = 1;
    float eased = 0.0f;    // 0..1 along the travel, cubic ease-out
    float arc = 0.0f;      // 0..1..0 halfway bulge for the travelling bead
    float travel = 0.0f;   // full slide distance in pixels
    float alphaIn = 1.0f;
    float alphaOut = 0.0f;
  };
  int PageSlideMs() const;
  SwitchFrame PageSwitch() const;
  void AdvancePageSlide();
  // Opening the shutter lands on the last screen, or on the first one when the settings ask for it.
  void ApplyOpenPage();
  bool pagerHover_ = false;
  int pagerHoverIndex_ = -1;
  // Bead drag: grab a bead and pull it sideways and the screens change places. The bead under the
  // pointer is the lit one while the drag lasts, so the indicator shows where it would land.
  int beadDragFrom_ = -1;   // slot the press took hold of (-1 = no bead drag)
  int beadDragTo_ = -1;     // slot under the pointer right now
  int beadDragStartX_ = 0;  // press point, so a shaky hand still counts as a click
  bool beadDragMoved_ = false;
  // Arms the drag on slot `slot` at client x `x` and takes the pointer so moves keep coming even
  // when they leave the strip.
  void ArmBeadDrag(int slot, int x);
  // Pointer moved to client x: picks the slot it is over and repaints when that changed.
  void UpdateBeadDrag(int x);
  // Ends the drag: drops the screen on the slot under the pointer, or switches pages if the bead
  // never left its slot.
  void FinishBeadDrag(bool cancel = false);
  // Right-click arms one row; it then shows a glass minus button. -1 = nothing armed.
  int armedIndex_ = -1;
  int minusPressedIndex_ = -1;   // the minus went down on this row, waiting for the release
  bool minusHover_ = false;
  bool open_ = false;
  bool dragging_ = false;
  bool pointerHeld_ = false;
  bool gestureOnOwnButton_ = false;
  bool passiveOpen_ = false;
  bool menuOpen_ = false;
  int actionHover_ = -1;
  // The add sheet that opens from the + cell: its hovered and pressed rows.
  bool addSheetOpen_ = false;
  int addSheetHover_ = -1;
  int addSheetPressed_ = -1;
  // The scroll thumb flexes when it is pushed against either end of the list.
  float thumbBend_ = 0.0f;   // 0 = straight, 1 = fully bowed
  int thumbBendDir_ = 1;     // +1 = bowing out to the right (bottom end), -1 = left (top end)
  ULONGLONG thumbBendStarted_ = 0;
  bool thumbBendOn_ = false;
  int cardDragAction_ = -1;
  int cardDragCell_ = -1;   // press on the card, still undecided between click and move
  POINT cardDragStart_{};
  bool cardDragMoved_ = false;
  // The card sits at the bottom by default; dragging it to the other end flips this and is saved.
  bool actionsAtBottom_ = true;
  bool pagerAtBottom_ = false;
  // The four commands in bar order (indices into kActions); draggable, saved in the settings.
  int actionOrder_[4] = {0, 1, 3, 2};

 public:
  std::function<void(const int order[4])> onActionsReordered;
  // A bead was carried to another slot: the screen at `from` now lives at `to`.
  std::function<void(int from, int to)> onPageReorder;
  // Live preview while a bead is carried: show the screen that would sit on the current page if
  // `from` were dropped on `to` (from == to restores the real list).
  std::function<void(int from, int to)> onPagePreview;

 private:
  bool previewMode_ = false;
  // Preview placement: pinned to the bottom-right corner and kept there while the size changes.
  bool cornerAnchor_ = false;
  RECT cornerWork_{};
  // Work area of the monitor this panel opens into, set by every show path before PanelSize() so a
  // height that no longer fits is cut down instead of being placed off the top of the screen.
  RECT screenWork_{};
  RECT CornerRect() const;
  bool repaintPosted_ = false;
  // Drag-to-reorder state: the row picked up, where it would land, and the press point.
  int dragFrom_ = -1;
  // Rows slide out of the way while a row is dragged. The shift is derived from how far the pointer
  // has travelled in rows, so it moves with the drag itself: no timer, no stutter, nothing to keep
  // in step with the mouse.
  int dragPointerY_ = 0;
  int dragOriginY_ = 0;
  bool dragMoved_ = false;
  int dragTo_ = -1;
  bool dragPending_ = false;
  // Rows the wheel has walked the held row since the pointer lifted it: one notch, one row.
  int dragScrollOrigin_ = 0;   // scroll when the row was taken: the wheel scrolls, not the row
  int dragGrabOffsetY_ = 0;    // where inside the row the hand took it
  // Where the held row sits right now, in rows from where it was picked up (pointer plus wheel).
  float DragProgressRows() const;
  // Last paint geometry logged for the drag, so the log carries one line per visible step.
  int dragPaintLogKey_ = -2147483647;
  // The same physical notch can arrive twice (raw input and the window message). Remember the last
  // one so a single turn of the wheel never moves a row two slots.
  ULONGLONG lastDragWheelTick_ = 0;
  int lastDragWheelDelta_ = 0;
  POINT dragStart_{};
  // The icon the panel was unrolled from, and the taskbar geometry captured at that moment.
  POINT anchorPoint_{};
  RECT anchorWork_{};
  RECT anchorBar_{};
  BarEdge anchorEdge_ = BarEdge::Bottom;
  bool anchorValid_ = false;
  bool trackingLeave_ = false;
  bool unroll_ = false;  // shutter: reveal from the taskbar edge instead of fade+scale
  HWINEVENTHOOK foregroundHook_ = nullptr;
  HHOOK mouseHook_ = nullptr;
  HHOOK keyboardHook_ = nullptr;
  ULONGLONG lastOutsideCloseTick_ = 0;

  Phase phase_ = Phase::Hidden;
  ULONGLONG refreshSpinStart_ = 0;   // 0 = the refresh glyph is at rest
  ULONGLONG animationStart_ = 0;
  ULONGLONG animationShownStart_ = 0;
  float animationProgress_ = 1.0f;
  bool animationEnabled_ = true;
  int animationDuration_ = 160;
  bool closeAfter_ = true;
  bool closeOnOutsideClick_ = true;
  bool closeOnEscape_ = true;
  UINT_PTR timerId_ = 2;
};

}  // namespace tt
