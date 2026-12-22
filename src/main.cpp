// X4 Pro Controller — turns the Xteink X4 Pro into a Bluetooth trackpad and
// keyboard (plus a Bluetooth Lab), in the Skerb Reader look.
//
// Threads: the main loop owns touch, buttons, and Bluetooth reports; a separate
// UI task owns the e-ink panel, so a ~0.3-0.6 s screen refresh never stalls
// the pointer.

#include <Adafruit_GFX.h>
#include <Arduino.h>
#include <BatteryMonitor.h>
#include <BoardConfig.h>
#include <EInkDisplay.h>
#include <InputManager.h>
#include <PowerManager.h>
#include <Preferences.h>
#include <SDCardManager.h>
#include <XteinkDetect.h>
 #include <algorithm>
#include <esp_ota_ops.h>
#include <new>
#include <esp_sleep.h>

#include "BleHid.h"
#include "Keyboard.h"
#include "Lab.h"
#include "MacroScript.h"
#include "Macros.h"
#include "WifiLab.h"
#include "Trackpad.h"
#include "Ui.h"

// Board tag in CrossInk's format. CrossInk's "SD Card Firmware Update" accepts
// untagged images too; the tag makes it refuse this file on any other board.
extern "C" __attribute__((used)) const char kBoardTag[] = "CROSSPOINT-BOARD-V1:x4pro;";

namespace {

// ------------------------------------------------------------- hardware --
const auto& kPins = BoardConfig::XTEINK_X4_PRO.display;
EInkDisplay display(kPins.sclk, kPins.mosi, kPins.cs, kPins.dc, kPins.rst, kPins.busy);
InputManager input;
BatteryMonitor batteryMon;
Preferences prefs;

constexpr int LIGHT_COOL = 8, LIGHT_WARM = 9;  // frontlight PWM channels (confirmed pins)

constexpr uint32_t SLEEP_IDLE_CONNECTED_MS = 20UL * 60 * 1000;
constexpr uint32_t SLEEP_IDLE_ALONE_MS = 5UL * 60 * 1000;
constexpr uint32_t POWER_HOLD_MS = 1500;
constexpr uint32_t HOME_DRAG_MS = 250;
constexpr int TAP_SLOP = 40;

// ------------------------------------------------------------ UI thread --
SemaphoreHandle_t uiLock;
TaskHandle_t uiTaskHandle;
ui::State uiState;          // guarded by uiLock
uint32_t uiStateGen = 0;    // bumps on every change
volatile bool uiIdle = true;
volatile uint32_t uiDrawnGen = 0;
GFXcanvas1* canvas = nullptr;
lab::View labView;         // the UI task's copies, refreshed before each draw
wifilab::View wifiView;

// Canvas rotation per orientation. Portrait matches CrossInk's "Portrait".
uint8_t rotationFor(uint8_t orient) { return orient == ui::INVERTED ? 1 : orient == ui::LANDSCAPE ? 0 : orient == ui::LANDSCAPE_FLIPPED ? 2 : 3; }

ui::FileView fileView, drawnFiles;
ui::MacroView macroView, drawnMacros;  // macro tile labels + editor text, see publishDraft()
void keepToolsAsBootApp();

// One 1-bit pass of the sleep picture into the canvas: a pixel is set where `set` says so for its grey level.
template <typename F>
void drawSleepPass(F&& set) {
  for (int y = 0; y < canvas->height(); ++y)
    for (int x = 0; x < canvas->width(); ++x) canvas->drawPixel(x, y, set(ui::sleepArtLevel(x, y)) ? 1 : 0);
}

// Shows the sleep picture in 4 greys, the same way the Reader shows its sleep pictures. False if this panel can't, with
// nothing drawn yet. The canvas must already have the page's rotation.
bool showSleepArtInGrey() {
  using freeink::GrayscaleMode;
  const auto has = [](GrayscaleMode m) { return display.grayscaleCapabilities(m).supported(); };
  const bool direct = has(GrayscaleMode::Direct);
  const bool absolute = direct || has(GrayscaleMode::Absolute);
  if (!absolute && !has(GrayscaleMode::Overlay)) return false;

  // Direct draws everything from the two grey passes; the others start from a black and white base.
  drawSleepPass([direct](uint8_t level) { return direct || level == 3; });
  display.setFramebuffer(canvas->getBuffer());
  const GrayscaleMode mode =
      direct ? GrayscaleMode::Direct : absolute ? GrayscaleMode::Absolute : GrayscaleMode::Overlay;
  if (!display.displayGrayscaleBase(mode, EInkDisplay::HALF_REFRESH)) return false;

  // Full planes carry every pixel (GrayscaleCapabilities.h); overlay masks mark only the two greys.
  drawSleepPass([absolute](uint8_t level) { return absolute ? (level & 1) != 0 : level == 1; });
  display.copyGrayscaleLsbBuffers(canvas->getBuffer());
  drawSleepPass([absolute](uint8_t level) { return absolute ? level >= 2 : level == 1 || level == 2; });
  display.copyGrayscaleMsbBuffers(canvas->getBuffer());
  display.setFramebuffer(canvas->getBuffer());  // the driver finds the last pass here, as in the Reader
  display.displayGrayBuffer(true);
  return true;
}

void uiTask(void*) {
  uint32_t drawnGen = 0;
  ui::Page drawnPage = ui::Page::Asleep;
  int fastCount = 0;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
    xSemaphoreTake(uiLock, portMAX_DELAY);
    const ui::State s = uiState;
    const uint32_t gen = uiStateGen;
    if ((s.page == ui::Page::Files || s.page == ui::Page::Update) && gen != drawnGen) drawnFiles = fileView;
    if ((s.page == ui::Page::Macros || s.page == ui::Page::MacroEditor) && gen != drawnGen) drawnMacros = macroView;
    xSemaphoreGive(uiLock);
    if (gen == drawnGen) continue;

    uiIdle = false;
    lab::snapshot(labView);
    wifilab::snapshot(wifiView);
    canvas->setRotation(rotationFor(s.orient));
    // The sleep picture is shown as drawn, never flipped by dark mode.
    display.setInverted(s.nightMode && s.page != ui::Page::Asleep);
    if (s.page == ui::Page::Asleep && showSleepArtInGrey()) {
      drawnGen = gen;
      drawnPage = s.page;
      uiDrawnGen = gen;
      uiIdle = true;
      continue;
    }
    ui::render(*canvas, s, ui::Views{labView, wifiView, &drawnFiles, &drawnMacros});
    display.setFramebuffer(canvas->getBuffer());
    // Page changes get a cleaner refresh; small status updates use the fast
    // one, with a periodic cleaner pass to clear e-ink ghosting.
    static uint8_t drawnOrient = 0xFF;
    const bool newPage = s.page != drawnPage || s.orient != drawnOrient;
    drawnOrient = s.orient;
    if (newPage || ++fastCount >= 15 || s.page == ui::Page::Asleep) {
      display.displayBuffer(EInkDisplay::HALF_REFRESH);
      fastCount = 0;
    } else {
      display.displayBuffer(EInkDisplay::FAST_REFRESH);
    }
    drawnGen = gen;
    drawnPage = s.page;
    uiDrawnGen = gen;
    uiIdle = true;
  }
}

template <typename F>
uint32_t editUi(F&& change) {
  xSemaphoreTake(uiLock, portMAX_DELAY);
  change(uiState);
  const uint32_t gen = ++uiStateGen;
  xSemaphoreGive(uiLock);
  xTaskNotifyGive(uiTaskHandle);
  return gen;
}

// Block until the panel shows at least generation `gen` (or `timeoutMs` pass).
void waitDrawn(uint32_t gen, uint32_t timeoutMs = 5000) {
  const uint32_t start = millis();
  while (static_cast<int32_t>(uiDrawnGen - gen) < 0 && millis() - start < timeoutMs) delay(20);
}

ui::State readUi() {
  xSemaphoreTake(uiLock, portMAX_DELAY);
  const ui::State s = uiState;
  xSemaphoreGive(uiLock);
  return s;
}

