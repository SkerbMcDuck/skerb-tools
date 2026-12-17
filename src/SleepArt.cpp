#include "SleepArt.h"

#include <Adafruit_GFX.h>
#include <Arduino.h>
#include <SDCardManager.h>
#include <esp_heap_caps.h>
#include <esp_random.h>

#include <algorithm>
#include <cstring>

namespace sleepart {
namespace {

constexpr int kMaxPixels = 2000 * 2000;  // 4 MB of grey in PSRAM at most

bool isBmpName(const char* name) {
  const size_t n = strlen(name);
  if (n < 5 || name[0] == '.') return false;  // skips "._x.bmp" macOS sidecars too
  const char* ext = name + n - 4;
  return ext[0] == '.' && (ext[1] | 0x20) == 'b' && (ext[2] | 0x20) == 'm' && (ext[3] | 0x20) == 'p';
}

// Picks a random .bmp in the folder. Two passes over the folder: count, then fetch the chosen name.
bool pickFile(char* path, size_t size) {
  FsFile dir = SdMan.open(kFolder);
  if (!dir || !dir.isDir()) {
    dir.close();
    return false;
  }
  char name[256];
  uint32_t count = 0;
  FsFile entry;
  while (entry.openNext(&dir, O_RDONLY)) {
    if (!entry.isDir() && entry.getName(name, sizeof(name)) && isBmpName(name)) ++count;
    entry.close();
  }
  if (!count) {
    dir.close();
    return false;
  }
  const uint32_t want = esp_random() % count;
  dir.rewindDirectory();
  uint32_t index = 0;
  bool found = false;
  while (!found && entry.openNext(&dir, O_RDONLY)) {
    if (!entry.isDir() && entry.getName(name, sizeof(name)) && isBmpName(name) && index++ == want) {
      snprintf(path, size, "%s/%s", kFolder, name);
      found = true;
    }
    entry.close();
  }
  dir.close();
  return found;
}

uint16_t le16(const uint8_t* p) { return p[0] | (p[1] << 8); }
uint32_t le32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }

// Reads the BMP as 8-bit grey (0 black .. 255 white) into a PSRAM buffer, top row first.
uint8_t* loadGrey(FsFile& file, int& width, int& height) {
  uint8_t h[54];
  if (file.read(h, sizeof(h)) != sizeof(h) || h[0] != 'B' || h[1] != 'M') return nullptr;
  const uint32_t dataOffset = le32(h + 10);
  const uint32_t dibSize = le32(h + 14);
  const int32_t w = static_cast<int32_t>(le32(h + 18));
  const int32_t rawH = static_cast<int32_t>(le32(h + 22));
  const uint16_t bpp = le16(h + 28);
  const uint32_t compression = le32(h + 30);
  uint32_t colors = le32(h + 46);
  const bool topDown = rawH < 0;
  const int32_t ht = topDown ? -rawH : rawH;
  if (w <= 0 || ht <= 0 || static_cast<int64_t>(w) * ht > kMaxPixels) return nullptr;
  if (!(compression == 0 || (compression == 3 && bpp == 32))) return nullptr;
  if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32) return nullptr;

  uint8_t palette[256]{};
  if (bpp <= 8) {
    if (!colors || colors > (1u << bpp)) colors = 1u << bpp;
    if (!file.seek(14 + dibSize)) return nullptr;
    for (uint32_t i = 0; i < colors; ++i) {
      uint8_t bgra[4];
      if (file.read(bgra, 4) != 4) return nullptr;
      palette[i] = static_cast<uint8_t>((bgra[2] * 77 + bgra[1] * 150 + bgra[0] * 29) >> 8);
    }
  }

