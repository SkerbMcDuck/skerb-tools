#include "BleHid.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#include <esp_random.h>

namespace ble {
namespace {

constexpr uint8_t RID_MOUSE = 1, RID_KEYBOARD = 2, RID_MEDIA = 3;

// Composite report map: mouse (5 buttons, X, Y, wheel, horizontal pan),
// boot-style keyboard (with LED output report), and a 16-bit consumer control.
const uint8_t kReportMap[] = {
    // ---- Mouse, report 1 ----
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, RID_MOUSE, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x95, 0x05, 0x75, 0x01, 0x81, 0x02,  // buttons 1-5
    0x95, 0x01, 0x75, 0x03, 0x81, 0x03,                                                              // padding
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03,
    0x81, 0x06,                                                                                      // X, Y, wheel (relative)
    0x05, 0x0C, 0x0A, 0x38, 0x02, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06,        // AC Pan
    0xC0, 0xC0,
    // ---- Keyboard, report 2 ----
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, RID_KEYBOARD,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,  // modifiers
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,                                                              // reserved
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,                          // LEDs
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01,                                                              // LED padding
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0xA4, 0x05, 0x07, 0x19, 0x00, 0x29, 0xA4, 0x81, 0x00,  // 6 keys, up to F24 and beyond
    0xC0,
    // ---- Consumer control, report 3 ----
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, RID_MEDIA, 0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xC0,
};

NimBLEServer* server = nullptr;
NimBLEHIDDevice* hid = nullptr;
NimBLECharacteristic* mouseIn = nullptr;
NimBLECharacteristic* keyIn = nullptr;
NimBLECharacteristic* mediaIn = nullptr;

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
Status st;                    // guarded by `lock`
volatile bool linkUp = false; // connected AND encrypted
uint16_t connHandle = BLE_HS_CONN_HANDLE_NONE;
uint32_t pairingUntil = 0;
std::string devName;    // 0 = pairing mode off (unless no bonds yet)

// Pending pointer motion, coalesced between reports.
int pendX = 0, pendY = 0, pendWheel = 0, pendPan = 0;
uint8_t heldButtons = 0;
uint32_t lastReportMs = 0;

void bump() { st.version++; }

char selectedHost[18]{};
char previousHost[18]{};
uint32_t switchUntil = 0;

void refreshBondCount() {
  const int count = NimBLEDevice::getNumBonds();
  char saved[3][18]{};
  for (int i = 0; i < count && i < 3; ++i) {
    const std::string address = NimBLEDevice::getBondedAddress(i).toString();
    strncpy(saved[i], address.c_str(), sizeof(saved[i]) - 1);
  }
  portENTER_CRITICAL(&lock);
  st.bonds = static_cast<uint8_t>(count);
  memcpy(st.saved, saved, sizeof(st.saved));
  bump();
  portEXIT_CRITICAL(&lock);
}

bool pairingAllowed() { return st.pairing; }

int8_t clamp8(int v) { return static_cast<int8_t>(v > 127 ? 127 : (v < -127 ? -127 : v)); }

void sendMouse(int dx, int dy, int wheel, int pan) {
  if (!linkUp) return;
  const uint8_t r[5] = {heldButtons, static_cast<uint8_t>(clamp8(dx)), static_cast<uint8_t>(clamp8(dy)),
                        static_cast<uint8_t>(clamp8(wheel)), static_cast<uint8_t>(clamp8(pan))};
  mouseIn->notify(r, sizeof(r), connHandle);
}

// Send queued motion in <=127 steps. Returns once the queue is empty.
void flushMotion() {
  while (pendX || pendY || pendWheel || pendPan) {
    const int8_t x = clamp8(pendX), y = clamp8(pendY), w = clamp8(pendWheel), p = clamp8(pendPan);
    sendMouse(x, y, w, p);
    pendX -= x;
    pendY -= y;
    pendWheel -= w;
    pendPan -= p;
  }
  lastReportMs = millis();
}

volatile bool acceptConnections = true;
// Bumps whenever the routed host can change (connect, disconnect, host switch). Macro playback binds to it so a
// macro started for one host can never finish on another.
volatile uint32_t linkGen = 0;

void setAdvertising() {
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->stop();
  if (!acceptConnections) return;
  adv->setAppearance(0x03C1);  // keyboard, with mouse and media HID reports
  adv->addServiceUUID(hid->getHidService()->getUUID());
  adv->enableScanResponse(true);
  adv->setName(devName);
  adv->start();
}

int bondsAtConnect = 0;

void applySecurity(bool code) {
  // Secure Connections + bonding either way. With a code, the X4 displays a
  // passkey for the host to type (MITM-protected). Without, "Just Works".
  NimBLEDevice::setSecurityAuth(/*bonding*/ true, /*mitm*/ code, /*secure connections*/ true);
  NimBLEDevice::setSecurityIOCap(code ? BLE_HS_IO_DISPLAY_ONLY : BLE_HS_IO_NO_INPUT_OUTPUT);
}

class ServerCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* hostServer, NimBLEConnInfo& info) override {
    if (!acceptConnections) {
      hostServer->disconnect(info.getConnHandle());
      return;
    }
    connHandle = info.getConnHandle();
    ++linkGen;
    bondsAtConnect = NimBLEDevice::getNumBonds();
    // No security request and no speed change here: the host starts pairing
    // itself when it reads the (encrypted) HID reports, and Windows can fail
    // the pairing if the device asks at the same moment.
    Serial.printf("[ble] connect %s (bonds=%d, pairing=%d)\n", info.getAddress().toString().c_str(), bondsAtConnect,
                  st.pairing);
    portENTER_CRITICAL(&lock);
    ++st.attempts;
    st.stage = 1;
    st.reason = 0;
    st.failed = false;
    bump();
    portEXIT_CRITICAL(&lock);
  }

  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int reason) override {
    Serial.printf("[ble] disconnect reason=0x%x\n", reason);
    linkUp = false;
    ++linkGen;
    connHandle = BLE_HS_CONN_HANDLE_NONE;
    portENTER_CRITICAL(&lock);
    st.reason = reason;
    if (st.passkey || (st.pairing && st.stage && !st.connected)) st.failed = true;  // dropped while the code was up: pairing didn't finish
    st.connected = false;
    st.passkey = 0;
    st.peer[0] = 0;
    bump();
    portEXIT_CRITICAL(&lock);
    setAdvertising();
  }

  uint32_t onPassKeyDisplay() override {
    // Outside pairing mode the code is never shown, so the host cannot complete
    // pairing. In pairing mode it goes to the e-ink screen for the user to type.
    const uint32_t code = 100000 + (esp_random() % 900000);
    Serial.printf("[ble] passkey requested (pairing mode %s)\n", pairingAllowed() ? "on: shown" : "off: hidden");
    if (pairingAllowed()) {
      portENTER_CRITICAL(&lock);
      st.passkey = code;
      bump();
      portEXIT_CRITICAL(&lock);
    }
    return code;
  }

  void onAuthenticationComplete(NimBLEConnInfo& info) override {
    portENTER_CRITICAL(&lock);
    st.passkey = 0;
    bump();
    portEXIT_CRITICAL(&lock);
    Serial.printf("[ble] auth complete: encrypted=%d authenticated=%d bonded=%d\n", info.isEncrypted(),
                  info.isAuthenticated(), info.isBonded());
    if (!info.isEncrypted()) {
      portENTER_CRITICAL(&lock);
      st.failed = true;
      st.stage = 2;
      bump();
      portEXIT_CRITICAL(&lock);
      server->disconnect(info.getConnHandle());
      return;
    }
    // A brand-new host bonded outside pairing mode (possible with no-code
    // pairing): undo it. Known hosts reconnecting don't add a bond.
    if (!pairingAllowed() && NimBLEDevice::getNumBonds() > bondsAtConnect) {
      Serial.println("[ble] new host outside pairing mode: rejected");
      NimBLEDevice::deleteBond(info.getIdAddress());
      server->disconnect(info.getConnHandle());
      refreshBondCount();
      return;
    }
    // Now that the link is secure, ask for a 7.5-15 ms interval for a smooth
    // pointer (the host may choose otherwise).
    server->updateConnParams(info.getConnHandle(), 6, 12, 0, 400);
    const std::string addr = info.getIdAddress().toString();
    portENTER_CRITICAL(&lock);
    if (!acceptConnections || (selectedHost[0] && addr != selectedHost)) {
      st.stage = 3; st.failed = true;
      portEXIT_CRITICAL(&lock);
      server->disconnect(info.getConnHandle());
      return;
    }
    st.connected = true;
    st.switching = false;
    strncpy(st.peer, addr.c_str(), sizeof(st.peer) - 1);
    bump();
    portEXIT_CRITICAL(&lock);
    linkUp = true;
    refreshBondCount();
    stopPairing();
  }
};

