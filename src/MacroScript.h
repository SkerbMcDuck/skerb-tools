#pragma once
// Macros as small text scripts, one command per line. Saved on the SD card in
// /macros (shortcut-01.txt ... custom-12.txt), so they can also be written or
// edited on a PC. Recorded on the X4 by typing on the on-screen keyboard.
//
//   NAME Open Notepad      label on the tile (optional)
//   KEY WIN+R              a key or shortcut: CTRL SHIFT ALT WIN (or CMD) + a key
//   WAIT 400               pause, in milliseconds
//   TEXT notepad           type text (US layout)
//   KEY ENTER
//   MEDIA PLAY             PLAY NEXT PREV MUTE VOLUP VOLDOWN
//   CLICK LEFT             LEFT RIGHT MIDDLE BACK FORWARD
//   MOVE 100 -40           move the pointer
//   SCROLL -3              wheel notches (+ up)
//   # anything after a hash is a note
//
// Key names: A-Z, 0-9, F1-F24, ENTER ESC TAB SPACE BACKSPACE DELETE INSERT
// HOME END PGUP PGDN UP DOWN LEFT RIGHT PRTSC CAPSLOCK MENU, or one character.
// Pure logic apart from load/save; parse/format are host-testable.

#include <cstddef>
#include <cstdint>

namespace script {

enum class Op : uint8_t { Key, Text, Wait, Media, Click, Move, Scroll };

struct Step {
  Op op;
  uint8_t mods;    // Key: HID modifier bits
  uint16_t code;   // Key: HID usage. Media: consumer usage. Click: button mask
  int16_t a, b;    // Wait: ms (a), Move: dx dy, Scroll: notches (a)
  uint16_t textAt, textLen;  // Text: slice of Script::text
};

constexpr int MAX_STEPS = 64;
constexpr int MAX_TEXT = 512;

struct Script {
  char name[24]{};
  Step steps[MAX_STEPS]{};
  uint8_t count = 0;
  char text[MAX_TEXT]{};
  uint16_t textUsed = 0;

  void clear();
  bool addKey(uint8_t usage, uint8_t mods);   // typed letters merge into a TEXT step
  bool addMedia(uint16_t usage);
  bool addWait(int ms);                        // merges with a WAIT right before it
  bool addChord(uint8_t usage, uint8_t mods);  // always a KEY step
  void undo();
};

// Text form <-> steps. parse() skips lines it does not understand. Anything that does not fit (a line
// longer than any step, text past MAX_TEXT in total, more than MAX_STEPS steps) refuses the whole script:
// parse() returns false and sets *tooLong, so a script is never silently shortened or partly played.
constexpr int MAX_LINE = MAX_TEXT + 16;
bool parse(const char* source, Script& out, bool* tooLong = nullptr);
size_t format(const Script& s, char* out, size_t size);
// Short human summary for a tile, e.g. "Win+R, notepad, Enter".
void summary(const Script& s, char* out, size_t size);
// One step in script words, e.g. "KEY CTRL+C".
void describeStep(const Script& s, int index, char* out, size_t size);

// SD card. path() gives /macros/shortcut-01.txt etc. for page 0/1, slot 0-11.
void path(int page, int slot, char* out, size_t size);
// Missing = no script for this tile (fall back to its shortcut). Error = a script exists but could not be read or
// is damaged: callers must send nothing and say so.
enum class Load : uint8_t { Ok, Missing, Error };
Load load(int page, int slot, Script& out);
bool save(int page, int slot, const Script& s);   // an empty script deletes the file
bool exists(int page, int slot);

}  // namespace script