// ------------------------------------------------------------ settings --
struct Settings {
  uint8_t orient = ui::PORTRAIT;
  uint8_t speed = 2;  // index into ui::kDpiSteps (400 DPI)
  bool acceleration = true;
  bool naturalScroll = true;
  bool tapToClick = true;
  bool mac = false;
  bool lightOn = false;
  uint8_t brightness = 15, warmth = 50;
  bool codePairing = true;
  bool bluetoothOff = false, wifiOff = false, nightMode = false;
} settings;


void loadSettings() {
  prefs.begin("x4ctl", false);
  // Rotate is gone: an old sideways choice broke Home, so Tools always starts in portrait.
  settings.orient = ui::PORTRAIT;
  // Old Slow / Normal / Fast map to 300 / 400 / 600 DPI.
  const uint8_t oldSpeed = prefs.getUChar("speed", 1) % 3;
  settings.speed = prefs.getUChar("dpi", oldSpeed == 0 ? 1 : oldSpeed == 1 ? 2 : 3) % ui::kDpiCount;
  settings.acceleration = prefs.getBool("accel", true);
  settings.naturalScroll = prefs.getBool("natural", true);
  settings.tapToClick = prefs.getBool("tapclick", true);
  settings.mac = prefs.getBool("mac", false);
  const uint8_t previousLight = prefs.getUChar("light", 0);
  settings.lightOn = prefs.getBool("lightOn", previousLight != 0);
  settings.brightness = std::clamp<uint8_t>(prefs.getUChar("brightness", previousLight == 2 ? 31 : 6), 1, 100);
  settings.warmth = std::min<uint8_t>(prefs.getUChar("warmth", 50), 100);
  settings.codePairing = prefs.getBool("codepair", true);
  settings.bluetoothOff = prefs.getBool("btoff", false);
  settings.wifiOff = prefs.getBool("wifioff", false);
  settings.nightMode = prefs.getBool("night", false);
}

void saveSettings() {
  prefs.putUChar("orient", settings.orient);
  prefs.putUChar("dpi", settings.speed);
  prefs.putBool("accel", settings.acceleration);
  prefs.putBool("natural", settings.naturalScroll);
  prefs.putBool("tapclick", settings.tapToClick);
  prefs.putBool("mac", settings.mac);
  prefs.putBool("lightOn", settings.lightOn);
  prefs.putUChar("brightness", settings.brightness);
  prefs.putUChar("warmth", settings.warmth);
  prefs.putBool("codepair", settings.codePairing);
  prefs.putBool("btoff", settings.bluetoothOff);
  prefs.putBool("wifioff", settings.wifiOff);
  prefs.putBool("night", settings.nightMode);
}

// ------------------------------------------------------- reader switch --
// CrossInk / Skerb Reader lives in the other app slot when this firmware was
// installed via the reader's SD-card update. Switching changes which slot boots.
const esp_partition_t* readerPartition() {
  const esp_partition_t* other = esp_ota_get_next_update_partition(nullptr);
  esp_app_desc_t desc;
  if (!other || esp_ota_get_partition_description(other, &desc) != ESP_OK) return nullptr;
  // Every Arduino build reports the same project name, so compare the image
  // hash instead: an identical hash means the other slot is a copy of us.
  if (memcmp(desc.app_elf_sha256, esp_app_get_description()->app_elf_sha256, sizeof(desc.app_elf_sha256)) == 0)
    return nullptr;
  return other;
}

// ------------------------------------------------------- mouse buttons --
// Buttons can be held by a gesture (tap-and-drag) and by physical keys at the
// same time; the host sees the union.
uint8_t gestureHeld = 0, physicalHeld = 0, sentHeld = 0;
void applyHeld() {
  const uint8_t want = gestureHeld | physicalHeld;
  if (want != sentHeld) {
    sentHeld = want;
    ble::mouseHeld(want);
  }
}

struct BleSink : TrackpadSink {
  void move(int dx, int dy) override { ble::mouseMove(dx, dy); }
  void scroll(int v, int h) override { ble::mouseScroll(v, h); }
  void click(uint8_t b) override { ble::mouseClick(b); }
  void setHeld(uint8_t b) override {
    gestureHeld = b;
    applyHeld();
  }
} bleSink;
Trackpad trackpad(bleSink);

// ------------------------------------------------------------- macros --
script::Script draft;    // the macro being recorded in the editor
script::Script running;  // the macro being played
bool recording = false;  // editor open: keys go into `draft`, not to the computer
void publishDraft();

struct KeySink : kb::KeySink {
  void key(uint8_t usage, uint8_t mods) override {
    if (recording) {
      draft.addKey(usage, mods);
      publishDraft();
    } else {
      ble::keyTap(usage, mods);
    }
  }
  void media(uint16_t usage) override {
    if (recording) {
      draft.addMedia(usage);
      publishDraft();
    } else {
      ble::mediaTap(usage);
    }
  }
} keySink;

void publishDraft() {
  static char text[sizeof(ui::MacroView::draft)];
  script::format(draft, text, sizeof(text));
  editUi([](ui::State&) {
    memcpy(macroView.draft, text, sizeof(text));
    macroView.steps = draft.count;
  });
}

// Tile labels: the script's NAME (or a short summary), else the old single-key assignment, else the default.
void loadMacroLabels() {
  ui::MacroView next = macroView;
  const ui::State s = readUi();
  for (int page = 0; page < macros::PAGES; ++page) {
    for (int slot = 0; slot < macros::PER_PAGE; ++slot) {
      char* label = next.labels[page][slot];
      label[0] = 0;
      const script::Load loaded = script::load(page, slot, running);
      if (loaded == script::Load::Ok) {
        script::summary(running, label, sizeof(next.labels[0][0]));
      } else if (loaded == script::Load::Error) {
        snprintf(label, sizeof(next.labels[0][0]), "Card error");
      } else if (const uint16_t assigned = s.assignments[page][slot]) {
        macros::describe(assigned, label, sizeof(next.labels[0][0]));
      }
    }
  }
  running.clear();
  editUi([&](ui::State&) { memcpy(macroView.labels, next.labels, sizeof(next.labels)); });
}

// Macro player: one step at a time from loop(), so the trackpad keeps working while it plays.
int runStep = -1;
uint16_t runChar = 0;
uint32_t runAt = 0;
uint32_t runLink = 0;  // ble::linkGeneration() when the macro started

void startMacro() {
  runStep = (running.count && ble::connected()) ? 0 : -1;
  runChar = 0;
  runAt = millis();
  runLink = ble::linkGeneration();
}

// Stops a playing macro now (host switch, disconnect, radio off): no further step is sent anywhere.
void cancelMacro() {
  runStep = -1;
  runChar = 0;
}

void playMacro(uint32_t now) {
  if (runStep < 0 || static_cast<int32_t>(now - runAt) < 0) return;
  // Bound to the host it started on: any connect, disconnect or switch since then cancels it, even mid-WAIT.
  if (runStep >= running.count || !ble::connected() || ble::linkGeneration() != runLink) {
    cancelMacro();
    return;
  }
  const script::Step& st = running.steps[runStep];
  uint32_t pause = 20;  // between steps, so hosts never drop a key
  switch (st.op) {
    case script::Op::Key: ble::keyTap(static_cast<uint8_t>(st.code), st.mods); break;
    case script::Op::Text: {
      uint8_t usage = 0, mods = 0;
      if (runChar < st.textLen && kb::asciiToHid(running.text[st.textAt + runChar], usage, mods))
        ble::keyTap(usage, mods);
      if (++runChar < st.textLen) {
        runAt = now + 12;
        return;
      }
      runChar = 0;
      break;
    }
    case script::Op::Wait: pause = static_cast<uint32_t>(st.a); break;
    case script::Op::Media: ble::mediaTap(st.code); break;
    case script::Op::Click: ble::mouseClick(static_cast<uint8_t>(st.code)); break;
    case script::Op::Move: ble::mouseMove(st.a, st.b); break;
    case script::Op::Scroll: ble::mouseScroll(st.a, 0); break;
  }
  ++runStep;
  runAt = now + pause;
}
kb::Keyboard keyboard(keySink);