class OutputCb : public NimBLECharacteristicCallbacks {
  // Keyboard LED report (caps lock etc.). Accepted and ignored.
  void onWrite(NimBLECharacteristic*, NimBLEConnInfo&) override {}
};

ServerCb serverCb;
OutputCb outputCb;

}  // namespace

void setCodePairing(bool on) { applySecurity(on); }

void begin(const char* deviceName, bool codePairing, bool connectable) {
  acceptConnections = connectable;
  devName = deviceName;
  NimBLEDevice::init(devName);
  // +9 dBm: a weak PC adapter (e.g. a desktop with no antenna fitted) must hear the X4 to finish connecting.
  NimBLEDevice::setPower(9);
  applySecurity(codePairing);

  server = NimBLEDevice::createServer();
  server->setCallbacks(&serverCb);
  server->advertiseOnDisconnect(false);

  hid = new NimBLEHIDDevice(server);
  mouseIn = hid->getInputReport(RID_MOUSE);
  keyIn = hid->getInputReport(RID_KEYBOARD);
  mediaIn = hid->getInputReport(RID_MEDIA);
  hid->getOutputReport(RID_KEYBOARD)->setCallbacks(&outputCb);
  hid->setManufacturer("X4 Pro Controller");
  hid->setPnp(0x02, 0x303A, 0x8001, 0x0200);  // version bumped with the report map (F13-F24)  // USB-IF VID source, Espressif VID
  hid->setHidInfo(0x00, 0x02);                // not localized; normally connectable
  hid->setReportMap(const_cast<uint8_t*>(kReportMap), sizeof(kReportMap));
  hid->setBatteryLevel(100);
  hid->startServices();

  refreshBondCount();
  acceptConnections = connectable && st.bonds > 0;
  setAdvertising();
}

