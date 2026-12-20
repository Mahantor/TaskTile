// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Custom-drawn settings window: nav rail with glyphs, airy rows, live values.
#pragma once

#include "core/Settings.h"
#include "platform/IconStore.h"
#include "ui/Gfx.h"
#include "ui/Glyphs.h"

#include <windows.h>

#include <functional>
#include <unordered_map>
#include <string>
#include <vector>

namespace tt {

class SettingsWindow {
 public:
  struct Callbacks {
    std::function<void(const Settings&)> onSettingsChanged;  // live apply + persist
    std::function<void(const Settings&)> onSettingsPreview;  // live apply without saving
    std::function<void()> onOpenDataFolder;
    std::function<void()> onResetDefaults;
    std::function<void()> onReposition;
    std::function<void()> onExit;
    std::function<void()> onClearIconCache;
    std::function<std::wstring()> onStatsText;  // About page, refreshed on a 1s timer
    std::function<void()> onClosed;            // the window was hidden or dismissed
    std::function<void()> onActivated;         // the window came back to the foreground
    // Applications page.
    std::function<std::vector<std::wstring>()> onAppNames;
    std::function<void(int page)> onAddApplications;
    // index -> the screen it should move to (0-based). Sent when the screen badge is clicked.
    std::function<void(int index, int page)> onSetEntryPage;
    // How many screens exist right now; the badge cycle and the "new items" row need it.
    std::function<int()> onScreenCount;
    std::function<void(int index, int delta)> onMoveApplication;
    std::function<void(int index)> onRemoveApplication;
    std::function<void()> onReloadApps;
    // Files dropped on the settings window. |page| is the screen picked by the "Add to screen" row,
    // or -1 when the drop should follow whatever screen the shutter is showing.
    std::function<void(std::vector<std::wstring>, int page)> onDroppedFiles;
    std::function<void(int from, int to)> onReorderApps;
    // Pins the app to the taskbar; returns the outcome text for the dialog.
    std::function<bool(std::wstring* detail)> onPin;
    // Asks the user for a font file with the shell dialog, copies it into the data folder, registers
    // it and returns the family name to select. Empty means the dialog was cancelled.
    std::function<std::wstring()> onPickCustomFont;
    // The font files in <data>/Fonts, as family names; |first| is the family, |second| the file name.
    std::function<std::vector<std::pair<std::wstring, std::wstring>>()> onListFonts;
    // Removes one of those files (and its family) from disk and from the interface.
    std::function<void(const std::wstring& family)> onRemoveFont;
    // One row of the Applications list.
    struct ManageEntry {
      std::wstring name;
      std::wstring iconPath;
      int iconIndex = 0;
      int page = 0;   // the screen the entry lives on
    };
    std::function<std::vector<ManageEntry>()> onManageList;
    // Plays the shutter's opening animation again, so a style can be seen before it is accepted.
    std::function<void()> onPreviewAnimation;
    // Applications page: asks for folders and adds them as entries (they open in Explorer).
    std::function<void(int page)> onAddFolders;
    // Applications page: the "Add screen" button and the minus beside a screen row. Only the
    // entries travel here; the screen count itself lives in the draft settings.
    std::function<void()> onAddScreen;
    std::function<void(int screen)> onRemoveScreen;
    // Applications page: a screen row dragged onto another slot (both are 0-based screen numbers).
    std::function<void(int from, int to)> onReorderScreens;
  };

  ~SettingsWindow();
  bool Create(HINSTANCE instance);
  void Destroy();
  void SetCallbacks(Callbacks callbacks) { callbacks_ = std::move(callbacks); }
  void SetIconStore(IconStore* store) { icons_ = store; }
  void SetLogger(std::function<void(const std::wstring&)> logger) { logger_ = std::move(logger); }

  void Show(const Settings& settings);
  void Hide();
  // Paints again from the current settings; used when a font change invalidates cached formats.
  void Repaint();
  bool IsVisible() const;
  HWND Hwnd() const { return hwnd_; }
  // Re-reads the application list (after an add, move or removal).
  void ReloadApps();
  // Reflect changes made elsewhere (e.g. accent changes while the page is open).
  void SyncFromSettings(const Settings& settings);