// ---------------------------------------------------------------- input --
enum class Owner : uint8_t { None, Body, Buttons };
Owner owner = Owner::None;
int downX = 0, downY = 0, lastX = 0, lastY = 0;
uint32_t lastActivity = 0;
uint32_t homeDownSince = 0;
bool homeDragging = false;
ui::Page beforeLights = ui::Page::Combo;
bool homeBeforeLights = false;  // the light panel was pulled down over the tile Home
ui::Page lastMode = ui::Page::Combo;  // Trackpad / Keyboard / Combo, for leaving Settings & Lab
uint32_t confirmUntil = 0;
Trackpad::Point lastPad[Trackpad::MAX_POINTS];
uint8_t lastPadCount = 0;

// Scratch copy of the Lab list for the main task (big: keep it off the stack).
lab::View v;

// Pages where the body takes pad / key touches.
bool isInputPage(ui::Page p) { return p == ui::Page::Trackpad || p == ui::Page::Keyboard || p == ui::Page::Combo; }
// The layouts Home cycles through (where Settings / Tools return to).
bool isModePage(ui::Page p) { return isInputPage(p) || p == ui::Page::Macros; }
wifilab::View wv;  // main-task scratch copy

void applyLight(ui::Page page) {
  const int duty = page != ui::Page::Asleep && settings.lightOn ? settings.brightness * 1023 / 100 : 0;
  const int cool = std::min(1023, duty * (100 - settings.warmth) / 50);
  const int warm = std::min(1023, duty * settings.warmth / 50);
  ledcWrite(LIGHT_COOL, cool);
  ledcWrite(LIGHT_WARM, warm);
}

void syncKeyboardToUi() {
  editUi([](ui::State& s) {
    s.kbLayer = keyboard.layer();
    s.kbShift = keyboard.shift();
    s.kbModsOnce = keyboard.modsOnce();
    s.kbModsLocked = keyboard.modsLocked();
  });
}

// Point the keyboard's touch area at wherever this page/orientation draws it.
void placeKeyboard(ui::Page p) {
  ui::State probe = readUi();
  probe.page = p;
  probe.orient = settings.orient;
  const ui::Geo g = ui::geo(probe);
  if (g.kb.w) keyboard.setArea(g.kb.x, g.kb.y, g.kb.w, g.kb.h);
}

// Opens a page; with `home`, the tile Home sits on top of it.
void goPage(ui::Page p, bool home = false) {
  trackpad.reset();
  keyboard.reset();
  owner = Owner::None;
  lastPadCount = 0;
  physicalHeld = 0;
  homeDragging = false;
  applyHeld();
  if (isModePage(p)) lastMode = p;
  recording = p == ui::Page::MacroEditor;
  if (p == ui::Page::Macros) loadMacroLabels();
  placeKeyboard(p);
  editUi([&](ui::State& s) {
    s.page = p;
    s.homeMenu = home;
    s.labTech = false;
    s.dropdown = ui::Dropdown::None;
    s.confirming = ui::Action::None;
  });
  applyLight(p);
}

void goHome() { goPage(lastMode, true); }

void syncSettingsToUi() {
  trackpad.config.speed = ui::kDpiSteps[settings.speed] / ui::kScreenPpi;
  trackpad.config.acceleration = settings.acceleration;
  trackpad.config.naturalScroll = settings.naturalScroll;
  trackpad.config.tapToClick = settings.tapToClick;
  keyboard.setMac(settings.mac);
  editUi([](ui::State& s) {
    s.orient = settings.orient;
    s.speed = settings.speed;
    s.acceleration = settings.acceleration;
    s.naturalScroll = settings.naturalScroll;
    s.tapToClick = settings.tapToClick;
    s.mac = settings.mac;
    s.lightOn = settings.lightOn;
    s.brightness = settings.brightness;
    s.warmth = settings.warmth;
    s.codePairing = settings.codePairing;
    s.bluetoothOff = settings.bluetoothOff;
    s.wifiOff = settings.wifiOff;
    s.nightMode = settings.nightMode;
  });
}

[[noreturn]] void powerOff() {
  trackpad.reset();
  physicalHeld = gestureHeld = 0;
  applyHeld();
  keepToolsAsBootApp();
  if (SdMan.ready()) SdMan.shutdown();
  applyLight(ui::Page::Asleep);
  // Draw the dormant relic (it stays visible: e-ink holds it unpowered). Greys take longer than a normal page.
  waitDrawn(editUi([](ui::State& s) { s.page = ui::Page::Asleep; }), 12000);
  vTaskSuspend(uiTaskHandle);
  display.deepSleep();
  if (!input.prepareForDeepSleep()) Serial.println("[x4c] touch sleep prep failed");
  // Same order CrossInk uses on the X4 Pro: keep the power latch held,
  // cut the touch/SD rails, then wake on the power button.
  for (const int8_t pin : {BoardConfig::ACTIVE.power.latch0, BoardConfig::ACTIVE.power.latch1}) {
    if (pin < 0 || BoardConfig::latchConflictsWithBus(pin)) continue;
    const auto latch = static_cast<gpio_num_t>(pin);
    gpio_hold_dis(latch);
    gpio_set_direction(latch, GPIO_MODE_OUTPUT);
    gpio_set_level(latch, 1);
    gpio_hold_en(latch);
  }
  freeink::PowerManager::powerDownRailsForSleep();
  freeink::PowerManager::waitForPowerButtonRelease();
  esp_sleep_config_gpio_isolate();
  freeink::PowerManager::armPowerButtonWakeup();
  gpio_deep_sleep_hold_en();
  esp_deep_sleep_start();
  for (;;) {}
}

// Make sure a wake from sleep (or any reset) comes back into Tools, never the Reader.
void keepToolsAsBootApp() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  const esp_partition_t* boot = esp_ota_get_boot_partition();
  if (running && boot != running && esp_ota_set_boot_partition(running) != ESP_OK)
    Serial.println("[x4c] could not keep Tools as the boot app");
}

// Leave a one-shot note for the Reader (NVS is shared by both apps) to start on its update screen.
// Same names in skerb-reader src/network/ToolsSlot.cpp (consumeUpdateRequest).
void requestReaderUpdateScreen() {
  Preferences handoff;
  if (!handoff.begin("skerb", false)) {
    Serial.println("[x4c] could not leave the update request");
    return;
  }
  handoff.putUChar("checkUpdates", 1);
  handoff.end();
}

void openReader(bool forUpdates = false) {
  const esp_partition_t* reader = readerPartition();
  if (!reader) return;
  if (SdMan.ready() && !SdMan.shutdown()) return;
  if (esp_ota_set_boot_partition(reader) != ESP_OK) return;
  if (forUpdates) requestReaderUpdateScreen();
  // Switch fast: no goodbye screen. Only wait for a refresh already in progress to finish.
  for (int i = 0; i < 150 && !uiIdle; ++i) delay(10);
  vTaskSuspend(uiTaskHandle);
  esp_restart();
}

bool needsConfirm(ui::Action a) { return a == ui::Action::Forget || a == ui::Action::Reader; }

void changed() {
  saveSettings();
  syncSettingsToUi();
}

// Find a device in the Lab list by address.
bool labDevice(const char* addr, lab::Device& out) {
  lab::snapshot(v);
  for (int i = 0; i < v.count; ++i)
    if (strcmp(v.dev[i].addr, addr) == 0) {
      out = v.dev[i];
      return true;
    }
  return false;
}

void labPageStep(int dir) {
  lab::snapshot(v);
  editUi([&](ui::State& st) {
    const int per = ui::labRowsPerPage(st), pages = v.count ? (v.count + per - 1) / per : 1;
    st.labPage = static_cast<uint8_t>((st.labPage + pages + dir) % pages);
  });
}

void labLinesStep(int dir) {
  lab::snapshot(v);
  editUi([&](ui::State& st) {
    const int per = ui::labLinesPerPage(st), pages = v.lineCount ? (v.lineCount + per - 1) / per : 1;
    st.labLinePage = static_cast<uint8_t>((st.labLinePage + pages + dir) % pages);
  });
}

void wifiPageStep(int dir) {
  wifilab::snapshot(wv);
  editUi([&](ui::State& st) {
    const int per = ui::wifiRowsPerPage(st), pages = wv.count ? (wv.count + per - 1) / per : 1;
    st.wifiPage = static_cast<uint8_t>((st.wifiPage + pages + dir) % pages);
  });
}

