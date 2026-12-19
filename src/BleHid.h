#pragma once
// Bluetooth LE HID device: one mouse + keyboard + media-key controller in a
// single pairing. Works with Windows, macOS, Linux, Android, iPadOS, and iPhone
// (iPhone needs AssistiveTouch on to show a pointer).
//
// Security: LE Secure Connections with passkey entry. The 6-digit code only
// ever appears on this device's own screen while pairing mode is on, so a
// stranger nearby cannot pair. Hosts that already paired reconnect silently.

#include <cstdint>

namespace ble {

// HID keyboard usages we use (USB HID Usage Tables, page 0x07).
enum Key : uint8_t {
  KEY_B = 0x05,
  KEY_ESC = 0x29,
  KEY_F5 = 0x3E,
  KEY_RIGHT = 0x4F,
  KEY_LEFT = 0x50,
  KEY_DOWN = 0x51,
  KEY_UP = 0x52,
};
enum Mod : uint8_t { MOD_NONE = 0, MOD_CTRL = 0x01, MOD_SHIFT = 0x02, MOD_ALT = 0x04, MOD_GUI = 0x08 };

// Consumer control usages (page 0x0C).
enum Media : uint16_t {
  MEDIA_NEXT = 0x00B5,
  MEDIA_PREV = 0x00B6,
  MEDIA_PLAY_PAUSE = 0x00CD,
  MEDIA_MUTE = 0x00E2,
  MEDIA_VOL_UP = 0x00E9,
  MEDIA_VOL_DOWN = 0x00EA,
};

// Mouse buttons. 4/5 are the standard "back"/"forward" side buttons.
constexpr uint8_t BTN_LEFT = 0x01, BTN_RIGHT = 0x02, BTN_MIDDLE = 0x04, BTN_BACK = 0x08, BTN_FORWARD = 0x10;

struct Status {
  uint32_t attempts = 0;
  uint8_t stage = 0;
  int reason = 0;
  bool connected = false;
  bool pairing = false;     // accepting new hosts right now
  uint32_t passkey = 0;     // non-zero while a host is waiting for the code
  bool failed = false;      // the last pairing attempt failed (cleared on the next try)
  uint8_t bonds = 0;        // remembered hosts
  char peer[18] = {0};      // Active host identity.
  char saved[3][18] = {};  // Bonded host identities for the device picker.
  bool switching = false;
  uint32_t version = 0;     // bumps on every change, so the UI knows to redraw
};

// codePairing: true = 6-digit code shown on the X4 (protects against
// eavesdroppers while pairing); false = no code ("Just Works"), for hosts that
// won't take a code. Both encrypt the link and only accept new hosts in pairing mode.
void begin(const char* deviceName, bool codePairing, bool connectable = true);
void resume();
void selectHost(const char* address);
void setCodePairing(bool on);
Status status();

// Pairing mode lasts this long, then the device only accepts known hosts.
void startPairing(uint32_t durationMs = 120000);
void stopPairing();
void disconnect();  // Stop reconnect advertising and retain bonds.
bool forgetHost(const char* address);
void forgetAll();
void poll(uint32_t nowMs);  // housekeeping: pairing timeout, report pacing

bool connected();
// Changes on every connect, disconnect or host switch. Compare before sending queued input.
uint32_t linkGeneration();
void mouseMove(int dx, int dy);  // queued and coalesced, sent at the link's pace
void mouseScroll(int vertical, int horizontal);
void mouseHeld(uint8_t buttons);
void mouseClick(uint8_t buttons);
void keyTap(uint8_t key, uint8_t mods = MOD_NONE);
void mediaTap(uint16_t usage);
void setBattery(uint8_t percent);

}  // namespace ble