  const uint32_t rowBytes = ((static_cast<uint32_t>(w) * bpp + 31) / 32) * 4;
  auto* grey = static_cast<uint8_t*>(heap_caps_malloc(static_cast<size_t>(w) * ht, MALLOC_CAP_SPIRAM));
  auto* row = static_cast<uint8_t*>(heap_caps_malloc(rowBytes, MALLOC_CAP_SPIRAM));
  if (!grey || !row || !file.seek(dataOffset)) {
    Serial.println("[sleep] picture too big for memory or unreadable");
    free(grey);
    free(row);
    return nullptr;
  }
  for (int32_t r = 0; r < ht; ++r) {
    if (file.read(row, rowBytes) != static_cast<int>(rowBytes)) {
      free(grey);
      free(row);
      return nullptr;
    }
    uint8_t* out = grey + static_cast<size_t>(topDown ? r : ht - 1 - r) * w;
    for (int32_t x = 0; x < w; ++x) {
      switch (bpp) {
        case 1: out[x] = palette[(row[x >> 3] >> (7 - (x & 7))) & 1]; break;
        case 4: out[x] = palette[(row[x >> 1] >> ((x & 1) ? 0 : 4)) & 15]; break;
        case 8: out[x] = palette[row[x]]; break;
        case 24: {
          const uint8_t* p = row + x * 3;
          out[x] = static_cast<uint8_t>((p[2] * 77 + p[1] * 150 + p[0] * 29) >> 8);
          break;
        }
        default: {
          const uint8_t* p = row + x * 4;
          out[x] = static_cast<uint8_t>((p[2] * 77 + p[1] * 150 + p[0] * 29) >> 8);
          break;
        }
      }
    }
  }
  free(row);
  width = w;
  height = ht;
  return grey;
}

}  // namespace

bool drawRandom(GFXcanvas1& canvas) {
  if (!SdMan.ready() && !SdMan.begin()) return false;
  char path[300];
  if (!pickFile(path, sizeof(path))) return false;
  FsFile file = SdMan.open(path);
  if (!file) return false;
  int w = 0, h = 0;
  uint8_t* grey = loadGrey(file, w, h);
  file.close();
  if (!grey) {
    Serial.printf("[sleep] cannot read %s\n", path);
    return false;
  }

  // Landscape art is turned a quarter clockwise onto the portrait screen.
  const bool turn = w > h;
  const int ew = turn ? h : w, eh = turn ? w : h;
  const int sw = canvas.width(), sh = canvas.height();
  // Fit inside the screen, keep the shape, centre it on white.
  int dw = sw, dh = static_cast<int>(static_cast<int64_t>(eh) * sw / ew);
  if (dh > sh) {
    dh = sh;
    dw = static_cast<int>(static_cast<int64_t>(ew) * sh / eh);
  }
  const int ox = (sw - dw) / 2, oy = (sh - dh) / 2;
  canvas.fillScreen(1);

  // Floyd-Steinberg dithering over the destination grid. Two error rows (cur/next), +2 for edges.
  auto* err = static_cast<int16_t*>(heap_caps_calloc(2 * (dw + 2), sizeof(int16_t), MALLOC_CAP_SPIRAM));
  if (!err) {
    free(grey);
    return false;
  }
  int16_t* cur = err + 1;
  int16_t* nxt = err + dw + 3;
  for (int y = 0; y < dh; ++y) {
    const int ey = static_cast<int>(static_cast<int64_t>(y) * eh / dh);
    for (int x = 0; x < dw; ++x) {
      const int ex = static_cast<int>(static_cast<int64_t>(x) * ew / dw);
      const int sx = turn ? ey : ex;
      const int sy = turn ? (h - 1 - ex) : ey;
      const int value = grey[static_cast<size_t>(sy) * w + sx] + cur[x];
      const bool white = value >= 128;
      const int e = value - (white ? 255 : 0);
      cur[x + 1] += e * 7 / 16;
      nxt[x - 1] += e * 3 / 16;
      nxt[x] += e * 5 / 16;
      nxt[x + 1] += e / 16;
      if (!white) canvas.drawPixel(ox + x, oy + y, 0);
    }
    std::swap(cur, nxt);
    memset(nxt - 1, 0, (dw + 2) * sizeof(int16_t));
  }
  free(err);
  free(grey);
  Serial.printf("[sleep] showing %s\n", path);
  return true;
}

}  // namespace sleepart