void scanBluetooth() {
  if (settings.bluetoothOff) return;
  lab::scan(10);
  editUi([](ui::State& st) { st.labPage = 0; });
}

void scanWifi() {
  if (settings.wifiOff) return;
  wifilab::scan();
  editUi([](ui::State& st) { st.wifiPage = 0; });
}

// Back, one step: technical details > details > the list > Wireless > Home. False if `s` is on none of those pages.
bool labsBack(const ui::State& s) {
  if (s.labTech && (s.page == ui::Page::LabDevice || s.page == ui::Page::WifiNet)) {
    editUi([](ui::State& st) { st.labTech = false; });
    return true;
  }
  switch (s.page) {
    case ui::Page::LabDevice:
      lab::disconnect();
      goPage(ui::Page::Lab);
      return true;
    case ui::Page::WifiNet: goPage(ui::Page::WifiLab); return true;
    case ui::Page::Lab:
      lab::stopScan();
      goPage(ui::Page::Wireless);
      return true;
    case ui::Page::WifiLab: goPage(ui::Page::Wireless); return true;
    case ui::Page::Wireless: goHome(); return true;
    default: return false;
  }
}

void syncRadioSettings() {
  if (settings.bluetoothOff) {
    lab::stopScan();
    lab::disconnect();
    ble::disconnect();
  }
  if (settings.wifiOff) wifilab::stop();
  changed();
}

void editLight(const ui::Button& button, const int x, const int step) {
  using ui::Action;
  const auto level = [&](int current, const Action down, const Action slider) {
    if (button.action == slider) {
      return std::clamp((x - button.x) * 100 / (button.w - 1), 0, 100);
    }
    return std::clamp(current + (button.action == down ? -step : step), 0, 100);
  };
  const bool brightness = button.action == Action::BrightnessDown || button.action == Action::BrightnessUp ||
                          button.action == Action::BrightnessSlider;
  if (brightness) {
    const int value = level(settings.lightOn ? settings.brightness : 0, Action::BrightnessDown,
                            Action::BrightnessSlider);
    settings.lightOn = value > 0;
    if (value) settings.brightness = value;
  } else {
    settings.warmth = level(settings.warmth, Action::WarmthDown, Action::WarmthSlider);
  }
  applyLight(ui::Page::Lights);
  editUi([](ui::State& s) {
    s.lightOn = settings.lightOn;
    s.brightness = settings.brightness;
    s.warmth = settings.warmth;
  });
}

bool lightSlider(ui::Action action) {
  return action == ui::Action::BrightnessSlider || action == ui::Action::WarmthSlider;
}

bool lightStepButton(ui::Action action) {
  using ui::Action;
  return action == Action::BrightnessDown || action == Action::BrightnessUp ||
         action == Action::WarmthDown || action == Action::WarmthUp;
}

namespace files {
String folder = "/";
String paths[6], selected;
uint32_t offset = 0;
bool more = false;
uint64_t selectedSize = 0;
char name[1024];
ui::FileView next;

void publish() {
  editUi([](ui::State&) { fileView = next; });
}

void list() {
  selected = "";
  next = {};
  more = false;
  snprintf(next.title, sizeof(next.title), "Page %lu   %.26s", (unsigned long)(offset / 6 + 1), folder.c_str());
  if (!SdMan.begin()) {
    strcpy(next.title, "Card unavailable. Tap Refresh.");
    publish();
    return;
  }
  FsFile dir = SdMan.open(folder.c_str());
  if (!dir || !dir.isDir()) {
    dir.close();
    strcpy(next.title, "Cannot open folder");
    publish();
    return;
  }
  FsFile entry;
  uint32_t index = 0;
  while (entry.openNext(&dir, O_RDONLY)) {
    const bool valid = entry.getName(name, sizeof(name)) && name[0] &&
                       strcmp(name, ".") && strcmp(name, "..") && !strchr(name, '/');
    const bool directory = entry.isDir();
    entry.close();
    if (!valid || index++ < offset) continue;
    if (next.count == 6) {
      more = true;
      break;
    }
    const int row = next.count++;
    paths[row] = folder + (folder == "/" ? "" : "/") + name;
    snprintf(next.rows[row], sizeof(next.rows[row]), "%s%.34s", directory ? "> " : "", name);
  }
  dir.close();
  if (!next.count) strcpy(next.title, offset ? "End of folder" : "Empty folder");
  publish();
}

void handle(ui::Action action, unsigned row) {
  using ui::Action;
  if (action == Action::OpenFiles) {
    folder = "/";
    offset = 0;
    list();
    goPage(ui::Page::Files);
  } else if (action == Action::FileUp) {
    if (!selected.length()) {
      if (folder == "/") {
        goHome();
        return;
      }
      folder = folder.substring(0, std::max(1, folder.lastIndexOf('/')));
      offset = 0;
    }
    list();
  } else if (action == Action::FileRefresh) {
    list();
  } else if (action == Action::FileNext && more && !selected.length()) {
    offset += 6;
    list();
  } else if (action == Action::FilePrev && offset && !selected.length()) {
    offset -= 6;
    list();
  } else if (action == Action::FileRow && row < next.count && !selected.length()) {
    FsFile entry = SdMan.open(paths[row].c_str());
    if (!entry) {
      strcpy(next.title, "Cannot open item");
      publish();
      return;
    }
    if (entry.isDir()) {
      entry.close();
      folder = paths[row];
      offset = 0;
      list();
      return;
    }
    selected = paths[row];
    selectedSize = entry.fileSize();
    entry.close();
    next = {};
    next.detail = true;
    snprintf(next.title, sizeof(next.title), "%llu bytes", (unsigned long long)selectedSize);
    for (unsigned i = 0; i < 6 && i * 30 < selected.length(); ++i) {
      snprintf(next.rows[i], sizeof(next.rows[i]), "%.30s", selected.c_str() + i * 30);
      ++next.count;
    }
    publish();
  } else if (action == Action::FileDelete && next.detail) {
    next.confirming = true;
    strcpy(next.title, "Permanently delete this file?");
    publish();
  } else if (action == Action::FileConfirm && next.confirming && selected.length()) {
    FsFile entry = SdMan.open(selected.c_str());
    const bool valid = entry && !entry.isDir() && entry.fileSize() == selectedSize;
    entry.close();
    next.confirming = false;
    if (valid && SdMan.remove(selected.c_str())) {
      if (offset) offset -= 6;
      list();
    } else {
      strcpy(next.title, "Delete failed. Go back and refresh.");
      publish();
    }
  }
}
}  // namespace files

