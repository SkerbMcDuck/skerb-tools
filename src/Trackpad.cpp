#include "Trackpad.h"

#include <cmath>

void Trackpad::centroid(uint8_t count, const Point* p, float& cx, float& cy) const {
  cx = cy = 0;
  for (uint8_t i = 0; i < count; ++i) {
    cx += p[i].x;
    cy += p[i].y;
  }
  cx /= count;
  cy /= count;
}

void Trackpad::reset() {
  if (dragging_) sink_.setHeld(0);
  down_ = moved_ = holdFired_ = dragArmed_ = dragging_ = tapPending_ = false;
  lastCount_ = maxCount_ = 0;
  accX_ = accY_ = scrollV_ = scrollH_ = 0;
}

void Trackpad::update(uint32_t now, uint8_t count, const Point* points) {
  if (count > MAX_POINTS) count = MAX_POINTS;

  if (count == 0) {
    if (down_) onLift(now);
    return;
  }

  float cx, cy;
  centroid(count, points, cx, cy);

  if (!down_) {
    // Finger down. A touch that lands shortly after a tap arms tap-and-drag.
    down_ = true;
    downMs_ = lastMs_ = now;
    lastX_ = cx;
    lastY_ = cy;
    netX_ = netY_ = 0;
    maxCount_ = lastCount_ = count;
    moved_ = holdFired_ = dragging_ = false;
    dragArmed_ = config.tapToClick && tapPending_ && (now - lastTapMs_) <= static_cast<uint32_t>(config.dragWindowMs) && count == 1;
    tapPending_ = false;
    accX_ = accY_ = scrollV_ = scrollH_ = 0;
    return;
  }

  // Finger count changed: re-anchor so the centroid jump is not read as motion.
  if (count != lastCount_) {
    if (count > maxCount_) maxCount_ = count;
    lastCount_ = count;
    lastX_ = cx;
    lastY_ = cy;
    lastMs_ = now;
    return;
  }

  const float dx = cx - lastX_, dy = cy - lastY_;
  const uint32_t dt = now > lastMs_ ? now - lastMs_ : 1;
  lastX_ = cx;
  lastY_ = cy;
  lastMs_ = now;

  if (!moved_) {
    // Net travel summed frame by frame, so re-anchoring on a finger-count
    // change never counts as movement.
    netX_ += dx;
    netY_ += dy;
    const float tx = netX_, ty = netY_;
    if (tx * tx + ty * ty > static_cast<float>(config.tapSlopPx * config.tapSlopPx)) moved_ = true;
  }

  if (count == 1 && maxCount_ == 1) {
    if (!moved_) {
      if (!holdFired_ && !dragArmed_ && now - downMs_ >= static_cast<uint32_t>(config.holdMs)) {
        holdFired_ = true;
        sink_.click(RIGHT);
      }
      return;
    }
    if (holdFired_) return;  // a hold that turned into motion stays consumed
    if (dragArmed_ && !dragging_) {
      dragging_ = true;
      sink_.setHeld(LEFT);
    }
    // Pointer acceleration: slow moves stay precise, fast flicks travel far.
    const float speed = std::sqrt(dx * dx + dy * dy) / static_cast<float>(dt);  // px per ms
    // Off: fixed DPI, every pixel of finger travel sends the same counts.
    // On: 0.6x for slow, careful moves up to 1.8x for fast flicks.
    const float gain = config.acceleration ? config.speed * (0.6f + 0.8f * std::fmin(speed, 1.5f)) : config.speed;
    accX_ += dx * gain;
    accY_ += dy * gain;
    const int ox = static_cast<int>(accX_), oy = static_cast<int>(accY_);
    if (ox || oy) {
      accX_ -= ox;
      accY_ -= oy;
      sink_.move(ox, oy);
    }
    return;
  }

  if (count == 2 && moved_) {
    // Screen y grows downward. HID wheel +1 scrolls the view up.
    const float sign = config.naturalScroll ? 1.0f : -1.0f;
    scrollV_ += sign * dy / config.scrollStepPx;
    scrollH_ += -sign * dx / config.scrollStepPx;
    const int v = static_cast<int>(scrollV_), h = static_cast<int>(scrollH_);
    if (v || h) {
      scrollV_ -= v;
      scrollH_ -= h;
      sink_.scroll(v, h);
    }
  }
}

void Trackpad::onLift(uint32_t now) {
  // Two-finger taps rarely land together, so they get a little more time.
  const int tapMs = maxCount_ > 1 ? config.tapMaxMs + 100 : config.tapMaxMs;
  const bool quick = now - downMs_ <= static_cast<uint32_t>(tapMs);
  if (dragging_) {
    sink_.setHeld(0);
  } else if (config.tapToClick && !moved_ && !holdFired_ && quick) {
    if (maxCount_ == 1) {
      sink_.click(LEFT);
      tapPending_ = true;
      lastTapMs_ = now;
    } else if (maxCount_ == 2) {
      sink_.click(RIGHT);
    } else if (maxCount_ >= 3) {
      sink_.click(MIDDLE);
    }
  }
  down_ = moved_ = holdFired_ = dragArmed_ = dragging_ = false;
  lastCount_ = maxCount_ = 0;
}