 private:
  enum class Kind {
    Toggle, Stepper, Cycle, Slider, Button, Info, Section, AppList, CommandBar, Segment, Picker,
    Palette,   // an inline colours grid, shown under the row that switched to Custom
    FontList,  // the font files the user added: a card each, click to apply, minus to delete
    PagerCard,  // the pager picker: a grid of live page-indicator previews
    ScreenList, // Applications: a row per screen, to pick one and to add or remove screens
  };

  struct Control {
    Kind kind = Kind::Info;
    Glyph glyph = Glyph::None;
    std::wstring label;
    std::wstring hint;
    RECT card{};  // full-width card (background, and hit area for toggles/buttons)
    RECT rect{};  // interactive box for compact controls
    RECT labelBox{};  // text area, kept clear of the control
    double value = 0.0;
    double minValue = 0.0;
    double maxValue = 1.0;
    // 0 = continuous. A slider that inherited 1.0 snapped every fraction to 0 or 1, which made
    // the 0..1 rows (glow, transparency) jump between 0% and 100% only.
    double step = 0.0;
    std::vector<std::wstring> options;
    // Segment: one pill per option, all of them visible, so a choice is a click, not a cycle.
    std::vector<RECT> optionRects;
    // Picker: the value is shown in a box; clicking it opens a flyout list of every option.
    std::vector<std::wstring> optionGlyphs;
    // AppList only: one icon path (and its icon index) per entry.
    std::vector<std::wstring> paths;
    std::vector<int> iconIndexes;
    // AppList rows: which screen each entry sits on, drawn as a small badge before the cross.
    std::vector<int> pages;
    // AppList: the list shows one screen at a time, so row r is entry rowToEntry[r] of the full list.
    std::vector<int> rowToEntry;
    int dragFrom = -1;   // row being dragged
    int dragTo = -1;     // where it would land
    RECT list{};         // the rows area
    int rowHeight = 0;
    std::function<void(double)> onSet;
    // Colour controls only: the spectrum strip reports an arbitrary colour, not a chip index.
    std::function<void(unsigned)> onColorPicked;
    // Index of an entry that is an action ("Custom font...") rather than a value: it fires even
    // when it is already the value shown. -1 when the control has no such entry.
    int actionIndex = -1;
    // Font rows: a small + button sits right of the dropdown, and the added fonts are cards below.
    bool hasAddButton = false;
    int groupId = 0;   // links a font dropdown to the card list under it
    unsigned colourValue = 0;   // the colour a colour row holds, even when it is not in the grid
    RECT addRect{};
    std::vector<RECT> minusRects;
    // How many lines the label and the hint need at the current text scale (set by Layout).
    int labelLines = 1;
    int hintLines = 1;
    std::function<void()> onPress;
  };

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

