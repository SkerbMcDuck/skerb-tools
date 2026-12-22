#include "Ui.h"

#include <Adafruit_GFX.h>

#include <cstdio>
#include <cstring>

#include "DisplayIcons.h"
#include "Keyboard.h"
#include "Macros.h"
#include "fonts/Rune22.h"
#include "fonts/RuneBold22.h"
#include "fonts/RuneBold44.h"
#include "fonts/SkerbEye.h"
#include "fonts/SkerbieRelic.h"
#include "fonts/SkerbieTools.h"

namespace ui {
namespace {

constexpr uint16_t INK = 0, PAPER = 1;
constexpr int SIDE = 20;  // Lyra/Skerb content side padding
constexpr int MAX_BUTTONS = 24;  // also update callers' arrays

bool land(const State& s) { return s.orient == LANDSCAPE || s.orient == LANDSCAPE_FLIPPED; }

}  // namespace

Geo geo(const State& s) {
  Geo g{};
  if (land(s)) {
    g.w = 800; g.h = 480; g.headerH = 58;
    switch (s.page) {
      case Page::Trackpad: g.pad = {SIDE, 70, 800 - 2 * SIDE, 480 - 70 - 40}; break;
      case Page::Keyboard: g.kb = {6, 66, 788, 410}; break;
      case Page::MacroEditor: g.kb = {6, 200, 788, 276}; break;
      case Page::Combo:
        g.kb = {4, 66, 540, 410};
        g.pad = {554, 66, 242, 410};
        break;
      default: break;
    }
  } else {
    g.w = 480; g.h = 800; g.headerH = 84;
    switch (s.page) {
      case Page::Trackpad: g.pad = {SIDE, 98, 480 - 2 * SIDE, 800 - 98 - 104}; break;
      case Page::Keyboard: g.kb = {4, 96, 472, 700}; break;
      case Page::Combo:
        g.pad = {12, 94, 456, 250};
        g.kb = {4, 356, 472, 440};
        break;
      case Page::MacroEditor: g.kb = {4, 400, 472, 396}; break;
      default: break;
    }
  }
  return g;
}

bool pairingScreen(const State& s) {
  return s.page == Page::Pairing;
}

int labRowsPerPage(const State& s) { return land(s) ? 3 : 6; }
int labLinesPerPage(const State& s) { return land(s) ? 8 : 17; }
int wifiRowsPerPage(const State& s) { return labRowsPerPage(s); }

// Labs and Wireless share these: the tab row, the line under it, and the bar along the bottom with Back on the left.
constexpr int kTabH = 62, kStatusH = 40, kBarH = 72;
static int barTop(const Geo& g) { return g.h - kBarH; }

static int bottomBar(const Geo& g, const Action* actions, int count, Button* out) {
  for (int i = 0; i < count; ++i)
    out[i] = {static_cast<int16_t>(g.w * i / count), static_cast<int16_t>(barTop(g)), static_cast<int16_t>(g.w / count),
              kBarH, actions[i], 0};
  return count;
}

// The selected device / network, or -1 once it is no longer in the list.
static int selectedDevice(const State& s, const lab::View& lv) {
  for (int i = 0; i < lv.count; ++i)
    if (strcmp(lv.dev[i].addr, s.labSelAddr) == 0) return i;
  return -1;
}
static int selectedNet(const State& s, const wifilab::View& wv) {
  for (int i = 0; i < wv.count; ++i)
    if (strcmp(wv.nets[i].bssid, s.wifiSelBssid) == 0) return i;
  return -1;
}

// Details pages: three facts, then the buttons.
constexpr int kFactH = 54;
static int detailButtonsTop(const Geo& g) { return g.headerH + 8 + 3 * kFactH + 14; }

// ---------------------------------------------------------------- layout --
int layout(const State& s, const Views& views, Button* out) {
  const lab::View& lv = views.bt;
  int n = 0;
  if (s.page == Page::Asleep) return 0;
  const Geo g = geo(s);
  out[n++] = {0, 0, static_cast<int16_t>(g.w), static_cast<int16_t>(g.headerH), Action::Header, 0};
  const int top = g.headerH + 12;
  const bool inputPage = s.page == Page::Trackpad || s.page == Page::Keyboard ||
                         s.page == Page::Combo || s.page == Page::Macros;
  if (inputPage) {
    constexpr int buttonWidth = 105;
    const int x = g.w - SIDE - 2 * buttonWidth - 8;
    out[n++] = {static_cast<int16_t>(x), 5, buttonWidth, 38, Action::OpenLayouts, 0};
    out[n++] = {static_cast<int16_t>(x + buttonWidth + 8), 5, buttonWidth, 38, Action::OpenDevices, 0};
    if (s.dropdown != Dropdown::None) {
      out[n++] = {0, static_cast<int16_t>(g.headerH), static_cast<int16_t>(g.w),
                  static_cast<int16_t>(g.h - g.headerH), Action::CloseDropdown, 0};
      State menu = s;
      menu.dropdown = Dropdown::None;
      menu.page = s.dropdown == Dropdown::Layout ? Page::Layouts : Page::Devices;
      Button rows[MAX_BUTTONS];
      const int count = layout(menu, views, rows);
      constexpr int rowHeight = 45, menuWidth = 275;
      for (int i = 1; i < count; ++i) {
        rows[i].x = static_cast<int16_t>(g.w - SIDE - menuWidth);
        rows[i].y = static_cast<int16_t>(g.headerH + 4 + (i - 1) * rowHeight);
        rows[i].w = menuWidth;
        rows[i].h = rowHeight;
        out[n++] = rows[i];
      }
      return n;
    }
  }

  if (pairingScreen(s)) {
    // Always a way out, even before anything has paired.
    const int width = (g.w - 2 * SIDE - 8) / 2;
    out[n++] = {SIDE, static_cast<int16_t>(g.h - 62), static_cast<int16_t>(width), 50, Action::CancelPair, 0};
    out[n++] = {static_cast<int16_t>(SIDE + width + 8), static_cast<int16_t>(g.h - 62),
                static_cast<int16_t>(width), 50, Action::PairMode, 0};
    return n;
  }

  switch (s.page) {
    case Page::Files:
    case Page::Update: {
      if (!views.files) break;
      const auto& files = *views.files;
      if (files.installing) break;  // writing the Reader: nothing to tap until it finishes
      const bool update = s.page == Page::Update;
      const int rowH = (g.h - top - 110) / 6;
      if (!files.detail) {
        for (uint8_t i = 0; i < files.count; ++i) {
          out[n++] = {SIDE, static_cast<int16_t>(top + 40 + i * rowH), static_cast<int16_t>(g.w - 2 * SIDE),
                      static_cast<int16_t>(rowH), update ? Action::UpdateRow : Action::FileRow, i};
        }
      }
      Action nav[4] = {Action::FileUp, Action::FilePrev, Action::FileNext, Action::FileRefresh};
      int columns = files.detail ? 2 : 4;
      if (update) {
        nav[0] = Action::UpdateBack;
        nav[1] = files.detail ? (files.confirming ? Action::UpdateConfirm : Action::UpdateInstall) : Action::UpdateRefresh;
        columns = files.detail && !files.ready ? 1 : 2;
      } else if (files.detail) {
        nav[1] = files.confirming ? Action::FileConfirm : Action::FileDelete;
      }
      const int width = (g.w - 2 * SIDE) / columns;
      for (int i = 0; i < columns; ++i)
        out[n++] = {static_cast<int16_t>(SIDE + i * width), static_cast<int16_t>(g.h - 62),
                    static_cast<int16_t>(width - 4), 50, nav[i], 0};
      break;
    }
    case Page::Settings: {
      // SD card, Wi-Fi / Bluetooth / Ghost Mode and the Labs moved to the Home grid.
      // Firmware items stay here, one tap in: SD card update and Switch to Reader.
      Action a[18] = {Action::Pair, Action::PairMode, Action::Speed, Action::Accel, Action::ScrollDir, Action::TapClick,
                      Action::Computer, Action::Forget};
      int count = 8;
      if (s.readerAvailable) a[count++] = Action::CheckUpdates;
      a[count++] = Action::OpenUpdate;
      if (s.readerAvailable) a[count++] = Action::Reader;
      a[count++] = Action::PowerOff;
      constexpr int gap = 7;
      const int cols = land(s) ? 2 : 1;
      const int rows = (count + cols - 1) / cols;
      const int colW = (g.w - 2 * SIDE - (cols - 1) * 12) / cols;
      const int rowH = (g.h - top - 10 - (rows - 1) * gap) / rows;
      for (int i = 0; i < count; ++i) {
        const int c = i / rows, r = i % rows;
        out[n++] = {static_cast<int16_t>(SIDE + c * (colW + 12)), static_cast<int16_t>(top + r * (rowH + gap)),
                    static_cast<int16_t>(colW), static_cast<int16_t>(rowH), a[i], 0};
      }
      break;
    }
    case Page::Wireless: {
      const Action rows[] = {Action::BluetoothToggle, Action::WifiToggle, Action::GhostToggle};
      const int height = land(s) ? 54 : 72;
      for (int i = 0; i < 3; ++i)
        out[n++] = {SIDE, static_cast<int16_t>(top + i * height), static_cast<int16_t>(g.w - 2 * SIDE),
                    static_cast<int16_t>(height), rows[i], 0};
      // Both Labs, side by side.
      const int y = top + 3 * height + 14, width = (g.w - 2 * SIDE - 12) / 2;
      const int tileH = land(s) ? barTop(g) - y - 10 : 160;
      out[n++] = {SIDE, static_cast<int16_t>(y), static_cast<int16_t>(width), static_cast<int16_t>(tileH),
                  Action::OpenLab, 0};
      out[n++] = {static_cast<int16_t>(SIDE + width + 12), static_cast<int16_t>(y), static_cast<int16_t>(width),
                  static_cast<int16_t>(tileH), Action::OpenWifi, 0};
      constexpr Action bar[] = {Action::LabBack};
      n += bottomBar(g, bar, 1, out + n);
      break;
    }
    case Page::Devices: {
      constexpr int height = 54, gap = 10;
      const int width = g.w - 2 * SIDE;
      int y = top;
      out[n++] = {SIDE, static_cast<int16_t>(y), static_cast<int16_t>(width), height, Action::Disconnect, 0};
      y += height + gap;
      for (uint8_t i = 0; i < s.link.bonds && i < 3; ++i) {
        out[n++] = {SIDE, static_cast<int16_t>(y), static_cast<int16_t>(width), height, s.managingDevices ? Action::ForgetDevice : Action::SelectDevice, i};
        y += height + gap;
      }
      out[n++] = {SIDE, static_cast<int16_t>(y), static_cast<int16_t>(width), height, Action::Pair, 0};
      y += height + gap;
      out[n++] = {SIDE, static_cast<int16_t>(y), static_cast<int16_t>(width), height, Action::ManageDevices, 0};
      break;
    }
    case Page::Lights: {
      constexpr int height = 56, gap = 10, sideWidth = 50;
      const int inner = g.w - 2 * SIDE;
      const Action rows[2][3] = {
          {Action::BrightnessDown, Action::BrightnessSlider, Action::BrightnessUp},
          {Action::WarmthDown, Action::WarmthSlider, Action::WarmthUp},
      };
      for (int row = 0; row < 2; ++row) {
        const int y = top + row * (height + gap);
        out[n++] = {SIDE, static_cast<int16_t>(y), sideWidth, height, rows[row][0], 0};
        out[n++] = {SIDE + sideWidth + gap, static_cast<int16_t>(y),
                    static_cast<int16_t>(inner - 2 * (sideWidth + gap)), height, rows[row][1], 0};
        out[n++] = {static_cast<int16_t>(g.w - SIDE - sideWidth), static_cast<int16_t>(y), sideWidth,
                    height, rows[row][2], 0};
      }
      // Symbol toggles in one row: bulb = light, flame = warm, sun/moon = dark mode.
      const int y = top + 2 * (height + gap);
      const int third = (inner - 2 * gap) / 3;
      const Action toggles[] = {Action::LightToggle, Action::WarmToggle, Action::NightToggle};
      for (int i = 0; i < 3; ++i)
        out[n++] = {static_cast<int16_t>(SIDE + i * (third + gap)), static_cast<int16_t>(y), static_cast<int16_t>(third),
                    height, toggles[i], 0};
      break;
    }
    case Page::Layouts: {
      constexpr Action choices[] = {Action::LayoutCombo, Action::LayoutKeyboard, Action::LayoutTrackpad,
                                    Action::LayoutMacros};
      constexpr int gap = 10;
      const int height = (g.h - top - 10 - 3 * gap) / 4;
      for (int i = 0; i < 4; ++i) {
        out[n++] = {SIDE, static_cast<int16_t>(top + i * (height + gap)), static_cast<int16_t>(g.w - 2 * SIDE),
                    static_cast<int16_t>(height), choices[i], 0};
      }
      break;
    }
    case Page::MacroEditor: {
      // Script lines on top, then Wait / Undo / Clear / Save, then the keyboard to record keys with.
      constexpr int gap = 8;
      const int width = (g.w - 2 * SIDE - 3 * gap) / 4;
      const int y = g.kb.y - 64;
      const Action actions[] = {Action::MacroWait, Action::MacroUndo, Action::MacroClear, Action::MacroSave};
      for (uint8_t i = 0; i < 4; ++i)
        out[n++] = {static_cast<int16_t>(SIDE + i * (width + gap)), static_cast<int16_t>(y),
                    static_cast<int16_t>(width), 54, actions[i], i};
      break;
    }
    case Page::Macros: {
      // Tabs, then a grid of tiles: 3 x 4 portrait, 4 x 3 landscape.
      const int tabH = land(s) ? 50 : 58, half = (g.w - 2 * SIDE - 20) / 3;
      for (int t = 0; t < 2; ++t)
        out[n++] = {static_cast<int16_t>(SIDE + t * (half + 10)), static_cast<int16_t>(top), static_cast<int16_t>(half),
                    static_cast<int16_t>(tabH), Action::MacroTab, static_cast<uint8_t>(t)};
      out[n++] = {static_cast<int16_t>(SIDE + 2 * (half + 10)), static_cast<int16_t>(top),
                  static_cast<int16_t>(half), static_cast<int16_t>(tabH), Action::MacroEdit, 0};
      const int cols = land(s) ? 4 : 3, rows = macros::PER_PAGE / cols, gap = 8;
      const int gy = top + tabH + 12;
      const int tw = (g.w - 2 * SIDE - (cols - 1) * gap) / cols, th = (g.h - gy - 10 - (rows - 1) * gap) / rows;
      for (int i = 0; i < macros::PER_PAGE; ++i)
        out[n++] = {static_cast<int16_t>(SIDE + (i % cols) * (tw + gap)), static_cast<int16_t>(gy + (i / cols) * (th + gap)),
                    static_cast<int16_t>(tw), static_cast<int16_t>(th), Action::Macro, static_cast<uint8_t>(i)};
      break;
    }
    case Page::Lab:
    case Page::WifiLab: {
      const bool bt = s.page == Page::Lab;
      const int16_t half = static_cast<int16_t>(g.w / 2);
      out[n++] = {0, static_cast<int16_t>(g.headerH), half, kTabH, Action::OpenLab, 0};
      out[n++] = {half, static_cast<int16_t>(g.headerH), half, kTabH, Action::OpenWifi, 0};
      constexpr Action btBar[] = {Action::LabBack, Action::LabScan, Action::LabPrev, Action::LabNext};
      constexpr Action wifiBar[] = {Action::LabBack, Action::WifiScan, Action::WifiPrev, Action::WifiNext};
      n += bottomBar(g, bt ? btBar : wifiBar, 4, out + n);
      if (bt ? s.bluetoothOff : s.wifiOff) {
        // The radio is off: one button turns it on and starts looking.
        out[n++] = {SIDE, static_cast<int16_t>(g.h / 2), static_cast<int16_t>(g.w - 2 * SIDE), 70,
                    bt ? Action::BluetoothToggle : Action::WifiToggle, 0};
        break;
      }
      const int per = labRowsPerPage(s), first = (bt ? s.labPage : s.wifiPage) * per;
      const int count = bt ? lv.count : views.wifi.count;
      const int listTop = g.headerH + kTabH + kStatusH;
      const int rowH = (barTop(g) - listTop) / per;
      for (int i = 0; i < per && first + i < count; ++i)
        out[n++] = {0, static_cast<int16_t>(listTop + i * rowH), static_cast<int16_t>(g.w), static_cast<int16_t>(rowH),
                    bt ? Action::LabDevice : Action::WifiNet, static_cast<uint8_t>(first + i)};
      break;
    }
    case Page::LabDevice:
    case Page::WifiNet: {
      const bool bt = s.page == Page::LabDevice;
      const int sel = bt ? selectedDevice(s, lv) : selectedNet(s, views.wifi);
      const bool paged = bt && s.labTech && lv.lineCount > labLinesPerPage(s);
      constexpr Action bar[] = {Action::LabBack, Action::LabLinesPrev, Action::LabLinesNext};
      n += bottomBar(g, bar, paged ? 3 : 1, out + n);
      if (sel < 0 || s.labTech) break;
      const int16_t y = static_cast<int16_t>(detailButtonsTop(g)), width = static_cast<int16_t>(g.w - 2 * SIDE);
      if (land(s)) {
        const int16_t half = static_cast<int16_t>((width - 12) / 2);
        if (bt && lv.dev[sel].connectable) out[n++] = {SIDE, y, half, 60, Action::LabConnect, 0};
        out[n++] = {static_cast<int16_t>(SIDE + half + 12), y, half, 60, Action::LabTech, 0};
        break;
      }
      if (bt && lv.dev[sel].connectable) out[n++] = {SIDE, y, width, 72, Action::LabConnect, 0};
      out[n++] = {SIDE, static_cast<int16_t>(barTop(g) - 72 - 16), width, 72, Action::LabTech, 0};
      break;
    }
    default:
      break;
  }
  return n;
}

// Tools Home: six tiles with Skerbie art, then the two ways out that must always be in sight (Skerb's standing rule):
// SD card update and Switch to Reader.
constexpr Action kHomeTiles[6] = {Action::HomeKeyboard, Action::HomeLayouts,  Action::HomeMacros,
                                  Action::HomeWireless, Action::HomeSettings, Action::OpenFiles};

static int homeButtons(const State& s, Button* b) {
  const Geo g = geo(s);
  const bool L = land(s);
  const int cols = L ? 3 : 2, rows = 6 / cols, gap = 10;
  const int rowH = L ? 58 : 76;  // the full-width rows at the bottom
  const int bottomH = L ? rowH + gap : 2 * (rowH + gap);
  const int top = g.headerH + gap;
  const int cellW = (g.w - 2 * SIDE - (cols - 1) * gap) / cols;
  const int cellH = (g.h - top - bottomH - rows * gap) / rows;
  int n = 0;
  for (int i = 0; i < 6; ++i)
    b[n++] = {int16_t(SIDE + (i % cols) * (cellW + gap)), int16_t(top + (i / cols) * (cellH + gap)), int16_t(cellW),
              int16_t(cellH), kHomeTiles[i], 0};
  const int y = g.h - bottomH, full = g.w - 2 * SIDE, half = (full - gap) / 2;
  b[n++] = {SIDE, int16_t(y), int16_t(L && s.readerAvailable ? half : full), int16_t(rowH), Action::OpenUpdate, 0};
  if (s.readerAvailable)
    b[n++] = {int16_t(L ? SIDE + half + gap : SIDE), int16_t(L ? y : y + rowH + gap), int16_t(L ? half : full),
              int16_t(rowH), Action::Reader, 0};
  return n;
}

Button hitTest(const State& s, const Views& v, int x, int y) {
  if (s.homeMenu) {
    Button actions[10];
    const int count = homeButtons(s, actions);
    for (int i = 0; i < count; ++i) {
      const Button& a = actions[i];
      if (x >= a.x && y >= a.y && x < a.x + a.w && y < a.y + a.h) return a;
    }
    // The header (Back) and any empty space close the menu.
    return Button{0, 0, 0, 0, Action::HomeClose, 0};
  }
  Button b[MAX_BUTTONS];
  const int n = layout(s, v, b);
  for (int i = n - 1; i >= 0; --i)
    if (x >= b[i].x && x < b[i].x + b[i].w && y >= b[i].y && y < b[i].y + b[i].h) return b[i];
  return Button{0, 0, 0, 0, Action::None, 0};
}

// --------------------------------------------------------------- drawing --
namespace {

void textAt(GFXcanvas1& c, const GFXfont* f, const char* t, int x, int cy, uint16_t color, int align /*-1 L,0 C,1 R*/) {
  int16_t x1, y1;
  uint16_t w, h;
  c.setFont(f);
  c.getTextBounds(t, 0, 0, &x1, &y1, &w, &h);
  const int left = align < 0 ? x : (align == 0 ? x - static_cast<int>(w) / 2 : x - static_cast<int>(w));
  c.setTextColor(color);
  c.setCursor(left - x1, cy - static_cast<int>(h) / 2 - y1);
  c.print(t);
}
void centered(GFXcanvas1& c, const GFXfont* f, const char* t, int cx, int cy, uint16_t k = INK) { textAt(c, f, t, cx, cy, k, 0); }

// Skerb Reader's button: a square with two-step "pixel" corners. Filled =
// black with white text; otherwise a 2 px outline.
void fillStepped(GFXcanvas1& c, int x, int y, int w, int h, int step, uint16_t k) {
  if (w <= 4 * step || h <= 4 * step) {
    c.fillRect(x, y, w, h, k);
    return;
  }
  c.fillRect(x + 2 * step, y, w - 4 * step, h, k);
  c.fillRect(x + step, y + step, w - 2 * step, h - 2 * step, k);
  c.fillRect(x, y + 2 * step, w, h - 4 * step, k);
}
void pixelButton(GFXcanvas1& c, int x, int y, int w, int h, bool filled, int step = 4) {
  fillStepped(c, x, y, w, h, step, INK);
  if (!filled) fillStepped(c, x + 2, y + 2, w - 4, h - 4, step, PAPER);
}
void pixelButton(GFXcanvas1& c, const Button& b, bool filled) { pixelButton(c, b.x, b.y, b.w, b.h, filled); }

void eye(GFXcanvas1& c, int cx, int cy) {
  c.drawBitmap(cx - kSkerbEyeSize / 2, cy - kSkerbEyeSize / 2, kSkerbEye, kSkerbEyeSize, kSkerbEyeSize, INK);
}

void art(GFXcanvas1& c, const skerbie::Art& a, int x, int y, uint16_t k = INK) { c.drawBitmap(x, y, a.bits, a.w, a.h, k); }

// A pixel-corner tile: art over a label.
void artTile(GFXcanvas1& c, const Button& b, const skerbie::Art& a, const char* label) {
  pixelButton(c, b, false);
  const int top = b.y + (b.h - a.h - 34) / 2;
  art(c, a, b.x + (b.w - a.w) / 2, top);
  centered(c, &RuneBold22, label, b.x + b.w / 2, top + a.h + 24);
}

// Cuts `text` (in place) until it fits `width`, ending in "..".
void fitText(GFXcanvas1& c, const GFXfont* f, char* text, int width) {
  int16_t x1, y1;
  uint16_t w, h;
  c.setFont(f);
  for (size_t len = strlen(text); len > 3; --len) {
    c.getTextBounds(text, 0, 0, &x1, &y1, &w, &h);
    if (w <= width) return;
    text[len - 3] = '.';
    text[len - 2] = '.';
    text[len - 1] = 0;
  }
}

void batteryIcon(GFXcanvas1& c, int x, int y, int pct) {
  c.drawRect(x, y, 36, 18, INK);
  c.drawRect(x + 1, y + 1, 34, 16, INK);
  c.fillRect(x + 36, y + 5, 3, 8, INK);
  if (pct >= 0) c.fillRect(x + 4, y + 4, 28 * (pct > 100 ? 100 : pct) / 100, 10, INK);
}

// Signal bars for an RSSI in dBm: 4 bars >= -60, 3 >= -70, 2 >= -80, 1 otherwise.
int signalLevel(int rssi) {
  return rssi >= -60 ? 4 : rssi >= -70 ? 3 : rssi >= -80 ? 2 : 1;
}

const char* signalLabel(int rssi) {
  static const char* labels[] = {"Very weak", "Weak", "Good", "Strong"};
  return labels[signalLevel(rssi) - 1];
}

void signalBars(GFXcanvas1& c, int x, int bottom, int rssi, uint16_t k) {
  const int bars = signalLevel(rssi);
  for (int i = 0; i < 4; ++i) {
    const int h = 6 + i * 5;
    if (i < bars) c.fillRect(x + i * 8, bottom - h, 6, h, k);
    else c.drawRect(x + i * 8, bottom - h, 6, h, k);
  }
}

const char* title(Page p) {
  switch (p) {
    case Page::Trackpad: return "TRACKPAD";
    case Page::Keyboard: return "KEYBOARD";
    case Page::Combo: return "COMBO";
    case Page::Macros: return "MACROS";
    case Page::MacroEditor: return "EDIT MACRO";
    case Page::Wireless: return "WIRELESS";
    case Page::Update: return "SD CARD UPDATE";
    case Page::Settings: return "SETTINGS";
    case Page::Layouts: return "LAYOUTS";
    case Page::Lights: return "DISPLAY";
    case Page::Files: return "SD CARD";
    case Page::Devices: return "DEVICES";
    case Page::Lab:
    case Page::WifiLab: return "LABS";
    case Page::LabDevice: return "DEVICE";
    case Page::WifiNet: return "NETWORK";
    default: return "";
  }
}

void header(GFXcanvas1& c, const State& s, const Geo& g, const char* override = nullptr) {
  const char* bt = s.bluetoothOff ? "Off" : s.link.connected ? "Connected" : s.link.switching ? "Switching..." :
                   s.link.failed ? "Failed" : s.link.pairing ? "Pairing" : "Not connected";
  char link[48];
  snprintf(link, sizeof(link), "BT: %s   Wi-Fi: %s", bt, s.wifiOff ? "Off" : "On");
  char pct[8];
  if (s.battery >= 0) snprintf(pct, sizeof(pct), "%d%%", s.battery);
  else snprintf(pct, sizeof(pct), "--");
  const bool inputPage = s.page == Page::Trackpad || s.page == Page::Keyboard ||
                         s.page == Page::Combo || s.page == Page::Macros;
  if (inputPage) {
    textAt(c, &RuneBold22, title(s.page), SIDE, 23, INK, -1);
    textAt(c, &Rune22, link, SIDE, g.headerH - 15, INK, -1);
  } else if (land(s)) {
    // One line: title left; link, battery % and icon right.
    textAt(c, &RuneBold44, override ? override : title(s.page), SIDE, 29, INK, -1);
    batteryIcon(c, g.w - SIDE - 40, 20, s.battery);
    textAt(c, &Rune22, pct, g.w - SIDE - 52, 29, INK, 1);
    textAt(c, &Rune22, link, g.w - SIDE - 110, 29, INK, 1);
  } else {
    textAt(c, &RuneBold44, override ? override : title(s.page), SIDE, 36, INK, -1);
    textAt(c, &Rune22, link, SIDE, 68, INK, -1);
    batteryIcon(c, g.w - SIDE - 40, 20, s.battery);
    textAt(c, &Rune22, pct, g.w - SIDE, 66, INK, 1);
  }
  c.drawFastHLine(0, g.headerH - 1, g.w, INK);  // thin header divider
}

void drawPairing(GFXcanvas1& c, const State& s, const Geo& g) {
  // Portrait: stacked. Landscape: eye/code on the left, words on the right.
  const bool L = land(s);
  const int colX = L ? g.w * 3 / 4 - 30 : g.w / 2;
  if (s.link.passkey) {
    const int y0 = L ? g.headerH + 70 : g.headerH + 90;
    centered(c, &RuneBold22, "Type this code", L ? g.w / 2 : colX, y0);
    centered(c, &RuneBold22, "on your device:", L ? g.w / 2 : colX, y0 + 38);
    char code[12];
    snprintf(code, sizeof(code), "%03lu %03lu", static_cast<unsigned long>(s.link.passkey / 1000),
             static_cast<unsigned long>(s.link.passkey % 1000));
    const int bw = L ? 440 : g.w - 2 * SIDE, by = L ? y0 + 80 : y0 + 100;
    pixelButton(c, (g.w - bw) / 2, by, bw, 130, false, 6);
    centered(c, &RuneBold44, code, g.w / 2, by + 65);
    if (!L) centered(c, &Rune22, "Never type it anywhere else.", g.w / 2, by + 180);
  } else {
    if (L) eye(c, g.w / 4, g.headerH + 150);
    else eye(c, colX, g.headerH + 130);
    const int y0 = L ? g.headerH + 60 : g.headerH + 250;
    centered(c, &RuneBold44, "PAIRING MODE", colX, y0);
    const char* lines[] = {"On your computer, phone or tablet,", "open Bluetooth settings and choose"};
    for (int i = 0; i < 2; ++i) centered(c, &Rune22, lines[i], colX, y0 + 50 + i * 30);
    centered(c, &RuneBold22, "X4 Pro Controller", colX, y0 + 125);
    char attempts[42];
    snprintf(attempts, sizeof(attempts), "Links this session: %u", unsigned(s.link.attempts));
    centered(c, &Rune22, attempts, colX, y0 + 266);
    if (s.link.failed) {
      // Last attempt didn't finish: the usual fixes, in order.
      char error[60];
      snprintf(error, sizeof(error), "%s / 0x%X", s.link.stage == 2 ? "Security failed" : s.link.stage == 3 ? "Host mismatch" : "Link dropped", unsigned(s.link.reason));
      centered(c, &RuneBold22, error, colX, y0 + 172);
      centered(c, &Rune22, "1. On the PC, remove X4 Pro Controller", colX, y0 + 204);
      centered(c, &Rune22, "    from Bluetooth, then add it again.", colX, y0 + 230);
    } else {
      centered(c, &Rune22, s.link.stage == 1 ? "Link open. Waiting for pairing." : "No connection request yet.", colX, y0 + 170);
    }
  }
  const int width = (g.w - 2 * SIDE - 8) / 2;
  pixelButton(c, SIDE, g.h - 62, width, 50, false);
  pixelButton(c, SIDE + width + 8, g.h - 62, width, 50, false);
  centered(c, &RuneBold22, "Cancel", SIDE + width / 2, g.h - 37);
  centered(c, &RuneBold22, s.codePairing ? "Use no code" : "Use a code",
           SIDE + width + 8 + width / 2, g.h - 37);
}

void drawPad(GFXcanvas1& c, const State& s, const Rect& r, bool hints, const Geo& g) {
  pixelButton(c, r.x, r.y, r.w, r.h, false, 6);
  if (!s.link.connected) centered(c, &RuneBold22, "Not connected", r.x + r.w / 2, r.y + r.h / 2);
  if (!hints) return;
  if (land(s)) {
    centered(c, &Rune22, "Tap: click   2 fingers: scroll   Hold: right click   Home: controls", g.w / 2, g.h - 20);
  } else {
    const char* h[] = {"Tap: click   Hold: right click", "2 fingers: scroll, tap = right click",
                       "Tap then drag: drag   Home: controls"};
    for (int i = 0; i < 3; ++i) centered(c, &Rune22, h[i], g.w / 2, g.h - 80 + i * 28);
  }
}

void keyIcon(GFXcanvas1& c, int cx, int cy, kb::Icon icon, uint16_t k) {
  const int s = 11;
  switch (icon) {
    case kb::Icon::Left: c.fillTriangle(cx - s, cy, cx + s / 2, cy - s, cx + s / 2, cy + s, k); break;
    case kb::Icon::Right: c.fillTriangle(cx + s, cy, cx - s / 2, cy - s, cx - s / 2, cy + s, k); break;
    case kb::Icon::Up: c.fillTriangle(cx, cy - s, cx - s, cy + s / 2, cx + s, cy + s / 2, k); break;
    case kb::Icon::Down: c.fillTriangle(cx, cy + s, cx - s, cy - s / 2, cx + s, cy - s / 2, k); break;
    case kb::Icon::Shift:
      c.fillTriangle(cx, cy - 15, cx - 14, cy, cx + 14, cy, k);
      c.fillRect(cx - 6, cy, 13, 11, k);
      break;
    case kb::Icon::Backspace: {
      c.fillTriangle(cx - 19, cy, cx - 8, cy - 11, cx - 8, cy + 11, k);
      c.fillRect(cx - 8, cy - 11, 25, 23, k);
      const uint16_t o = k == INK ? PAPER : INK;
      for (int t = -1; t <= 1; ++t) {
        c.drawLine(cx - 1 + t, cy - 5, cx + 10 + t, cy + 6, o);
        c.drawLine(cx - 1 + t, cy + 6, cx + 10 + t, cy - 5, o);
      }
      break;
    }
    case kb::Icon::Enter:
      c.fillRect(cx + 8, cy - 13, 5, 17, k);
      c.fillRect(cx - 8, cy, 21, 5, k);
      c.fillTriangle(cx - 17, cy + 2, cx - 8, cy - 7, cx - 8, cy + 11, k);
      break;
    default: break;
  }
}

void drawKeyboard(GFXcanvas1& c, const State& s, const Rect& r) {
  kb::Cap caps[kb::MAX_CAPS];
  const int n = kb::layout(s.kbLayer, s.kbShift, s.mac, r.x, r.y, r.w, r.h, caps);
  for (int i = 0; i < n; ++i) {
    const kb::Cap& k = caps[i];
    bool on = false, locked = false;
    if (k.kind == kb::Kind::Shift) {
      on = s.kbShift != kb::SHIFT_OFF;
      locked = s.kbShift == kb::SHIFT_CAPS;
    } else if (k.kind == kb::Kind::Mod) {
      on = (s.kbModsOnce | s.kbModsLocked) & k.code;
      locked = s.kbModsLocked & k.code;
    } else if (k.kind == kb::Kind::Layer && k.label && strcmp(k.label, "Fn") == 0) {
      on = s.kbLayer == kb::FN;
    }
    // No per-key press feedback: redrawing on every key made the panel flash and typing feel slower.
    pixelButton(c, k.x, k.y, k.w, k.h, on, 3);
    const uint16_t ink = on ? PAPER : INK;
    const int cx = k.x + k.w / 2, cy = k.y + k.h / 2;
    if (locked) c.fillRect(k.x + 8, k.y + k.h - 9, k.w - 16, 4, PAPER);  // lock bar
    const bool small = k.h < 60;  // short rows (landscape, combo) get smaller letters
    if (k.icon != kb::Icon::None) {
      keyIcon(c, cx, cy, k.icon, ink);
    } else if (k.kind == kb::Kind::Char) {
      char t[2] = {k.ch, 0};
      if (k.ch == ' ') centered(c, &Rune22, "space", cx, cy, ink);
      else centered(c, small ? &RuneBold22 : &RuneBold44, t, cx, cy, ink);
    } else if (k.label) {
      centered(c, k.w < 56 ? &Rune22 : &RuneBold22, k.label, cx, cy, ink);
    }
  }
}

const char* settingLabel(const State& s, Action a, char* buf, size_t n) {
  static const char* screens[] = {"Portrait", "Landscape", "Landscape 180", "Inverted"};
  const bool confirm = s.confirming == a;
  switch (a) {
    case Action::Pair: return s.link.pairing ? "Cancel pairing" : "Pair a new device";
    case Action::OpenFiles: return "SD card";
    case Action::HomeKeyboard: return "Keyboard";
    case Action::HomeLayouts: return "Controllers";
    case Action::HomeMacros: return "Macros";
    case Action::HomeWireless: return "Wireless";
    case Action::HomeSettings: return "Settings";
    case Action::OpenUpdate: return "SD card update";
    case Action::CheckUpdates: return confirm ? "Opening updates..." : "Check for updates (Wi-Fi)";
    case Action::UpdateBack: return "Back";
    case Action::UpdateRefresh: return "Refresh";
    case Action::UpdateInstall: return "Install Reader";
    case Action::UpdateConfirm: return "Tap again to install";
    case Action::FileUp: return "Back";
    case Action::FilePrev: return "Prev";
    case Action::FileNext: return "Next";
    case Action::FileRefresh: return "Refresh";
    case Action::FileDelete: return "Delete";
    case Action::FileConfirm: return "Confirm delete";
    case Action::Disconnect: return "Disconnect";
    case Action::ManageDevices: return s.managingDevices ? "Done managing devices" : "Manage saved devices";
    case Action::NightToggle: return s.nightMode ? "Dark mode: On" : "Dark mode: Off";
    case Action::BluetoothToggle: return s.bluetoothOff ? "Bluetooth: Off" : "Bluetooth: On";
    case Action::WifiToggle: return s.wifiOff ? "Wi-Fi: Off" : "Wi-Fi: On";
    case Action::GhostToggle: return s.bluetoothOff && s.wifiOff ? "Ghost Mode: On" : "Ghost Mode: Off";
    case Action::OpenLayouts: return "Layout...";
    case Action::LayoutCombo: return "Keyboard + Trackpad";
    case Action::LayoutKeyboard: return "Keyboard";
    case Action::LayoutTrackpad: return "Trackpad";
    case Action::LayoutMacros: return "Shortcuts and macros";
    case Action::PairMode: return s.codePairing ? "Pairing: With code" : "Pairing: No code";
    case Action::Screen: snprintf(buf, n, "Screen: %s", screens[s.orient % 4]); return buf;
    case Action::Speed: snprintf(buf, n, "-   Pointer speed: %u DPI   +", static_cast<unsigned>(kDpiSteps[s.speed % kDpiCount])); return buf;
    case Action::Accel: return s.acceleration ? "Acceleration: On" : "Acceleration: Off";
    case Action::ScrollDir: return s.naturalScroll ? "Scrolling: Natural" : "Scrolling: Standard";
    case Action::TapClick: return s.tapToClick ? "Tap to click: On" : "Tap to click: Off";
    case Action::Computer: return s.mac ? "Keys for: Mac / iPhone" : "Keys for: Windows / other";
    case Action::Light: return "Frontlight controls";
    case Action::WarmToggle: return s.warmth == 100 ? "Cool" : "Warm";
    case Action::LightToggle: return s.lightOn ? "Frontlight On" : "Frontlight Off";
    case Action::BrightnessDown:
    case Action::WarmthDown: return "-";
    case Action::BrightnessUp:
    case Action::WarmthUp: return "+";
    case Action::BrightnessSlider:
      snprintf(buf, n, "Brightness %u%%", static_cast<unsigned>(s.brightness));
      return buf;
    case Action::WarmthSlider:
      snprintf(buf, n, "Warmth %u%%", static_cast<unsigned>(s.warmth));
      return buf;
    case Action::Forget:
      if (confirm) return "Tap again to forget all";
      snprintf(buf, n, "Forget devices (%u)", static_cast<unsigned>(s.link.bonds));
      return buf;
    case Action::Reader: return confirm ? "Tap again: open Reader" : "Switch to Reader";
    case Action::PowerOff: return "Power off";
    default: return "";
  }
}

// List pages (Settings, Devices, Layouts): left-aligned rows split by thin
// dividers, no boxes. A row waiting for a second tap turns solid.
bool listPage(Page p) { return p == Page::Settings || p == Page::Devices || p == Page::Layouts; }
void listRow(GFXcanvas1& c, const Button& b, bool solid) {
  if (solid) c.fillRect(b.x, b.y, b.w, b.h - 1, INK);
  c.drawFastHLine(b.x, b.y + b.h - 1, b.w, INK);
}

void drawSettings(GFXcanvas1& c, const State& s, const Button* b, int n) {
  char buf[48];
  const bool list = listPage(s.page);
  for (int i = 1; i < n; ++i) {
    const bool confirm = s.confirming == b[i].action;
    if (list) listRow(c, b[i], confirm);
    else pixelButton(c, b[i], confirm);
    if (b[i].action == Action::BrightnessSlider || b[i].action == Action::WarmthSlider) {
      const int value = b[i].action == Action::BrightnessSlider ? s.brightness : s.warmth;
      c.drawRect(b[i].x + 10, b[i].y + b[i].h - 14, b[i].w - 20, 7, INK);
      c.fillRect(b[i].x + 11, b[i].y + b[i].h - 13, (b[i].w - 22) * value / 100, 5, INK);
    }
    if (s.page == Page::MacroEditor) {
      const char* labels[] = {"Wait", "Undo", "Clear", "Save"};
      const bool save = b[i].index == 3;
      if (save) pixelButton(c, b[i], true);
      centered(c, &RuneBold22, labels[b[i].index & 3], b[i].x + b[i].w / 2, b[i].y + b[i].h / 2, save ? PAPER : INK);
      continue;
    }
    if (s.page == Page::Lights && (b[i].action == Action::LightToggle || b[i].action == Action::WarmToggle ||
                                   b[i].action == Action::NightToggle)) {
      const Action a = b[i].action;
      const bool on = a == Action::LightToggle ? s.lightOn : a == Action::WarmToggle ? s.warmth >= 50 : s.nightMode;
      const uint8_t* art = a == Action::LightToggle ? (s.lightOn ? icons::lightbulb : icons::lightbulb_off)
                           : a == Action::WarmToggle ? icons::flame
                                                     : (s.nightMode ? icons::moon : icons::sun);
      pixelButton(c, b[i], on);
      // drawBitmap draws the 1 bits; the art marks ink with 0, so draw the inverse in the needed colour.
      const int ix = b[i].x + (b[i].w - icons::SIZE) / 2, iy = b[i].y + (b[i].h - icons::SIZE) / 2;
      constexpr int stride = (icons::SIZE + 7) / 8;
      for (int yy = 0; yy < icons::SIZE; ++yy)
        for (int xx = 0; xx < icons::SIZE; ++xx)
          if (!(art[yy * stride + xx / 8] & (0x80 >> (xx & 7)))) c.drawPixel(ix + xx, iy + yy, on ? PAPER : INK);
      continue;
    }
    const char* label = settingLabel(s, b[i].action, buf, sizeof(buf));
    if (b[i].action == Action::SelectDevice) label = s.link.saved[b[i].index];
    if (b[i].action == Action::ForgetDevice) {
      const char* address = s.link.saved[b[i].index];
      snprintf(buf, sizeof(buf), "%s %s", strcmp(address, s.forgetAddress) == 0 ? "Tap again to forget" : "Forget",
               address);
      label = buf;
    }
    textAt(c, list ? &Rune22 : &RuneBold22, label, b[i].x + (list ? 6 : 18), b[i].y + b[i].h / 2,
           confirm ? PAPER : INK, -1);
  }
}

// Enhanced Open networks encrypt traffic but take no password.
bool needsPassword(const wifilab::Net& net) { return !net.open && strcmp(net.security, "Enh. Open") != 0; }

// The bar along the bottom: equal cells split by thin rules, Back on the left.
void drawBar(GFXcanvas1& c, const Button* b, int n, const Geo& g, bool scanning) {
  const int top = barTop(g);
  c.fillRect(0, top, g.w, 2, INK);
  for (int i = 1; i < n; ++i) {
    const Button& k = b[i];
    if (k.y != top) continue;
    if (k.x) c.drawFastVLine(k.x, top, kBarH, INK);
    const int cx = k.x + k.w / 2, cy = k.y + k.h / 2;
    switch (k.action) {
      case Action::LabBack: centered(c, &RuneBold22, "Back", cx, cy); break;
      case Action::LabScan: centered(c, &RuneBold22, scanning ? "Stop" : "Scan", cx, cy); break;
      case Action::WifiScan: centered(c, &RuneBold22, scanning ? "..." : "Scan", cx, cy); break;
      case Action::LabPrev:
      case Action::WifiPrev:
      case Action::LabLinesPrev: keyIcon(c, cx, cy, kb::Icon::Left, INK); break;
      case Action::LabNext:
      case Action::WifiNext:
      case Action::LabLinesNext: keyIcon(c, cx, cy, kb::Icon::Right, INK); break;
      default: break;
    }
  }
}

// Labs, either tab: short rows, strongest first, the whole row opens its details.
void drawLabs(GFXcanvas1& c, const State& s, const Views& views, const Button* b, int n, const Geo& g) {
  const lab::View& lv = views.bt;
  const wifilab::View& wv = views.wifi;
  const bool bt = s.page == Page::Lab;
  const bool scanning = bt ? lv.scanning : wv.scanning;
  const int count = bt ? lv.count : wv.count;
  char buf[72];
  for (int i = 1; i < n; ++i) {
    const Button& k = b[i];
    const int cx = k.x + k.w / 2, cy = k.y + k.h / 2;
    if (k.action == Action::OpenLab || k.action == Action::OpenWifi) {
      const bool on = (k.action == Action::OpenLab) == bt;
      if (on) c.fillRect(k.x, k.y, k.w, k.h, INK);
      centered(c, &RuneBold22, k.action == Action::OpenLab ? "Bluetooth" : "Wi-Fi", cx, cy, on ? PAPER : INK);
      c.drawFastHLine(k.x, k.y + k.h - 1, k.w, INK);
    } else if (k.action == Action::BluetoothToggle || k.action == Action::WifiToggle) {
      centered(c, &Rune22, bt ? "Bluetooth is off." : "Wi-Fi is off.", g.w / 2, k.y - 36);
      pixelButton(c, k, false);
      centered(c, &RuneBold22, bt ? "Turn on Bluetooth" : "Turn on Wi-Fi", cx, cy);
    } else if (k.action == Action::LabDevice || k.action == Action::WifiNet) {
      const int rssi = bt ? lv.dev[k.index].rssi : wv.nets[k.index].rssi;
      const char* can = bt ? (lv.dev[k.index].connectable ? "can connect" : "broadcast only")
                           : (needsPassword(wv.nets[k.index]) ? "password" : "open");
      snprintf(buf, sizeof(buf), "%s", bt ? lv.dev[k.index].name : wv.nets[k.index].ssid);
      fitText(c, &RuneBold22, buf, k.w - 2 * SIDE - 50);
      textAt(c, &RuneBold22, buf, SIDE, cy - 15, INK, -1);
      snprintf(buf, sizeof(buf), "%s, %s", signalLabel(rssi), can);
      textAt(c, &Rune22, buf, SIDE, cy + 15, INK, -1);
      signalBars(c, k.w - SIDE - 30, cy + 11, rssi, INK);
      c.drawFastHLine(0, k.y + k.h - 1, g.w, INK);
    }
  }
  drawBar(c, b, n, g, scanning);
  if (bt ? s.bluetoothOff : s.wifiOff) return;
  const int per = labRowsPerPage(s), pages = count ? (count + per - 1) / per : 1;
  const int y = g.headerH + kTabH + kStatusH / 2;
  const char* status = bt ? lv.status : wv.status;
  if (scanning) snprintf(buf, sizeof(buf), count ? "Scanning... %d so far" : "Scanning...", count);
  else if (count) snprintf(buf, sizeof(buf), "%d found, strongest first", count);
  else snprintf(buf, sizeof(buf), "%s", status[0] ? status : "Tap Scan to look around");
  textAt(c, &Rune22, buf, SIDE, y, INK, -1);
  snprintf(buf, sizeof(buf), "%d of %d", (bt ? s.labPage : s.wifiPage) + 1, pages);
  textAt(c, &Rune22, buf, g.w - SIDE, y, INK, 1);
  c.drawFastHLine(0, g.headerH + kTabH + kStatusH - 1, g.w, INK);
}

void fact(GFXcanvas1& c, const Geo& g, int row, const char* label, const char* value) {
  const int y = g.headerH + 8 + row * kFactH;
  textAt(c, &Rune22, label, SIDE, y + kFactH / 2, INK, -1);
  textAt(c, &Rune22, value, g.w - SIDE, y + kFactH / 2, INK, 1);
  c.drawFastHLine(SIDE, y + kFactH - 1, g.w - 2 * SIDE, INK);
}

// One Bluetooth device: plain facts first; codes and letters only behind "Technical details".
void drawLabDevice(GFXcanvas1& c, const State& s, const lab::View& lv, const Button* b, int n, const Geo& g) {
  drawBar(c, b, n, g, false);
  const int sel = selectedDevice(s, lv);
  if (sel < 0) {
    centered(c, &Rune22, "It is no longer in the list.", g.w / 2, g.h / 2);
    return;
  }
  const lab::Device& d = lv.dev[sel];
  const bool here = strcmp(lv.connAddr, d.addr) == 0;
  const bool connected = here && lv.conn == lab::Conn::Connected;
  const bool connecting = here && lv.conn == lab::Conn::Connecting;
  char buf[64];

  if (s.labTech) {
    int y = g.headerH + 26;
    if (!connected) {
      snprintf(buf, sizeof(buf), "%d dBm (closer to 0 is stronger)", d.rssi);
      fact(c, g, 0, "Signal", buf);
      fact(c, g, 1, "Address", d.addr);
      fact(c, g, 2, "Address type", d.addrType == 0 ? "Public" : "Random");
      centered(c, &Rune22, d.connectable ? "Connect first to list its services." : "It only broadcasts.", g.w / 2,
               g.headerH + 8 + 3 * kFactH + 44);
      return;
    }
    // Services and characteristics (R read, W write, w write-no-reply, N notify, I indicate).
    textAt(c, &Rune22, "R read   W write   w write, no reply", SIDE, y, INK, -1);
    textAt(c, &Rune22, "N updates   I confirmed updates", SIDE, y + 26, INK, -1);
    y += 64;
    const int per = labLinesPerPage(s), first = s.labLinePage * per;
    for (int i = 0; i < per && first + i < lv.lineCount; ++i) {
      const lab::Line& ln = lv.lines[first + i];
      textAt(c, ln.service ? &RuneBold22 : &Rune22, ln.text, ln.service ? SIDE : SIDE + 24, y + i * 32, INK, -1);
    }
    if (!lv.lineCount) centered(c, &Rune22, "No services found.", g.w / 2, y + 30);
    return;
  }

  const int signal = connected ? lv.connRssi : d.rssi;
  snprintf(buf, sizeof(buf), "%s (%d dBm)", signalLabel(signal), signal);
  fact(c, g, 0, "Signal", buf);
  fact(c, g, 1, "Can connect", d.connectable ? "Yes" : "No, it only broadcasts");
  fact(c, g, 2, "Address", d.addr);
  int y = detailButtonsTop(g);
  for (int i = 1; i < n; ++i) {
    const Button& k = b[i];
    const int cx = k.x + k.w / 2, cy = k.y + k.h / 2;
    if (k.action == Action::LabConnect) {
      pixelButton(c, k, connected);
      centered(c, &RuneBold22, connected ? "Disconnect" : connecting ? "Connecting..." : "Connect and look inside", cx, cy,
               connected ? PAPER : INK);
      y = k.y + k.h + 14;
    } else if (k.action == Action::LabTech) {
      pixelButton(c, k, false);
      centered(c, &RuneBold22, "Technical details", cx, cy);
    }
  }
  if (!d.connectable) return;
  if (land(s)) y = detailButtonsTop(g) + 70;
  textAt(c, &RuneBold22, "What it offers", SIDE, y + 14, INK, -1);
  y += 48;
  if (!connected) {
    const bool failed = here && lv.conn == lab::Conn::Failed;
    textAt(c, &Rune22, failed ? "It did not let us connect. Try again." : "Shown here after you connect,", SIDE, y, INK, -1);
    if (!failed) textAt(c, &Rune22, "in plain names like Battery.", SIDE, y + 30, INK, -1);
    return;
  }
  // Named services only, two columns; numbers without a name are counted.
  const int bottom = land(s) ? barTop(g) : barTop(g) - 72 - 16;
  const int rows = (bottom - y - 20) / 30;
  int shown = 0, unnamed = 0;
  for (int i = 0; i < lv.lineCount; ++i) {
    if (!lv.lines[i].service) continue;
    const char* space = strchr(lv.lines[i].text, ' ');
    const bool custom = strstr(lv.lines[i].text, "(custom)") != nullptr;
    if (!space || custom || shown >= 2 * rows) {
      ++unnamed;
      continue;
    }
    snprintf(buf, sizeof(buf), "%s", space + 1);
    fitText(c, &Rune22, buf, g.w / 2 - SIDE - 10);
    textAt(c, &Rune22, buf, shown % 2 ? g.w / 2 + 5 : SIDE, y + (shown / 2) * 30, INK, -1);
    ++shown;
  }
  if (unnamed || !shown) {
    if (!lv.lineCount) snprintf(buf, sizeof(buf), "Nothing it wants to share.");
    else snprintf(buf, sizeof(buf), shown ? "and %d more" : "%d private services", unnamed);
    textAt(c, &Rune22, buf, SIDE, y + ((shown + 1) / 2) * 30, INK, -1);
  }
}

// One Wi-Fi network. Information only: Tools never joins a network.
void drawWifiNet(GFXcanvas1& c, const State& s, const wifilab::View& wv, const Button* b, int n, const Geo& g) {
  drawBar(c, b, n, g, false);
  const int sel = selectedNet(s, wv);
  if (sel < 0) {
    centered(c, &Rune22, "It is no longer in the list.", g.w / 2, g.h / 2);
    return;
  }
  const wifilab::Net& net = wv.nets[sel];
  char buf[48];
  if (s.labTech) {
    fact(c, g, 0, "Security", net.security);
    snprintf(buf, sizeof(buf), "%u (2.4 GHz)", net.channel);
    fact(c, g, 1, "Channel", buf);
    fact(c, g, 2, "Access point", net.bssid);
    return;
  }
  snprintf(buf, sizeof(buf), "%s (%d dBm)", signalLabel(net.rssi), net.rssi);
  fact(c, g, 0, "Signal", buf);
  fact(c, g, 1, "Password", needsPassword(net) ? "Needed" : "Not needed, it is open");
  const bool weak = strncmp(net.security, "WEP", 3) == 0 || strcmp(net.security, "WPA (old)") == 0;
  fact(c, g, 2, "Encrypted", net.open ? "No, anyone can listen in" : weak ? "Weakly, old method" : "Yes");
  for (int i = 1; i < n; ++i) {
    if (b[i].action != Action::LabTech) continue;
    pixelButton(c, b[i], false);
    centered(c, &RuneBold22, "Technical details", b[i].x + b[i].w / 2, b[i].y + b[i].h / 2);
  }
}

// Wireless: the radio switches as rows, then both Labs as tiles.
void drawWireless(GFXcanvas1& c, const State& s, const Button* b, int n, const Geo& g) {
  char buf[48];
  for (int i = 1; i < n; ++i) {
    if (b[i].action == Action::OpenLab) {
      artTile(c, b[i], skerbie::Bluetooth, "Bluetooth Lab");
    } else if (b[i].action == Action::OpenWifi) {
      artTile(c, b[i], skerbie::Wifi, "Wi-Fi Lab");
    } else if (b[i].action != Action::LabBack) {
      listRow(c, b[i], false);
      textAt(c, &Rune22, settingLabel(s, b[i].action, buf, sizeof(buf)), b[i].x + 6, b[i].y + b[i].h / 2, INK, -1);
    }
  }
  drawBar(c, b, n, g, false);
}

// The script being recorded: the last lines that fit, above the buttons.
void drawMacroDraft(GFXcanvas1& c, const MacroView* m, const Geo& g) {
  const int top = g.headerH + 10, bottom = g.kb.y - 72, lineH = 26;
  c.drawRect(SIDE, top, g.w - 2 * SIDE, bottom - top, INK);
  if (!m || !m->draft[0]) {
    textAt(c, &Rune22, "Type keys below to record them.", SIDE + 12, top + 22, INK, -1);
    textAt(c, &Rune22, "Ctrl / Alt / Win work like on a real keyboard.", SIDE + 12, top + 50, INK, -1);
    textAt(c, &Rune22, "Wait adds a half-second pause.", SIDE + 12, top + 78, INK, -1);
    textAt(c, &Rune22, "Or write /macros files on a PC.", SIDE + 12, top + 106, INK, -1);
    return;
  }
  const int rows = (bottom - top - 8) / lineH;
  const char* lines[40];
  int count = 0;
  for (const char* p = m->draft; *p && count < 40;) {
    lines[count++] = p;
    const char* nl = strchr(p, '\n');
    if (!nl) break;
    p = nl + 1;
  }
  const int first = count > rows ? count - rows : 0;
  for (int i = first; i < count; ++i) {
    const char* nl = strchr(lines[i], '\n');
    char line[40];
    const int len = nl ? static_cast<int>(nl - lines[i]) : static_cast<int>(strlen(lines[i]));
    snprintf(line, sizeof(line), "%.*s%s", len > 34 ? 33 : len, lines[i], len > 34 ? "..." : "");
    textAt(c, &Rune22, line, SIDE + 12, top + 18 + (i - first) * lineH, INK, -1);
  }
}

void drawMacros(GFXcanvas1& c, const State& s, const Button* b, int n, const Geo& g, const MacroView* labels) {
  for (int i = 1; i < n; ++i) {
    const Button& k = b[i];
    const int cx = k.x + k.w / 2, cy = k.y + k.h / 2;
    if (k.action == Action::MacroTab) {
      const bool on = s.macroTab == k.index;
      pixelButton(c, k, on);
      centered(c, &RuneBold22, macros::pageName(k.index), cx, cy, on ? PAPER : INK);
    } else if (k.action == Action::MacroEdit) {
      pixelButton(c, k, s.editingMacros);
      centered(c, &RuneBold22, s.editingMacros ? "Done" : "Edit", cx, cy, s.editingMacros ? PAPER : INK);
    } else if (k.action == Action::Macro) {
      pixelButton(c, k, s.editingMacros);
      const char* label = labels ? labels->labels[s.macroTab % 2][k.index % 12] : "";
      if (!label[0]) label = macros::get(s.macroTab, k.index).label;
      char fit[24];
      snprintf(fit, sizeof(fit), "%s", label);
      fitText(c, &Rune22, fit, k.w - 12);  // long script summaries are cut to the tile
      centered(c, &Rune22, fit, cx, cy, s.editingMacros ? PAPER : INK);
    }
  }
  (void)g;
}

}  // namespace

static void renderPage(GFXcanvas1& c, const State& s, const Views& views) {
  const lab::View& lv = views.bt;
  c.fillScreen(PAPER);
  c.setTextWrap(false);
  c.setTextSize(1);
  const Geo g = geo(s);

  if (s.page == Page::Asleep) {
    // The dormant relic in plain black and white. main.cpp shows it in 4 greys where the panel can.
    for (int y = 0; y < g.h; ++y)
      for (int x = 0; x < g.w; ++x) c.drawPixel(x, y, sleepArtLevel(x, y) >= 2 ? PAPER : INK);
    return;
  }
  if (pairingScreen(s)) {
    header(c, s, g, "PAIRING");
    drawPairing(c, s, g);
    return;
  }
  // Labs details carry the device's or network's own name.
  char name[34] = "";
  if (s.page == Page::LabDevice || s.page == Page::WifiNet) {
    const int sel = s.page == Page::LabDevice ? selectedDevice(s, lv) : selectedNet(s, views.wifi);
    if (sel >= 0) {
      snprintf(name, sizeof(name), "%s", s.page == Page::LabDevice ? lv.dev[sel].name : views.wifi.nets[sel].ssid);
      fitText(c, &RuneBold44, name, land(s) ? 260 : g.w - 2 * SIDE - 60);
    }
  }
  header(c, s, g, name[0] ? name : nullptr);
  Button b[MAX_BUTTONS];
  const int n = layout(s, views, b);
  switch (s.page) {
    case Page::Files:
    case Page::Update: {
      if (!views.files) break;
      const auto& files = *views.files;
      const int top = g.headerH + 12;
      if (files.installing) {
        // Writing the Reader: one big status line, no buttons.
        centered(c, &RuneBold22, files.title, g.w / 2, g.h / 2 - 30);
        for (int i = 0; i < files.count; ++i) centered(c, &Rune22, files.rows[i], g.w / 2, g.h / 2 + 10 + i * 30);
        break;
      }
      const int rowH = (g.h - top - 110) / 6;
      textAt(c, &RuneBold22, files.title, SIDE, top + 12, INK, -1);
      for (int i = 0; i < files.count; ++i) {
        const int y = top + 40 + i * rowH;
        textAt(c, &Rune22, files.rows[i], SIDE, y + rowH / 2, INK, -1);
        if (!files.detail) c.drawFastHLine(SIDE, y + rowH - 1, g.w - 2 * SIDE, INK);
      }
      if (s.page == Page::Update && !files.detail)
        centered(c, &Rune22, "Tools updates from the Reader, as before.", g.w / 2, g.h - 88);
      for (int i = 1; i < n; ++i) {
        if (b[i].action == Action::FileRow || b[i].action == Action::UpdateRow) continue;
        char buf[48];
        const bool solid = b[i].action == Action::UpdateConfirm || b[i].action == Action::FileConfirm;
        pixelButton(c, b[i], solid);
        centered(c, &Rune22, settingLabel(s, b[i].action, buf, sizeof(buf)), b[i].x + b[i].w / 2, b[i].y + 25,
                 solid ? PAPER : INK);
      }
      break;
    }
    case Page::Macros: drawMacros(c, s, b, n, g, views.macros); break;
    case Page::MacroEditor: {
      drawSettings(c, s, b, n);
      drawMacroDraft(c, views.macros, g);
      drawKeyboard(c, s, g.kb);
      break;
    }
    case Page::Trackpad: drawPad(c, s, g.pad, true, g); break;
    case Page::Keyboard: drawKeyboard(c, s, g.kb); break;
    case Page::Combo:
      drawPad(c, s, g.pad, false, g);
      drawKeyboard(c, s, g.kb);
      break;
    case Page::Wireless: drawWireless(c, s, b, n, g); break;
    case Page::Devices:
    case Page::Lights:
    case Page::Layouts:
    case Page::Settings: drawSettings(c, s, b, n); break;
    case Page::Lab:
    case Page::WifiLab: drawLabs(c, s, views, b, n, g); break;
    case Page::LabDevice: drawLabDevice(c, s, lv, b, n, g); break;
    case Page::WifiNet: drawWifiNet(c, s, views.wifi, b, n, g); break;
    default: break;
  }
  for (int i = 1; i < n; ++i) {
    const Button& button = b[i];
    if (button.y != 5) continue;
    const bool layoutButton = button.action == Action::OpenLayouts;
    const bool open = s.dropdown == (layoutButton ? Dropdown::Layout : Dropdown::Device);
    pixelButton(c, button, open);
    centered(c, &Rune22, layoutButton ? "Layout v" : "Device v",
             button.x + button.w / 2, button.y + button.h / 2, open ? PAPER : INK);
  }
  if (s.dropdown != Dropdown::None) {
    for (int i = 4; i < n; ++i) {
      const Button& button = b[i];
      c.fillRect(button.x, button.y, button.w, button.h, PAPER);
      c.drawRect(button.x, button.y, button.w, button.h, INK);
      char buf[48];
      const char* label = settingLabel(s, button.action, buf, sizeof(buf));
      if (button.action == Action::SelectDevice) {
        const char* address = s.link.saved[button.index];
        snprintf(buf, sizeof(buf), "%s%s", strcmp(address, s.link.peer) == 0 ? "* " : "", address);
        label = buf;
      } else if (button.action == Action::ForgetDevice) {
        const char* address = s.link.saved[button.index];
        snprintf(buf, sizeof(buf), "%s %s", strcmp(address, s.forgetAddress) == 0 ? "Confirm" : "Forget", address);
        label = buf;
      }
      textAt(c, &Rune22, label, button.x + 12, button.y + button.h / 2, INK, -1);
    }
  }
}

static const skerbie::Art& homeArt(Action a) {
  switch (a) {
    case Action::HomeKeyboard: return skerbie::Keyboard;
    case Action::HomeLayouts: return skerbie::Gamepad;
    case Action::HomeMacros: return skerbie::Macro;
    case Action::HomeWireless: return skerbie::Wireless;
    case Action::HomeSettings: return skerbie::Settings;
    default: return skerbie::SdCard;
  }
}

static void renderHome(GFXcanvas1& c, const State& s) {
  c.fillScreen(PAPER);
  const Geo g = geo(s);
  State menu = s;
  menu.page = Page::Settings;  // a plain (non-input) header
  header(c, menu, g, "TOOLS");
  Button cells[10];
  const int count = homeButtons(s, cells);
  char buf[48];
  for (int i = 0; i < count; ++i) {
    const Button& k = cells[i];
    const char* label = settingLabel(s, k.action, buf, sizeof(buf));
    if (k.action != Action::OpenUpdate && k.action != Action::Reader) {
      artTile(c, k, homeArt(k.action), label);
      continue;
    }
    const bool solid = s.confirming == k.action;
    const uint16_t ink = solid ? PAPER : INK;
    const skerbie::Art& a = k.action == Action::Reader ? skerbie::Books48 : skerbie::SdCard48;
    pixelButton(c, k, solid);
    art(c, a, k.x + 18, k.y + (k.h - a.h) / 2, ink);
    textAt(c, &RuneBold22, label, k.x + 18 + a.w + 18, k.y + k.h / 2, ink, -1);
  }
}

uint8_t sleepArtLevel(int x, int y) {
  if (x < 0 || y < 0 || x >= skerbie::kRelicW || y >= skerbie::kRelicH) return 0;
  const int i = y * (skerbie::kRelicW / 8) + (x >> 3);
  const uint8_t bit = 0x80 >> (x & 7);
  return (skerbie::kRelicHigh[i] & bit ? 2 : 0) + (skerbie::kRelicLow[i] & bit ? 1 : 0);
}

void render(GFXcanvas1& c, const State& s, const Views& views) {
  if (s.homeMenu && s.page != Page::Asleep) {
    c.setTextWrap(false);
    c.setTextSize(1);
    renderHome(c, s);
    return;
  }
  renderPage(c, s, views);
}
}  // namespace ui
