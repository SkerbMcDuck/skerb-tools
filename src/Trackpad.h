#pragma once
// Turns raw multi-touch frames into mouse actions. Pure logic: no Arduino or
// BLE code, so it is unit-tested on a PC (test/host/test_trackpad.cpp).
//
// Gestures
//   1 finger move ............ cursor (with pointer acceleration)
//   1 finger tap ............. left click
//   2 finger tap ............. right click
//   3 finger tap ............. middle click
//   1 finger hold (no move) .. right click
//   tap, then touch + move ... drag (left button held until lift)
//   2 finger move ............ scroll (vertical wheel + horizontal pan)

#include <cstdint>

struct TrackpadSink {
  virtual ~TrackpadSink() = default;
  virtual void move(int dx, int dy) = 0;
  virtual void scroll(int vertical, int horizontal) = 0;  // HID sign: +v = up, +h = right
  virtual void click(uint8_t buttonMask) = 0;             // press + release
  virtual void setHeld(uint8_t buttonMask) = 0;           // buttons held down (drag)
};

struct TrackpadConfig {
  float speed = 1.0f;            // counts sent per screen pixel of finger travel (from the DPI setting)
  bool acceleration = true;      // like Windows "Enhance pointer precision"
  bool naturalScroll = true;     // content follows fingers, like a phone
  bool tapToClick = true;        // off: only the physical keys and hold click
  int tapMaxMs = 220;            // longer than this is not a tap
  int tapSlopPx = 14;            // finger may wander this far and still be a tap
  int holdMs = 600;              // stationary hold -> right click
  int dragWindowMs = 280;        // touch within this after a tap starts a drag
  int scrollStepPx = 18;         // finger travel per wheel notch
};

class Trackpad {
 public:
  static constexpr uint8_t LEFT = 0x01, RIGHT = 0x02, MIDDLE = 0x04;
  static constexpr int MAX_POINTS = 4;

  struct Point { int16_t x, y; };

  explicit Trackpad(TrackpadSink& sink) : sink_(sink) {}
  TrackpadConfig config;

  // Feed one frame: contacts currently on the pad (logical px) and a ms clock.
  void update(uint32_t nowMs, uint8_t count, const Point* points);
  // Drop any gesture in progress (page change, sleep). Releases held buttons.
  void reset();
  bool active() const { return down_; }

 private:
  void centroid(uint8_t count, const Point* p, float& cx, float& cy) const;
  void onLift(uint32_t now);

  TrackpadSink& sink_;
  bool down_ = false;
  uint8_t lastCount_ = 0, maxCount_ = 0;
  uint32_t downMs_ = 0, lastMs_ = 0, lastTapMs_ = 0;
  float netX_ = 0, netY_ = 0, lastX_ = 0, lastY_ = 0;
  float accX_ = 0, accY_ = 0, scrollV_ = 0, scrollH_ = 0;
  bool moved_ = false, holdFired_ = false, dragArmed_ = false, dragging_ = false, tapPending_ = false;
};