// ------------------------------------------------------ SD card update --
// Settings > SD card update: install (or repair) the Skerb Reader from a .bin at the
// card's root. It only ever writes the OTHER app slot, the one the Reader lives in;
// Tools can't overwrite itself while running, and nothing here touches the bootloader
// or the partition table. Tools stays the boot app until the new Reader is fully
// written and verified, so a failed or interrupted install leaves Tools working and
// you can try again. Tools itself still updates from the Reader (/firmware/tools.bin).
namespace update {
String paths[6], selected;
ui::FileView next;
char name[256];
uint8_t buffer[4096];  // static: one flash sector per write, no heap churn
bool openedFromHome = false;  // Back returns to where the button was tapped: Home or Settings

void publish() {
  editUi([](ui::State&) { fileView = next; });
}

bool endsWithBin(const char* n) {
  const size_t len = strlen(n);
  return len > 4 && strcasecmp(n + len - 4, ".bin") == 0;
}

void list() {
  selected = "";
  next = {};
  strcpy(next.title, "Pick a Reader .bin from the card");
  if (!SdMan.begin()) {
    strcpy(next.title, "Card unavailable. Tap Refresh.");
    publish();
    return;
  }
  FsFile dir = SdMan.open("/");
  FsFile entry;
  while (dir && next.count < 6 && entry.openNext(&dir, O_RDONLY)) {
    const bool valid = !entry.isDir() && entry.getName(name, sizeof(name)) && name[0] != '.' && endsWithBin(name);
    entry.close();
    if (!valid) continue;
    const int row = next.count++;
    paths[row] = String("/") + name;
    snprintf(next.rows[row], sizeof(next.rows[row]), "%.40s", name);
  }
  dir.close();
  if (!next.count) strcpy(next.title, "No .bin files at the card's root");
  publish();
}

// Same check the Reader uses (skerb_image::matches): an ESP image whose bytes contain
// the Reader's product string. Catches swapped files, not forged ones.
bool isReaderImage(FsFile& f) {
  // The id is stored XOR-scrambled: if this file held the plain string, the Reader's own
  // check would mistake Tools for a Reader image and refuse /firmware/tools.bin.
  static const uint8_t scrambled[] = {0x19, 0x28, 0x35, 0x29, 0x29, 0x13, 0x34, 0x31, 0x7A, 0x02, 0x6E, 0x7A, 0x0A, 0x28, 0x35};
  constexpr size_t idLen = sizeof(scrambled);
  char id[idLen];
  for (size_t i = 0; i < idLen; ++i) id[i] = static_cast<char>(scrambled[i] ^ 0x5A);
  if (!f.seekSet(0)) return false;
  uint8_t magic = 0;
  if (f.read(&magic, 1) != 1 || magic != 0xE9) return false;
  f.seekSet(0);
  size_t carry = 0;
  for (;;) {
    const int got = f.read(buffer + carry, sizeof(buffer) - carry);
    if (got <= 0) return false;
    const uint8_t* end = buffer + carry + got;
    if (std::search(static_cast<const uint8_t*>(buffer), end, reinterpret_cast<const uint8_t*>(id), reinterpret_cast<const uint8_t*>(id) + idLen) != end)
      return true;
    carry = std::min<size_t>(idLen - 1, carry + got);
    memmove(buffer, end - carry, carry);
  }
}

void pick(unsigned row) {
  if (row >= next.count) return;
  const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
  FsFile f = SdMan.open(paths[row].c_str());
  if (!f || f.isDir()) {
    f.close();
    strcpy(next.title, "Cannot open that file");
    publish();
    return;
  }
  const uint64_t size = f.fileSize();
  const bool reader = isReaderImage(f);
  f.close();
  ui::FileView view;
  view.detail = true;
  snprintf(view.rows[0], sizeof(view.rows[0]), "%.40s", next.rows[row]);
  snprintf(view.rows[1], sizeof(view.rows[1]), "%.2f MB", size / 1048576.0);
  view.count = 2;
  if (!target || size > target->size) {
    strcpy(view.title, "Too big for the Reader slot");
  } else if (!reader) {
    strcpy(view.title, "Not a Skerb Reader file");
    strcpy(view.rows[2], "Only Reader files install here.");
    view.count = 3;
  } else {
    strcpy(view.title, "Skerb Reader file. Install it?");
    strcpy(view.rows[2], "Replaces the Reader. Books stay.");
    view.count = 3;
    view.ready = true;
    selected = paths[row];
  }
  next = view;
  publish();
}

void status(const char* title, const char* line = nullptr) {
  next = {};
  next.installing = true;
  snprintf(next.title, sizeof(next.title), "%s", title);
  if (line) {
    snprintf(next.rows[0], sizeof(next.rows[0]), "%s", line);
    next.count = 1;
  }
  publish();
}

void fail(const char* why, esp_ota_handle_t handle, bool begun) {
  if (begun) esp_ota_abort(handle);
  Serial.printf("[x4c] SD update failed: %s\n", why);
  next = {};
  next.detail = true;
  snprintf(next.title, sizeof(next.title), "Install failed: %s", why);
  strcpy(next.rows[0], "Tools still works. Try again,");
  strcpy(next.rows[1], "or use another .bin.");
  next.count = 2;
  selected = "";
  // The Reader slot may be half written now: hide Switch to Reader until a good install.
  editUi([](ui::State& st) { st.readerAvailable = readerPartition() != nullptr; });
  publish();
}

void install() {
  const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
  esp_ota_handle_t handle = 0;
  if (!target || !selected.length()) return fail("no Reader slot", handle, false);
  FsFile f = SdMan.open(selected.c_str());
  if (!f || f.isDir() || !isReaderImage(f) || !f.seekSet(0)) {
    f.close();
    return fail("file changed", handle, false);
  }
  const uint64_t size = f.fileSize();
  // Radios share the flash cache; stop the scanners so writing doesn't stall them mid-scan.
  lab::stopScan();
  wifilab::stop();
  status("Installing Reader...", "0%  Keep the device on.");
  // Sequential writes erase sector by sector as we go, so there's no long blocking erase.
  if (esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) {
    f.close();
    return fail("could not open slot", handle, false);
  }
  uint64_t written = 0;
  int shown = 0;
  while (written < size) {
    const int got = f.read(buffer, sizeof(buffer));
    if (got <= 0) {
      f.close();
      return fail("card read error", handle, true);
    }
    if (esp_ota_write(handle, buffer, got) != ESP_OK) {
      f.close();
      return fail("flash write error", handle, true);
    }
    written += got;
    const int pct = static_cast<int>(written * 100 / size);
    if (pct >= shown + 10) {
      shown = pct - pct % 10;
      char line[40];
      snprintf(line, sizeof(line), "%d%%  Keep the device on.", shown);
      status("Installing Reader...", line);
    }
    if ((written & 0xFFFF) == 0) delay(1);  // let the idle task run
  }
  f.close();
  // esp_ota_end checks the whole image (headers, checksum, SHA-256) before it counts as installed.
  if (esp_ota_end(handle) != ESP_OK) return fail("image check failed", handle, false);
  if (SdMan.ready() && !SdMan.shutdown()) Serial.println("[x4c] card did not close cleanly");
  if (esp_ota_set_boot_partition(target) != ESP_OK) return fail("could not select Reader", handle, false);
  status("Reader installed.", "Starting the Reader...");
  for (int i = 0; i < 300 && (!uiIdle || readUi().page != ui::Page::Update); ++i) delay(10);
  delay(1500);
  for (int i = 0; i < 300 && !uiIdle; ++i) delay(10);
  vTaskSuspend(uiTaskHandle);
  esp_restart();
}

void handle(ui::Action action, unsigned row) {
  using ui::Action;
  switch (action) {
    case Action::OpenUpdate:
      openedFromHome = readUi().homeMenu;
      list();
      goPage(ui::Page::Update);
      break;
    case Action::UpdateRefresh: list(); break;
    case Action::UpdateBack:
      if (next.detail) list();
      else if (openedFromHome) goHome();
      else goPage(ui::Page::Settings);
      break;
    case Action::UpdateRow: pick(row); break;
    case Action::UpdateInstall:
      if (!next.ready) break;
      next.confirming = true;
      strcpy(next.title, "Tap again to install");
      publish();
      break;
    case Action::UpdateConfirm:
      if (next.ready && next.confirming) install();
      break;
    default: break;
  }
}
}  // namespace update