Status status() {
  portENTER_CRITICAL(&lock);
  Status copy = st;
  portEXIT_CRITICAL(&lock);
  return copy;
}

void startPairing(uint32_t durationMs) {
  acceptConnections = true;
  switchUntil = 0;
  pairingUntil = durationMs ? millis() + durationMs : 0;
  portENTER_CRITICAL(&lock);
  selectedHost[0] = 0;
  st.switching = false;
  st.failed = false;
  // Keep "Links this session" counting across pairing attempts: 0 after trying means the PC never connected.
  st.stage = 0;
  st.reason = 0;
  st.pairing = true;
  bump();
  portEXIT_CRITICAL(&lock);
  // Publish pairing mode before a disconnect callback can restart advertising.
  const auto handle = connHandle;
  if (handle != BLE_HS_CONN_HANDLE_NONE) {
    server->disconnect(handle);
  } else {
    setAdvertising();
  }
}

void stopPairing() {
  pairingUntil = 0;
  portENTER_CRITICAL(&lock);
  st.pairing = false;
  st.passkey = 0;
  bump();
  portEXIT_CRITICAL(&lock);
}

uint32_t linkGeneration() { return linkGen; }

void resume() {
  acceptConnections = true;
  setAdvertising();
}

void selectHost(const char* address) {
  if (!address || !address[0]) return;
  const Status current = status();
  if (current.connected && !strcmp(current.peer, address)) return;
  acceptConnections = true;
  ++linkGen;
  stopPairing();
  portENTER_CRITICAL(&lock);
  strncpy(previousHost, current.peer, sizeof(previousHost) - 1);
  strncpy(selectedHost, address, sizeof(selectedHost) - 1);
  st.switching = true;
  st.connected = false;
  st.failed = false;
  bump();
  portEXIT_CRITICAL(&lock);
  switchUntil = millis() + 10000;
  if (linkUp) mouseHeld(0);
  linkUp = false;
  pendX = pendY = pendWheel = pendPan = 0;
  const auto handle = connHandle;
  if (handle != BLE_HS_CONN_HANDLE_NONE) server->disconnect(handle);
  else setAdvertising();
}