  void BuildPage(int page);
  void Layout();
  void Paint();
  void PaintInto(HDC dc);
  void ApplyThemeToWindow();
  void Commit();
  void PreviewDraft();
 public:
  // For the --settings-launcher switch and for tests: open a page without clicking the rail.
  void SetPage(int page);
 private:
  int HitTest(POINT pt) const;
  void HandleControlActivate(int index, bool increment);
  void HandleSliderDrag(int index, POINT pt);
  std::wstring PageStats() const;
  int manageIndex_ = 0;  // selection on the Applications page
  int addToPage_ = 0;    // which screen the two "Add…" buttons put new entries on
  // The little screen badge on an Applications row: shared by the painter and the hit test.
  RECT EntryPageBadgeRect(const Control& control, int row) const;
  int ScreenRowAt(POINT client, int* controlIndex) const;
  // AppList shows one screen, so a row addresses its entry through rowToEntry.
  int EntryIndexAt(const Control& control, int row) const;
  int hoverListRow_ = -1;  // row under the pointer in the Applications list
  int hoverScreenRow_ = -1;        // screen row under the pointer
  bool hoverScreenMinus_ = false;  // and the pointer is over its minus button
  bool hoverScreenPlus_ = false;   // and the pointer is over the + on the caption line
  // Screen rows being dragged to a new slot: the row in hand follows the pointer, the rows it
  // passes step aside one slot with an ease (screenShift_, driven by kChipTimerId).
  int screenDrag_ = -1;
  int screenDragTarget_ = -1;
  bool screenDragPending_ = false;
  bool screenDragActive_ = false;  // the pointer travelled far enough to count as a drag
  POINT screenDragStart_{0, 0};
  int screenDragDelta_ = 0;
  std::vector<float> screenShift_;
  std::vector<float> screenShiftGoal_;
  // App list rows stepping aside for the row in hand, in slots, eased like the screen rows.
  std::vector<float> appShift_;
  std::vector<float> appShiftGoal_;
  bool hoverBadge_ = false;  // pointer is over the screen badge of that row
  // The command-bar order row: four chips that can be dragged onto each other.
  // The open picker (control index) and its flyout geometry.
  int fontRowSeq_ = 0;   // one per font row, so a dropdown can update only its own card list
  int openPicker_ = -1;
  // The style grid decides hover from the real cursor, which a synthetic WM_MOUSEMOVE cannot move.
  // --test-hover-card parks the pointer here instead so the hover state can be snapshotted.
  bool debugPointer_ = false;
  POINT debugPointerAt_{};   // debug: tracks Push/Pop balance so a leaked clip can be spotted
  // The click that opens a flyout ends with a button-up on the row, which sits above the flyout box:
  // without this flag that up closed the list in the same click and the row looked dead.
  bool pickerJustOpened_ = false;
  int pickerScroll_ = 0;
  RECT pickerBox_{};
  RECT pickerStrip_{};   // the hue spectrum inside the open palette
  RECT paletteStrip_{};  // the hue spectrum inside an inline palette row
  int pickerHover_ = -1;
  // Grouped sections: a section control opens a container, the rows after it live flat inside it.
  struct GroupRect {
    RECT rect{};
    std::wstring title;
    RECT header{};
    int firstRow = -1;
    int lastRow = -1;
  };
  std::vector<GroupRect> groups_;
  std::vector<int> rowGroup_;   // per control: index into groups_, or -1
  int paletteHover_ = -1;   // hovered chip of an inline palette, -1 when none
  int pendingPicker_ = -1;          // a selection waiting for the deferred commit
  float textScale_ = 1.0f;
  int textWeight_ = 500;
  double pendingPickerValue_ = 0.0;
  bool HandlePickerMouse(UINT message, LPARAM lParam);
public:
  // The settings window's own type: a user scale and weight over the design values.
  IDWriteTextFormat* TextFormat(float pixels, int weight, int align = 0) const;
  IDWriteTextFormat* LabelFormat(float pixels, int weight) const;
  void SetTypography(double textScale, int textWeight);
  // Steps every picker through its options, the way clicking them does.
  void DebugCyclePickers(int rounds);
  // Sends a real click at the + button of the first font row, so the hit-test path is exercised.
  void DebugClickAddButton();
  // Sends a real click at the pager card with this index, so the hit-test path is exercised.
  bool DebugPickPager(int index);
  // Clicks the two screen rows on the Screen page: the slider at the spot for `pages` and the
  // reopen toggle when it does not already hold `keepLast`. Returns what the draft ended up as.
  std::wstring DebugScreenRows(int pages, bool keepLast);
  // Opens the "Add to screen" dropdown the way a click does, then picks `option` from its list.
  std::wstring DebugClickButton(const wchar_t* wanted);
  std::wstring DebugClearCacheLabel() const;
  std::wstring DebugAddToScreen(int option);
  // Renders this window's frame into a PNG and reports the path; see --snapshot.
  std::wstring DebugSnapshot(const std::wstring& path);
  // Parks the pointer over one style-grid card so the hover highlight can be snapshotted.
  std::wstring DebugHoverPagerCard(int card);
  // Scrolls the page so the style grid can be snapshotted without touching the wheel.
  std::wstring DebugScrollTo(int pixels);
  // Logs every control on the open page with its box, value and options; used to audit a page.
  std::wstring DebugDumpPage();
  // Clicks a client point through the real mouse handlers, then settles the frame; --test-click=X,Y.
  std::wstring DebugClick(int x, int y);
  // Presses, moves in steps and releases: exercises the custom list/chip drags; --test-drag=x1,y1,x2,y2.
  std::wstring DebugDrag(int x1, int y1, int x2, int y2);
  // Same gesture, but the capture is yanked away mid-drag: the row must not be reordered or
  // removed by whatever click comes next.
  std::wstring DebugDragCancel(int x1, int y1, int x2, int y2);
  // Rolls the wheel over a client point; --test-wheel=x,y,notches (negative scrolls down).
  std::wstring DebugWheel(int x, int y, int notches);
  // Clicks the bead-placement toggle and reports what the draft and the live settings say.
  std::wstring DebugPlacementToggle();
  // Clicks the screen badge of one Applications row and reports the page before and after.
  std::wstring DebugClickEntryBadge(int row);
  // Applications page: clicks the screen rows the way the pointer would (add / sel:N / rem:N).
  std::wstring DebugScreenOp(const std::wstring& op);
  // Applications list: drags row `from` onto slot `to` with real mouse messages.
  std::wstring DebugAppDrag(int from, int to, bool hold = false);
  void DebugSwapChips(int a, int b);
  void SetChipAnimationMs(int ms) { chipAnimMs_ = ms; }
  // "from->to" for each chip slot, so a test run can prove the two rects really differ.
  std::wstring DebugChipReport() const;
  // ---- the wheel picker that colour rows open ----------------------------------------------
  void cpInit(unsigned rgb);
  void cpLayout(int right, int top);
  // Opens the colour wheel for a Picker row: scrolls the page if needed so the sheet sits under
  // the row instead of on top of it, then lays it out.
  void OpenColourPicker(int index);
  // Keeps the accent-driven colour rows (and the bar colour) in step while a colour is dragged.
  void SyncAccentRows(unsigned accent);
  void ReportBeadColour();
  void SyncBeadRow(unsigned rgb);
  unsigned cpRgb() const;
  void cpSetRgb(unsigned rgb);
  void cpRemember(unsigned rgb);
  bool HandleColourPickerMouse(UINT message, LPARAM lParam);
  void PaintColourPicker(ID2D1RenderTarget* rt, float s);
  float cpHue_ = 0.0f;      // 0..1
  float cpSat_ = 0.0f;      // 0..1
  float cpVal_ = 0.0f;      // 0..1
  int cpDrag_ = 0;          // 0 none, 1 hue ring, 2 saturation surface, 3..5 R/G/B
  bool cpActive_ = false;
  int cpMode_ = 0;          // 0 = Hex, 1 = Pantone
  bool cpExpandRecent_ = false;
  bool cpExpandBrand_ = false;
  DWORD cpCopiedAt_ = 0;    // when the hex value was copied, for the little confirmation
  RECT cpPanel_{}, cpSquare_{}, cpPreview_{}, cpHexBox_{};
  RECT cpSliders_[3]{};
  RECT cpValueBox_[3]{};
  RECT cpRecentMore_{}, cpBrandMore_{}, cpAddPalette_{}, cpTabs_[2]{};
  RECT cpRecentTitle_{}, cpBrandTitle_{};
  std::vector<RECT> cpRecentRects_;
  std::vector<RECT> cpBrandRects_;
  int cpRecentCount_ = 0;
  unsigned cpRecent_[18]{};
  int cpBrandCount_ = 0;
  unsigned cpBrand_[9]{};
  float cpCx_ = 0.0f, cpCy_ = 0.0f, cpOuter_ = 0.0f, cpInner_ = 0.0f, cpInscribed_ = 0.0f;
  float cpDiscR_ = 0.0f;   // radius of the saturation/brightness disc inside the ring
  int controlRightForPicker_ = 0;
  int controlBottomForPicker_ = 0;
  std::function<void(unsigned)> cpApply_;
  // Presses an option of the segmented control with this label, then flushes the deferred rebuild.
  bool DebugClickSegment(const std::wstring& label, int option);
  int DebugControlCount() const { return static_cast<int>(controls_.size()); }
  void DebugSelectFontOption(int option);
  // Cycles steppers and segmented rows too, so a typography change is exercised end to end.
  void DebugCycleControls(int rounds);
  // One selection, used by both the flyout click and the exerciser: it never rebuilds the page.
  void SelectPickerOption(int controlIndex, double value);
  // Opens the n-th picker's flyout and draws it once: used by --test-flyout to check the render path.
  void DebugOpenPicker(int which);
  // Opens the colour picker of the row whose label contains labelFilter, then clicks the palette
  // swatch carrying rgb through the real mouse handler. Returns true when the picker stayed open
  // after the click (which is how a user experiences live preview).
  bool DebugLivePick(unsigned rgb, const wchar_t* labelFilter);
  // --test-bead-colour: press the bead-colour row and one of its swatches.
  std::wstring DebugBeadColourRow();
  int DebugScroll() const { return scroll_; }
  int DebugMaxScroll() const { return maxScroll_; }
  RECT DebugPickerPanel() const { return cpPanel_; }
  // Runs the exact click path for the first picker row (used to prove the "Custom font..." entry).
  void DebugChooseFirstPicker(int value, const wchar_t* labelFilter = nullptr);

private:
  void PaintPickerFlyout(ID2D1RenderTarget* rt, float s);
  std::vector<RECT> pickerItems_;
  int chipDrag_ = -1;
  POINT chipDragOrigin_{};   // where the drag started
  POINT chipDragDelta_{};    // how far the chip in hand has moved
  int chipDragTarget_ = -1;  // the slot under the pointer while dragging
  float chipShift_[4]{};       // how far each chip has stepped aside, in slots (eased)
  float chipShiftGoal_[4]{};   // where it is heading while the drag is live
  void RefreshChipShiftTargets();
  // Chip reorder animation: the four command chips slide to their new slots instead of jumping.
  static constexpr UINT_PTR kChipTimerId = 73;
  RECT chipFrom_[4]{};
  RECT chipTo_[4]{};
  DWORD chipAnimStart_ = 0;
  bool chipAnimating_ = false;
  int chipAnimMs_ = 200;   // how long the swap slide lasts
  // Segmented-pill slide: the chosen pill glides from the previous option to the new one.
  RECT segAnimFrom_{};
  int segAnimIndex_ = -1;
  DWORD segAnimStart_ = 0;
  static constexpr UINT_PTR kSegTimerId = 74;
  static constexpr UINT_PTR kClearCacheTimerId = 75;
  bool ChipAnimating() const { return chipAnimating_; }
  void ChipDrawRect(int index, RECT* out) const;
  RECT ChipRect(int index) const {
    RECT rect{};
    ChipDrawRect(index, &rect);
    return rect;
  }
  int chipHover_ = -1;
  RECT chipRects_[4]{};
  int ChipAt(POINT client, int* controlIndex) const;
  bool HandleChipMouse(UINT message, LPARAM lParam);
  int dragRow_ = -1;
  int dragRowDelta_ = 0;   // how far the dragged row has followed the pointer
  int dragRowTarget_ = -1;
  bool dragRowPending_ = false;
  POINT dragRowStart_{};
  int ListRowAt(POINT client, int* controlIndex) const;
  bool HandleListMouse(UINT message, LPARAM lParam);
  // Drops any half-finished drag: the capture can be taken away mid-gesture (another window, a
  // dialog), and a stale drag would jump the next plain click into a reorder or a delete.
  void CancelDrags();
  // Signature of the rows written to the log by the last Layout(), so the once-a-second relayout of
  // the live preview does not repeat the same lines over and over.
  std::wstring loggedLayout_;
  IconStore* icons_ = nullptr;
  std::function<void(const std::wstring&)> logger_;
  // Bitmaps for the rows of the Applications list (device dependent, cleared on resize).
  std::unordered_map<std::wstring, ComPtr<ID2D1Bitmap>> listBitmaps_;
  ID2D1Bitmap* ListIcon(const std::wstring& path, int index, int sizePx);

  HWND hwnd_ = nullptr;
  HINSTANCE instance_ = nullptr;
  Callbacks callbacks_;
  ComPtr<ID2D1DCRenderTarget> canvas_;
  Settings draft_{};
  std::vector<Control> controls_;
  int page_ = 0;
  int hoverIndex_ = -1;
  // Which card inside the style grid holds the pointer: moving from card to card stays inside one
  // control, so `hoverIndex_` alone would never trigger the repaint the hover needs.
  int pagerCell_ = -1;
  int pressedIndex_ = -1;
  int dragIndex_ = -1;
  UINT dpi_ = 96;
  bool clearCacheFlash_ = false;   // the clear-cache button is showing its answer
  UINT_PTR statsTimer_ = 2;
  int scroll_ = 0;
  int contentHeight_ = 0;
  int viewportHeight_ = 0;
  int maxScroll_ = 0;
  RECT navRects_[9]{};

  static const wchar_t* kPageNames[9];
  static const wchar_t* kPageSubtitles[9];
  static const Glyph kPageGlyphs[9];
};

}  // namespace tt