void runAction(const ui::Button& b) {
  using ui::Action;
  const Action a = b.action;
  if (a >= Action::OpenFiles && a <= Action::FileRefresh) {
    files::handle(a, b.index);
    return;
  }
  if (a >= Action::OpenUpdate && a <= Action::UpdateConfirm) {
    update::handle(a, b.index);
    return;
  }
  const ui::State s = readUi();
  if (needsConfirm(a) && s.confirming != a) {
    confirmUntil = millis() + 4000;
    editUi([&](ui::State& st) { st.confirming = a; });
    return;
  }
  if (s.confirming != Action::None) editUi([](ui::State& st) { st.confirming = Action::None; });

  switch (a) {
    case Action::HomeClose: editUi([](ui::State& st) { st.homeMenu = false; }); break;
    case Action::HomeSettings: goPage(ui::Page::Settings); break;
    case Action::HomeKeyboard: goPage(isInputPage(lastMode) ? lastMode : ui::Page::Combo); break;
    case Action::HomeMacros: goPage(ui::Page::Macros); break;
    case Action::HomeWireless: goPage(ui::Page::Wireless); break;
    case Action::HomeLayouts: goPage(ui::Page::Layouts); break;
    case Action::HomeDevices: goPage(ui::Page::Devices); break;
    case Action::Header:
      if (s.dropdown != ui::Dropdown::None) {
        editUi([](ui::State& st) { st.dropdown = ui::Dropdown::None; });
        break;
      }
      if (s.page == ui::Page::Pairing) {
        ble::stopPairing();
        goPage(lastMode);
        break;
      }
      if (s.page == ui::Page::MacroEditor) {
        goPage(ui::Page::Macros);
        break;
      }
      if (s.page == ui::Page::Lights) { goPage(beforeLights, homeBeforeLights); break; }
      if (labsBack(s)) break;
      // The top bar of a page opened from Home goes back Home; on the keyboard pages it opens Settings.
      if (isModePage(s.page)) goPage(ui::Page::Settings);
      else goHome();
      break;
    case Action::Pair:
      if (settings.bluetoothOff) break;
      if (s.link.pairing) {
        ble::stopPairing();
      } else {
        // Scanning (Bluetooth or Wi-Fi Lab) shares the radio and can make a PC's connection attempt miss.
        lab::stopScan();
        lab::disconnect();
        wifilab::stop();
        ble::startPairing();
        goPage(ui::Page::Pairing);
      }
      break;
    case Action::CloseDropdown:
      editUi([](ui::State& st) { st.dropdown = ui::Dropdown::None; });
      break;
    case Action::OpenDevices:
      editUi([](ui::State& st) {
        st.dropdown = st.dropdown == ui::Dropdown::Device ? ui::Dropdown::None : ui::Dropdown::Device;
        st.managingDevices = false;
        st.forgetAddress[0] = 0;
      });
      break;
    case Action::ManageDevices:
      editUi([](ui::State& st) {
        st.managingDevices = !st.managingDevices;
        st.forgetAddress[0] = 0;
      });
      break;
    case Action::ForgetDevice: {
      if (b.index >= 3 || !s.link.saved[b.index][0]) break;
      const char* address = s.link.saved[b.index];
      if (strcmp(s.forgetAddress, address) == 0) {
        if (!ble::forgetHost(address)) Serial.println("Failed to forget device");
        editUi([](ui::State& st) { st.forgetAddress[0] = 0; });
      } else {
        editUi([&](ui::State& st) { memcpy(st.forgetAddress, address, sizeof(st.forgetAddress)); });
      }
      break;
    }
    case Action::SelectDevice:
      if (!settings.bluetoothOff && b.index < 3) {
        cancelMacro();
        ble::selectHost(s.link.saved[b.index]);
        goPage(lastMode);
      }
      break;
    case Action::Disconnect:
      cancelMacro();
      ble::disconnect();
      break;
    case Action::NightToggle: settings.nightMode = !settings.nightMode; changed(); break;
    case Action::BluetoothToggle:
      settings.bluetoothOff = !settings.bluetoothOff;
      if (settings.bluetoothOff) cancelMacro();
      if (!settings.bluetoothOff) ble::resume();
      syncRadioSettings();
      if (s.page == ui::Page::Lab) scanBluetooth();
      break;
    case Action::WifiToggle:
      settings.wifiOff = !settings.wifiOff;
      syncRadioSettings();
      if (s.page == ui::Page::WifiLab) scanWifi();
      break;
    case Action::GhostToggle: {
      const bool off = !(settings.bluetoothOff && settings.wifiOff);
      settings.bluetoothOff = settings.wifiOff = off;
      if (off) cancelMacro();
      if (!off) ble::resume();
      syncRadioSettings();
      break;
    }
    case Action::OpenLayouts:
      if (isModePage(s.page)) {
        editUi([](ui::State& st) {
          st.dropdown = st.dropdown == ui::Dropdown::Layout ? ui::Dropdown::None : ui::Dropdown::Layout;
        });
      } else {
        goPage(ui::Page::Layouts);
      }
      break;
    case Action::LayoutCombo: goPage(ui::Page::Combo); break;
    case Action::LayoutKeyboard: goPage(ui::Page::Keyboard); break;
    case Action::LayoutTrackpad: goPage(ui::Page::Trackpad); break;
    case Action::LayoutMacros: goPage(ui::Page::Macros); break;
    case Action::CancelPair:
      ble::stopPairing();
      goPage(lastMode);
      break;
    case Action::PairMode:
      settings.codePairing = !settings.codePairing;
      ble::setCodePairing(settings.codePairing);
      if (s.page == ui::Page::Pairing) ble::startPairing();
      changed();
      break;
    case Action::Speed: {
      // Tap the left half for slower, the right half for faster.
      const int step = downX < b.x + b.w / 2 ? -1 : 1;
      settings.speed = static_cast<uint8_t>(std::clamp(settings.speed + step, 0, ui::kDpiCount - 1));
      changed();
      break;
    }
    case Action::Accel: settings.acceleration = !settings.acceleration; changed(); break;
    case Action::ScrollDir: settings.naturalScroll = !settings.naturalScroll; changed(); break;
    case Action::TapClick: settings.tapToClick = !settings.tapToClick; changed(); break;
    case Action::Computer: settings.mac = !settings.mac; changed(); break;
    case Action::Light: goPage(ui::Page::Lights); break;
    case Action::WarmToggle: {
      settings.warmth = settings.warmth >= 50 ? 0 : 100;
      changed();
      applyLight(ui::Page::Lights);
      break;
    }
    case Action::LightToggle:
      settings.lightOn = !settings.lightOn;
      changed();
      applyLight(ui::Page::Lights);
      break;
    case Action::BrightnessDown:
    case Action::BrightnessUp:
    case Action::WarmthDown:
    case Action::WarmthUp:
    case Action::BrightnessSlider:
    case Action::WarmthSlider:
      editLight(b, downX, 1);
      saveSettings();
      break;
    // Labs: opening a tab starts its scan. Tapping the tab you are on does nothing.
    case Action::OpenLab:
      if (s.page == ui::Page::Lab) break;
      goPage(ui::Page::Lab);
      scanBluetooth();
      break;
    case Action::OpenWifi:
      if (s.page == ui::Page::WifiLab) break;
      lab::stopScan();
      goPage(ui::Page::WifiLab);
      scanWifi();
      break;
    case Action::WifiScan: scanWifi(); break;
    case Action::WifiPrev: wifiPageStep(-1); break;
    case Action::WifiNext: wifiPageStep(+1); break;
    case Action::MacroTab: editUi([&](ui::State& st) { st.macroTab = b.index % macros::PAGES; }); break;
    case Action::MacroEdit:
      editUi([](ui::State& st) { st.editingMacros = !st.editingMacros; });
      break;
    case Action::Macro: {
      const auto& defaults = macros::get(s.macroTab, b.index);
      const uint16_t assigned = s.assignments[s.macroTab][b.index];
      const auto chord = assigned ? macros::unpack(assigned) : settings.mac ? defaults.mac : defaults.win;
      if (s.editingMacros) {
        // Start from the saved script, or from the tile's current shortcut.
        if (script::load(s.macroTab, b.index, draft) != script::Load::Ok) {
          draft.clear();
          draft.name[0] = 0;
          draft.addChord(chord.usage, chord.mods);
        }
        editUi([&](ui::State& st) { st.macroSlot = b.index; });
        publishDraft();
        goPage(ui::Page::MacroEditor);
      } else {
        switch (script::load(s.macroTab, b.index, running)) {
          case script::Load::Ok: startMacro(); break;
          case script::Load::Missing: ble::keyTap(chord.usage, chord.mods); break;
          case script::Load::Error:
            // The tile has a script we could not read: send nothing, and show it on the tile.
            Serial.println("[macro] script unreadable, nothing sent");
            loadMacroLabels();
            break;
        }
      }
      break;
    }
    case Action::MacroWait: draft.addWait(500); publishDraft(); break;
    case Action::MacroUndo: draft.undo(); publishDraft(); break;
    case Action::MacroClear: draft.clear(); publishDraft(); break;
    case Action::MacroSave: {
      if (!script::save(s.macroTab, s.macroSlot, draft)) {
        Serial.println("[macro] save failed");
        editUi([](ui::State& st) { st.confirming = ui::Action::None; });
        break;
      }
      // The SD script replaces any older single-key assignment kept in settings.
      char key[12];
      snprintf(key, sizeof(key), "macro%u_%u", s.macroTab, s.macroSlot);
      prefs.putUShort(key, 0);
      editUi([&](ui::State& st) { st.assignments[s.macroTab][s.macroSlot] = 0; });
      goPage(ui::Page::Macros);
      break;
    }
    case Action::Forget: ble::forgetAll(); break;
    case Action::Reader: openReader(); break;
    case Action::CheckUpdates:
      // The Reader owns Wi-Fi sign-in, download checks and installing for both apps. Its "Not now" and Back return here.
      confirmUntil = millis() + 4000;
      waitDrawn(editUi([](ui::State& st) { st.confirming = Action::CheckUpdates; }));
      openReader(true);
      break;
    case Action::PowerOff: powerOff();

    // Bluetooth Lab
    case Action::LabScan: {
      lab::snapshot(v);
      if (v.scanning) lab::stopScan();
      else scanBluetooth();
      break;
    }
    case Action::LabPrev: labPageStep(-1); break;
    case Action::LabNext: labPageStep(+1); break;
    case Action::LabDevice: {
      lab::snapshot(v);
      if (b.index >= v.count) break;
      const lab::Device d = v.dev[b.index];
      editUi([&](ui::State& st) {
        memcpy(st.labSelAddr, d.addr, sizeof(st.labSelAddr));
        st.labLinePage = 0;
      });
      goPage(ui::Page::LabDevice);
      break;
    }
    case Action::WifiNet: {
      wifilab::snapshot(wv);
      if (b.index >= wv.count) break;
      editUi([&](ui::State& st) { memcpy(st.wifiSelBssid, wv.nets[b.index].bssid, sizeof(st.wifiSelBssid)); });
      goPage(ui::Page::WifiNet);
      break;
    }
    case Action::LabTech:
      editUi([](ui::State& st) {
        st.labTech = true;
        st.labLinePage = 0;
      });
      break;
    case Action::LabBack: labsBack(s); break;
    case Action::LabConnect: {
      if (settings.bluetoothOff) break;
      lab::snapshot(v);
      lab::Device d;
      if (!labDevice(s.labSelAddr, d)) break;
      if (strcmp(v.connAddr, d.addr) == 0 && (v.conn == lab::Conn::Connected || v.conn == lab::Conn::Connecting)) {
        lab::disconnect();
      } else if (d.connectable) {
        editUi([](ui::State& st) { st.labLinePage = 0; });
        lab::connect(d);
      }
      break;
    }
    case Action::LabLinesPrev: labLinesStep(-1); break;
    case Action::LabLinesNext: labLinesStep(+1); break;
    default: break;
  }
}