void disconnect() {
  acceptConnections = false;
  ++linkGen;
  switchUntil = 0;
  portENTER_CRITICAL(&lock);
  selectedHost[0] = 0;
  st.switching = false;
  bump();
  portEXIT_CRITICAL(&lock);
  stopPairing();
  NimBLEDevice::getAdvertising()->stop();
  const auto handle = connHandle;
  if (handle != BLE_HS_CONN_HANDLE_NONE) server->disconnect(handle);
}

bool forgetHost(const char* address) {
  if (!address || !*address) return false;
  const int count = NimBLEDevice::getNumBonds();
  for (int i = 0; i < count; ++i) {
    const auto bonded = NimBLEDevice::getBondedAddress(i);
    if (bonded.toString() != address) continue;
    if (status().peer == std::string(address)) disconnect();
    const bool removed = NimBLEDevice::deleteBond(bonded);
    refreshBondCount();
    return removed;
  }
  return false;
}

void forgetAll() {
  if (connHandle != BLE_HS_CONN_HANDLE_NONE) server->disconnect(connHandle);
  NimBLEDevice::deleteAllBonds();
  refreshBondCount();
  startPairing(0);
}

void poll(uint32_t now) {
  if (switchUntil && static_cast<int32_t>(now - switchUntil) >= 0) {
    switchUntil = 0;
    portENTER_CRITICAL(&lock);
    if (st.switching) {
      strncpy(selectedHost, previousHost, sizeof(selectedHost) - 1);
      st.switching = false;
      st.failed = true;
      bump();
    }
    portEXIT_CRITICAL(&lock);
  }
  if (pairingUntil && static_cast<int32_t>(now - pairingUntil) >= 0 && st.bonds > 0) stopPairing();
  // ~125 reports/s max; the radio link paces the rest.
  if (linkUp && now - lastReportMs >= 8 && (pendX || pendY || pendWheel || pendPan)) flushMotion();
}

bool connected() { return linkUp; }

void mouseMove(int dx, int dy) {
  pendX += dx;
  pendY += dy;
}

void mouseScroll(int v, int h) {
  pendWheel += v;
  pendPan += h;
}

void mouseHeld(uint8_t buttons) {
  flushMotion();
  heldButtons = buttons;
  sendMouse(0, 0, 0, 0);
}

void mouseClick(uint8_t buttons) {
  flushMotion();
  const uint8_t before = heldButtons;
  heldButtons = before | buttons;
  sendMouse(0, 0, 0, 0);
  heldButtons = before;
  sendMouse(0, 0, 0, 0);
}

void keyTap(uint8_t key, uint8_t mods) {
  if (!linkUp) return;
  uint8_t r[8] = {mods, 0, key, 0, 0, 0, 0, 0};
  keyIn->notify(r, sizeof(r), connHandle);
  memset(r, 0, sizeof(r));
  keyIn->notify(r, sizeof(r), connHandle);
}

void mediaTap(uint16_t usage) {
  if (!linkUp) return;
  uint8_t r[2] = {static_cast<uint8_t>(usage & 0xFF), static_cast<uint8_t>(usage >> 8)};
  mediaIn->notify(r, sizeof(r), connHandle);
  r[0] = r[1] = 0;
  mediaIn->notify(r, sizeof(r), connHandle);
}

void setBattery(uint8_t percent) {
  if (hid) hid->setBatteryLevel(percent > 100 ? 100 : percent, linkUp);
}

}  // namespace ble
