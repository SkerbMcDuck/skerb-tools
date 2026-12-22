#pragma once
// Screens in Skerb Style v1: Skerb Rune text, thin 1 px dividers, left-aligned
// list rows without boxes, stepped "pixel" corners kept for physical-style keys,
// and the Skerb eyeball. Portrait (480 x 800) or landscape (800 x 480).

#include <cstdint>

#include "BleHid.h"
#include "LabView.h"
#include "WifiView.h"

class GFXcanvas1;

namespace ui {

enum class Page : uint8_t { Trackpad, Keyboard, Combo, Macros, Settings, Layouts, Lights, Devices, Pairing, Files, MacroEditor, Lab, LabDevice, WifiLab, WifiNet, Asleep, Wireless, Update };
enum class Dropdown : uint8_t { None, Layout, Device };
enum Orient : uint8_t { PORTRAIT = 0, LANDSCAPE = 1, LANDSCAPE_FLIPPED = 2, INVERTED = 3 };

enum class Action : uint8_t {
  None,
  OpenFiles, FileRow, FileUp, FilePrev, FileNext, FileDelete, FileConfirm, FileRefresh,
  CloseDropdown, HomeClose, HomeSettings, HomeDevices, HomeKeyboard, HomeLayouts,
  Header,  // tap on the header bar: Settings (or back, from Settings / Lab)
  Pair, CancelPair, Disconnect, PairMode, Screen, Speed, ScrollDir, TapClick, Computer, Light, Forget, Reader, PowerOff,
  OpenLayouts, LayoutCombo, LayoutKeyboard, LayoutTrackpad, LayoutMacros, OpenDevices, SelectDevice, ManageDevices, ForgetDevice,
  Accel,
  BluetoothToggle, WifiToggle, GhostToggle, NightToggle,
  BrightnessDown, BrightnessSlider, BrightnessUp, WarmthDown, WarmthSlider, WarmthUp, LightToggle, WarmToggle,
  OpenLab, OpenWifi, WifiScan, WifiPrev, WifiNext, MacroTab, Macro,
  MacroEdit, MacroWait, MacroUndo, MacroClear, MacroSave,
  WifiNet, LabScan, LabPrev, LabNext, LabDevice, LabBack, LabConnect, LabTech, LabLinesPrev, LabLinesNext,
  HomeMacros, HomeWireless,
  // SD card update (installs a Reader .bin into the other app slot). Keep these together: main.cpp routes the range.
  OpenUpdate, UpdateRow, UpdateBack, UpdateRefresh, UpdateInstall, UpdateConfirm,
  CheckUpdates,  // wireless update: opens the Reader's update screen, which covers both apps
};

struct State {
  Page page = Page::Combo;
  bool homeMenu = false;
  Dropdown dropdown = Dropdown::None;
  ble::Status link;
  int battery = -1;  // percent, -1 = unknown
  // Settings
  uint8_t orient = PORTRAIT;
  uint8_t speed = 2;  // index into kDpiSteps
  bool acceleration = true;
  bool naturalScroll = true;
  bool tapToClick = true;
  bool mac = false;   // label keys Cmd/Opt instead of Win/Alt
  bool codePairing = true;  // pair with a 6-digit code (vs no code)
  bool lightOn = false;
  uint8_t brightness = 15, warmth = 50;
  bool readerAvailable = false;
  bool bluetoothOff = false, wifiOff = false, nightMode = false;
  int16_t lastKeyX = -1, lastKeyY = -1;
  Action confirming = Action::None;  // destructive button waiting for a 2nd tap
  // Keyboard look
  uint8_t kbLayer = 0, kbShift = 0, kbModsOnce = 0, kbModsLocked = 0;
  // Labs: one screen with a Bluetooth tab (Page::Lab) and a Wi-Fi tab (Page::WifiLab)
  bool labTech = false;     // details page: showing "Technical details"
  uint8_t labPage = 0;      // device list page
  char labSelAddr[18] = {0};  // selected device's address
  uint8_t labLinePage = 0;  // services list page
  uint8_t wifiPage = 0;
  char wifiSelBssid[18] = {0};  // selected network's access point
  // Macro pad
  uint16_t assignments[2][12]{};
  bool managingDevices = false;
  char forgetAddress[18]{};
  uint8_t macroSlot = 0;
  bool editingMacros = false;
  uint8_t macroTab = 0;  // 0 Shortcuts, 1 Custom
};

// Pointer speed like a mouse's DPI: counts per inch of finger travel on the X4 Pro screen (about 217 px per inch).
constexpr uint16_t kDpiSteps[] = {200, 300, 400, 600, 800, 1000, 1200, 1600, 2000, 2400, 3200};
constexpr uint8_t kDpiCount = sizeof(kDpiSteps) / sizeof(kDpiSteps[0]);
constexpr float kScreenPpi = 217.0f;

struct Rect { int16_t x, y, w, h; };

// Where things are for the current page and orientation.
struct Geo {
  int w, h, headerH;
  Rect pad;  // trackpad area (w == 0 if none)
  Rect kb;   // keyboard area (w == 0 if none)
};
Geo geo(const State& s);

struct Button {
  int16_t x, y, w, h;
  Action action;
  uint8_t index;  // LabDevice: which device. WifiNet: which network. Macro: which tile. MacroTab: which tab
};

bool pairingScreen(const State& s);
int labRowsPerPage(const State& s);
int labLinesPerPage(const State& s);
int wifiRowsPerPage(const State& s);

// Everything a screen may show besides State.
struct FileView {
  char title[44]{};
  char rows[6][44]{};
  uint8_t count = 0;
  bool detail = false, confirming = false;
  bool ready = false;       // SD update: the picked file is a Reader image that fits
  bool installing = false;  // SD update: writing, no buttons
};
// Macro tile labels and the editor's script text (owned by the main task, copied for drawing).
struct MacroView {
  char labels[2][12][24]{};
  char draft[700]{};
  uint8_t steps = 0;
};
struct Views {

  const lab::View& bt;
  const wifilab::View& wifi;
  const FileView* files = nullptr;
  const MacroView* macros = nullptr;
};
int layout(const State& s, const Views& v, Button* out);  // max 24
Button hitTest(const State& s, const Views& v, int x, int y);
void render(GFXcanvas1& c, const State& s, const Views& v);  // white = 1, black = 0
uint8_t sleepArtLevel(int x, int y);  // the 480 x 800 sleep picture: 0 black .. 3 white

}  // namespace ui