// Map panel coordinates (native 800 x 480 landscape) into the current screen.
inline void toLogical(uint8_t orient, uint16_t px, uint16_t py, int& x, int& y) {
  switch (orient) {
    case ui::INVERTED: x = py; y = 799 - static_cast<int>(px); break;
    case ui::LANDSCAPE: x = px; y = py; break;
    case ui::LANDSCAPE_FLIPPED: x = 799 - static_cast<int>(px); y = 479 - static_cast<int>(py); break;
    default: x = 479 - static_cast<int>(py); y = static_cast<int>(px); break;  // portrait
  }
}

inline bool inside(const ui::Rect& r, int x, int y) { return r.w && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

void handleTouch(uint32_t now, const ui::State& s) {
  static ui::Button heldLight{};
  static uint32_t holdStart = 0, lightRepeat = 0;
  static bool lightAdjusted = false;
  const InputManager::TouchSnapshot snap = input.getTouchSnapshot();
  int xs[InputManager::MAX_TOUCH_CONTACTS], ys[InputManager::MAX_TOUCH_CONTACTS];
  const uint8_t count = snap.count;
  for (uint8_t i = 0; i < count; ++i) toLogical(s.orient, snap.points[i].point.x, snap.points[i].point.y, xs[i], ys[i]);
  if (count) lastActivity = now;

  const ui::Geo g = ui::geo(s);
  const bool pairing = ui::pairingScreen(s);
  if (owner == Owner::None && count) {
    // Decide at touch-down: the input area (pad / keys) or a button.
    downX = lastX = xs[0];
    downY = lastY = ys[0];
    heldLight = {};
    lightAdjusted = false;
    if (s.page == ui::Page::Lights) {
      heldLight = ui::hitTest(s, ui::Views{v, wv}, downX, downY);
      holdStart = lightRepeat = now;
    }
    const bool editorKeys = s.page == ui::Page::MacroEditor && inside(g.kb, downX, downY);
    owner = (!s.homeMenu && (isInputPage(s.page) || editorKeys) && !pairing && s.dropdown == ui::Dropdown::None &&
             downY >= g.headerH) ? Owner::Body : Owner::Buttons;
  }

  if (owner == Owner::Body) {
    // Split fingers by area, so in Combo you can type and point at once.
    // On the Trackpad page the whole body is pad. A finger that slides off the
    // pad stays a pad finger (it doesn't suddenly press a key).
    Trackpad::Point pad[Trackpad::MAX_POINTS];
    kb::Keyboard::Point keys[kb::Keyboard::MAX_POINTS];
    uint8_t np = 0, nk = 0;
    for (uint8_t i = 0; i < count; ++i) {
      const int16_t x = static_cast<int16_t>(xs[i]), y = static_cast<int16_t>(ys[i]);
      bool padFinger = s.page == ui::Page::Trackpad || inside(g.pad, x, y);
      if (!padFinger && g.pad.w && trackpad.active()) {
        for (uint8_t j = 0; j < lastPadCount; ++j) {
          const int dx = x - lastPad[j].x, dy = y - lastPad[j].y;
          if (dx * dx + dy * dy < 90 * 90) padFinger = true;
        }
      }
      if (padFinger) pad[np++] = {x, y};
      else if (inside(g.kb, x, y)) keys[nk++] = {x, y};
    }
    if (g.pad.w || s.page == ui::Page::Trackpad) trackpad.update(now, np, pad);
    if (g.kb.w && keyboard.update(now, nk, keys)) syncKeyboardToUi();
    memcpy(lastPad, pad, sizeof(Trackpad::Point) * np);
    lastPadCount = np;
  } else if (owner == Owner::Buttons) {
    if (count) {
      lastX = xs[0];
      lastY = ys[0];
      if (!s.homeMenu && s.page == ui::Page::Lights && now - lightRepeat >= (lightSlider(heldLight.action) ? 65U : now - holdStart >= 2000 ? 100U : now - holdStart >= 1000 ? 120U : 150U) &&
          (lightSlider(heldLight.action) || (lightStepButton(heldLight.action) && now - holdStart >= 400 &&
           lastX >= heldLight.x && lastX < heldLight.x + heldLight.w &&
           lastY >= heldLight.y && lastY < heldLight.y + heldLight.h))) {
        const uint32_t heldFor = now - holdStart;
        editLight(heldLight, lastX, heldFor >= 2000 ? 5 : heldFor >= 1000 ? 3 : 2);
        lightAdjusted = true;
        lightRepeat = now;
      }
    } else {
      if (lightAdjusted) {
        saveSettings();
        owner = Owner::None;
        return;
      }
      const int dx = lastX - downX, dy = lastY - downY;
      if (downY < g.headerH && dy > 48 && abs(dx) < dy && s.page != ui::Page::Lights) {
        beforeLights = s.page;
        homeBeforeLights = s.homeMenu;
        goPage(ui::Page::Lights);
        return;
      }
      if (!s.homeMenu && s.page == ui::Page::Lights && dy < -48 && abs(dx) < -dy) {
        goPage(beforeLights, homeBeforeLights);
        return;
      }
      if (dx * dx + dy * dy <= TAP_SLOP * TAP_SLOP) {  // a tap, not a swipe
        lab::snapshot(v);
        wifilab::snapshot(wv);
        const ui::Button b = ui::hitTest(s, ui::Views{v, wv, &fileView}, downX, downY);
        if (b.action != ui::Action::None) runAction(b);
      }
    }
  }
  if (!count) owner = Owner::None;
}

void handleButtons(uint32_t now, const ui::State& s) {
  // Physical page keys report as "up" (left key) and "down" (right key).
  const bool leftDown = input.isPressed(InputManager::BTN_UP);
  const bool rightDown = input.isPressed(InputManager::BTN_DOWN);
  const bool leftTap = input.wasPressed(InputManager::BTN_UP), rightTap = input.wasPressed(InputManager::BTN_DOWN);
  if (leftDown || rightDown) lastActivity = now;
  const bool pairing = ui::pairingScreen(s);

  switch (s.page) {
    case ui::Page::Trackpad:
    case ui::Page::Combo:
      // Real clicky mouse buttons: left key = left button, right key = right
      // button, held as long as you hold the key (so you can drag).
      if (s.homeMenu) {
        if (physicalHeld) {
          physicalHeld = 0;
          applyHeld();
        }
      } else if (!pairing) {
        physicalHeld = static_cast<uint8_t>((leftDown ? ble::BTN_LEFT : 0) | (rightDown ? ble::BTN_RIGHT : 0) |
                                            (homeDragging ? ble::BTN_LEFT : 0));
        applyHeld();
      }
      break;
    case ui::Page::Keyboard:
      if (leftTap) keyboard.tapKey(0x2A);   // Backspace
      if (rightTap) keyboard.tapKey(0x28);  // Enter
      break;
    case ui::Page::Macros:
      if (leftTap || rightTap) editUi([](ui::State& st) { st.macroTab = (st.macroTab + 1) % macros::PAGES; });
      break;
    case ui::Page::WifiLab:
      if (leftTap) wifiPageStep(-1);
      if (rightTap) wifiPageStep(+1);
      break;
    case ui::Page::Lab:
      if (leftTap) labPageStep(-1);
      if (rightTap) labPageStep(+1);
      break;
    case ui::Page::LabDevice:
      if (s.labTech && leftTap) labLinesStep(-1);
      if (s.labTech && rightTap) labLinesStep(+1);
      break;
    default:
      break;
  }

  // Home opens controls. Holding it on a trackpad still supports drag lock.
  const bool hasPad = s.page == ui::Page::Trackpad || s.page == ui::Page::Combo;
  if (input.isHomeKeyDown()) {
    lastActivity = now;
    if (!homeDownSince) homeDownSince = now;
    if (hasPad && !homeDragging && now - homeDownSince >= HOME_DRAG_MS) homeDragging = true;
  } else if (homeDownSince) {
    homeDownSince = 0;
    homeDragging = false;
  }
  if (input.wasHomeKeyTapped() && !homeDragging) {
    if (s.page == ui::Page::Pairing) {
      ble::stopPairing();
      goPage(lastMode);
    }
    editUi([](ui::State& st) {
      st.dropdown = ui::Dropdown::None;
      st.confirming = ui::Action::None;
      st.homeMenu = !st.homeMenu;
    });
  }

  // Power: hold to sleep. A short press does nothing, so a bump can't
  // drop the connection mid-use.
  if (input.isPressed(InputManager::BTN_POWER) && input.getPowerButtonHeldTime() >= POWER_HOLD_MS) powerOff();
}

uint32_t lastBatteryRead = 0, lastLinkVersion = ~0u, lastLabVersion = 0, lastLabDraw = 0;

void housekeeping(uint32_t now, const ui::State& s) {
  ble::poll(now);
  lab::poll(now);
  wifilab::poll(now);

  const bool fingerDown = owner == Owner::Body;
  const ble::Status link = ble::status();
  if (s.page == ui::Page::Pairing && link.connected && !fingerDown) goPage(lastMode);
  if (link.version != lastLinkVersion && !fingerDown) {
    // Status changes redraw the header; hold them while a finger is down so a
    // refresh never lands mid-gesture.
    lastLinkVersion = link.version;
    editUi([&](ui::State& st) { st.link = link; });
  }

  // Lab screens follow the scan / connection, at most about once a second.
  if ((s.page == ui::Page::Lab || s.page == ui::Page::LabDevice || s.page == ui::Page::WifiLab ||
       s.page == ui::Page::WifiNet) &&
      now - lastLabDraw >= 1000) {
    const uint32_t lv = lab::version() * 7919u + wifilab::version();
    if (lv != lastLabVersion) {
      lastLabVersion = lv;
      lastLabDraw = now;
      editUi([](ui::State&) {});
    }
  }

  if (s.confirming != ui::Action::None && static_cast<int32_t>(now - confirmUntil) > 0)
    editUi([](ui::State& st) { st.confirming = ui::Action::None; });

  if (!lastBatteryRead || now - lastBatteryRead > 60000) {
    lastBatteryRead = now;
    uint16_t pct;
    if (batteryMon.readPercentageChecked(pct)) {
      ble::setBattery(static_cast<uint8_t>(pct));
      if (static_cast<int>(pct) != s.battery) editUi([&](ui::State& st) { st.battery = pct; });
    }
  }

  const uint32_t idleLimit = link.connected ? SLEEP_IDLE_CONNECTED_MS : SLEEP_IDLE_ALONE_MS;
  if (!link.pairing && now - lastActivity > idleLimit) powerOff();
}

}  // namespace

