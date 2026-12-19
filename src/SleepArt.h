#pragma once
// Tools' own sleep screen: a random picture from /sleep-tools on the SD card,
// like the Reader's /sleep folder. BMP files (1, 4, 8, 24 or 32 bit). Pictures
// are fitted to the portrait screen (landscape art is turned to fit) and
// dithered to black and white.

#include <cstdint>

class GFXcanvas1;

namespace sleepart {

constexpr const char* kFolder = "/sleep-tools";

// Draws a random picture from kFolder into `canvas` (portrait rotation set by
// the caller). Returns false, leaving the canvas untouched, if the folder is
// missing, empty, or no picture could be read.
bool drawRandom(GFXcanvas1& canvas);

}  // namespace sleepart