// Survives a crash reset (not power loss); counts back-to-back crashes for the Reader safety net.
RTC_NOINIT_ATTR uint32_t crashBoots;

void setup() {
  BoardConfig::holdPowerRails();  // GPIO1 high: panel + SD rail on
  Serial.begin(115200);

  freeink::applyXteinkDisplayController();  // SSD1677 / UC8179 / UC8279 by batch
  display.begin();
  input.begin();

  // If CrossInk's bootloader uses app rollback, confirm this image is healthy
  // so the next reboot doesn't fall back to the reader.
  esp_ota_mark_app_valid_cancel_rollback();

  // No hidden key-at-boot jump to the Reader any more (it misfired after sleep and woke the Reader).
  // Switch from Settings > Switch to Reader. Safety net only: if Tools crashes 3 times in a row,
  // boot the Reader so a broken Tools build can never trap the device.
  const esp_reset_reason_t reset = esp_reset_reason();
  const bool crashed = reset == ESP_RST_PANIC || reset == ESP_RST_INT_WDT || reset == ESP_RST_TASK_WDT ||
                       reset == ESP_RST_WDT;
  crashBoots = crashed ? crashBoots + 1 : 0;
  if (crashBoots >= 3) {
    crashBoots = 0;
    if (const esp_partition_t* reader = readerPartition()) {
      Serial.println("[x4c] Tools crashed 3 times: starting the Reader");
      esp_ota_set_boot_partition(reader);
      esp_restart();
    }
  }
  keepToolsAsBootApp();

  ledcAttach(LIGHT_COOL, 25000, 10);
  ledcAttach(LIGHT_WARM, 25000, 10);

  canvas = new GFXcanvas1(EInkDisplay::DISPLAY_WIDTH, EInkDisplay::DISPLAY_HEIGHT);

  loadSettings();
  for (unsigned page = 0; page < macros::PAGES; ++page) {
    for (unsigned slot = 0; slot < macros::PER_PAGE; ++slot) {
      char key[12];
      snprintf(key, sizeof(key), "macro%u_%u", page, slot);
      uiState.assignments[page][slot] = prefs.getUShort(key, 0);
    }
  }
  uiLock = xSemaphoreCreateMutex();
  uiState.readerAvailable = readerPartition() != nullptr;
  uiState.homeMenu = true;  // Tools opens on its tile Home; a page is one tap away
  xTaskCreatePinnedToCore(uiTask, "ui", 10240, nullptr, 1, &uiTaskHandle, 0);
  syncSettingsToUi();

  ble::begin("X4 Pro Controller", settings.codePairing, !settings.bluetoothOff);
  lastActivity = millis();
  placeKeyboard(ui::Page::Combo);
  applyLight(ui::Page::Combo);

  Serial.printf("[x4c] X4 Pro Controller %s (%s) panel=%s reader=%s\n", X4C_FW_VERSION, kBoardTag,
                display.getControllerName() ? display.getControllerName() : "?",
                uiState.readerAvailable ? "yes" : "no");
}

void loop() {
  const uint32_t now = millis();
  input.update();
  const ui::State s = readUi();
  handleTouch(now, s);
  handleButtons(now, s);
  housekeeping(now, s);
  playMacro(now);
  delay(5);
}
