#include "MacroScript.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "Keyboard.h"

#ifdef ESP_PLATFORM
#include <SDCardManager.h>
#endif

namespace script {
namespace {

constexpr uint8_t CTRL = 0x01, SHIFT = 0x02, ALT = 0x04, GUI = 0x08;

struct Name {
  const char* name;
  uint8_t usage;
};
const Name kKeys[] = {
    {"ENTER", 0x28},  {"RETURN", 0x28}, {"ESC", 0x29},      {"ESCAPE", 0x29},   {"BACKSPACE", 0x2A},
    {"TAB", 0x2B},    {"SPACE", 0x2C},  {"CAPSLOCK", 0x39}, {"PRTSC", 0x46},    {"PRINTSCREEN", 0x46},
    {"PAUSE", 0x48},  {"INSERT", 0x49}, {"HOME", 0x4A},     {"PGUP", 0x4B},     {"PAGEUP", 0x4B},
    {"DELETE", 0x4C}, {"DEL", 0x4C},    {"END", 0x4D},      {"PGDN", 0x4E},     {"PAGEDOWN", 0x4E},
    {"RIGHT", 0x4F},  {"LEFT", 0x50},   {"DOWN", 0x51},     {"UP", 0x52},       {"MENU", 0x65},
};
const Name kMedia[] = {{"PLAY", 0}, {"NEXT", 1}, {"PREV", 2}, {"MUTE", 3}, {"VOLUP", 4}, {"VOLDOWN", 5}};
const uint16_t kMediaUsage[] = {0x00CD, 0x00B5, 0x00B6, 0x00E2, 0x00E9, 0x00EA};
const Name kButtons[] = {{"LEFT", 0x01}, {"RIGHT", 0x02}, {"MIDDLE", 0x04}, {"BACK", 0x08}, {"FORWARD", 0x10}};

bool same(const char* a, const char* b) {
  while (*a && *b) {
    if (toupper(static_cast<unsigned char>(*a)) != toupper(static_cast<unsigned char>(*b))) return false;
    ++a;
    ++b;
  }
  return !*a && !*b;
}

// Printable character for a (usage, mods) pair, or 0. Only plain or Shift.
char hidToAscii(uint8_t usage, uint8_t mods) {
  if (mods & ~SHIFT) return 0;
  for (int c = 32; c < 127; ++c) {
    uint8_t u = 0, m = 0;
    if (kb::asciiToHid(static_cast<char>(c), u, m) && u == usage && m == mods) return static_cast<char>(c);
  }
  return 0;
}

bool keyName(uint8_t usage, char* out, size_t size) {
  if (usage >= 0x04 && usage <= 0x1D) return snprintf(out, size, "%c", 'A' + usage - 0x04) > 0;
  if (usage >= 0x1E && usage <= 0x27) return snprintf(out, size, "%d", (usage - 0x1D) % 10) > 0;
  if (usage >= 0x3A && usage <= 0x45) return snprintf(out, size, "F%d", usage - 0x39) > 0;
  if (usage >= 0x68 && usage <= 0x73) return snprintf(out, size, "F%d", usage - 0x68 + 13) > 0;
  for (const auto& k : kKeys)
    if (k.usage == usage) return snprintf(out, size, "%s", k.name) > 0;
  const char c = hidToAscii(usage, 0);
  if (c && c != ' ') return snprintf(out, size, "%c", c) > 0;
  return snprintf(out, size, "0x%02X", usage) > 0;
}

bool parseKey(const char* word, uint8_t& usage, uint8_t& mods) {
  if (!word[0]) return false;
  if (!word[1]) {
    const char c = word[0];
    if (isalpha(static_cast<unsigned char>(c))) {
      usage = static_cast<uint8_t>(0x04 + toupper(static_cast<unsigned char>(c)) - 'A');
      return true;
    }
    uint8_t m = 0;
    if (kb::asciiToHid(c, usage, m)) {
      mods |= m;
      return true;
    }
    return false;
  }
  if ((word[0] == 'F' || word[0] == 'f') && isdigit(static_cast<unsigned char>(word[1]))) {
    const int n = atoi(word + 1);
    if (n >= 1 && n <= 12) usage = static_cast<uint8_t>(0x39 + n);
    else if (n >= 13 && n <= 24) usage = static_cast<uint8_t>(0x68 + n - 13);
    else return false;
    return true;
  }
  if (word[0] == '0' && (word[1] == 'x' || word[1] == 'X')) {
    usage = static_cast<uint8_t>(strtol(word, nullptr, 16));
    return usage != 0;
  }
  for (const auto& k : kKeys)
    if (same(word, k.name)) {
      usage = k.usage;
      return true;
    }
  return false;
}

// "CTRL+SHIFT+ESC" -> mods + usage. A combo of modifiers alone (e.g. "WIN") sends usage 0.
bool parseCombo(const char* text, uint8_t& usage, uint8_t& mods) {
  usage = 0;
  mods = 0;
  char word[16];
  const char* p = text;
  bool any = false;
  while (*p) {
    size_t n = 0;
    // A lone "+" key: "CTRL++" ends in a plus.
    if (*p == '+' && (p[1] == 0 || p[1] == '+') && n == 0) {
      word[n++] = '+';
      ++p;
    }
    while (*p && *p != '+' && n + 1 < sizeof(word)) word[n++] = *p++;
    word[n] = 0;
    if (*p == '+') ++p;
    if (!n) continue;
    any = true;
    if (same(word, "CTRL") || same(word, "CONTROL")) mods |= CTRL;
    else if (same(word, "SHIFT")) mods |= SHIFT;
    else if (same(word, "ALT") || same(word, "OPT") || same(word, "OPTION")) mods |= ALT;
    else if (same(word, "WIN") || same(word, "CMD") || same(word, "GUI") || same(word, "SUPER")) mods |= GUI;
    else if (!parseKey(word, usage, mods)) return false;
  }
  return any;
}

void appendf(char* out, size_t size, size_t& used, const char* fmt, const char* a = "", int x = 0, int y = 0) {
  if (used >= size) return;
  const int n = snprintf(out + used, size - used, fmt, a, x, y);
  if (n > 0) used = used + static_cast<size_t>(n) < size ? used + n : size - 1;
}

void comboText(uint8_t usage, uint8_t mods, char* out, size_t size) {
  char key[12] = "";
  if (usage) keyName(usage, key, sizeof(key));
  snprintf(out, size, "%s%s%s%s%s", mods & CTRL ? "CTRL+" : "", mods & SHIFT ? "SHIFT+" : "",
           mods & ALT ? "ALT+" : "", mods & GUI ? "WIN+" : "", key);
  const size_t n = strlen(out);
  if (!usage && n && out[n - 1] == '+') out[n - 1] = 0;
}

}  // namespace

void Script::clear() {
  count = 0;
  textUsed = 0;
}

bool Script::addChord(uint8_t usage, uint8_t mods) {
  if (count >= MAX_STEPS) return false;
  steps[count++] = {Op::Key, mods, usage, 0, 0, 0, 0};
  return true;
}

bool Script::addKey(uint8_t usage, uint8_t mods) {
  const char c = hidToAscii(usage, mods);
  if (!c) return addChord(usage, mods);
  if (textUsed >= MAX_TEXT) return false;
  if (count && steps[count - 1].op == Op::Text && steps[count - 1].textAt + steps[count - 1].textLen == textUsed) {
    text[textUsed++] = c;
    ++steps[count - 1].textLen;
    return true;
  }
  if (count >= MAX_STEPS) return false;
  steps[count++] = {Op::Text, 0, 0, 0, 0, textUsed, 1};
  text[textUsed++] = c;
  return true;
}

bool Script::addMedia(uint16_t usage) {
  if (count >= MAX_STEPS) return false;
  steps[count++] = {Op::Media, 0, usage, 0, 0, 0, 0};
  return true;
}

bool Script::addWait(int ms) {
  if (count && steps[count - 1].op == Op::Wait) {
    const int total = steps[count - 1].a + ms;
    steps[count - 1].a = static_cast<int16_t>(total > 30000 ? 30000 : total);
    return true;
  }
  if (count >= MAX_STEPS) return false;
  steps[count++] = {Op::Wait, 0, 0, static_cast<int16_t>(ms), 0, 0, 0};
  return true;
}

void Script::undo() {
  if (!count) return;
  Step& last = steps[count - 1];
  if (last.op == Op::Text && last.textLen > 1) {
    --last.textLen;
    if (last.textAt + last.textLen + 1 == textUsed) --textUsed;
    return;
  }
  if (last.op == Op::Text && last.textAt + last.textLen == textUsed) textUsed = last.textAt;
  --count;
}

bool parse(const char* source, Script& out, bool* tooLong) {
  out.clear();
  out.name[0] = 0;
  if (tooLong) *tooLong = false;
  // Any step that does not fit (line, text budget or step count) refuses the WHOLE script, so a
  // partly-kept macro can never run with its end missing.
  const auto refuse = [&]() {
    out.clear();
    out.name[0] = 0;
    if (tooLong) *tooLong = true;
    return false;
  };
  const char* p = source;
  static char line[MAX_LINE + 1];  // one parse at a time, main task only
  while (*p) {
    size_t n = 0;
    while (*p && *p != '\n') {
      if (*p != '\r') {
        if (n + 1 >= sizeof(line)) return refuse();  // longer than any valid step
        line[n++] = *p;
      }
      ++p;
    }
    if (*p == '\n') ++p;
    line[n] = 0;
    char* s = line;
    while (*s == ' ' || *s == '\t') ++s;
    if (!*s || *s == '#') continue;
    char* arg = s;
    while (*arg && *arg != ' ' && *arg != '\t') ++arg;
    if (*arg) *arg++ = 0;
    if (same(s, "TEXT")) {
      // Its own step, spaces kept exactly (only the one separator space is dropped).
      size_t typeable = 0;
      for (const char* c = arg; *c; ++c) {
        uint8_t u = 0, m = 0;
        if (kb::asciiToHid(*c, u, m)) ++typeable;
      }
      if (!typeable) continue;
      if (out.count >= MAX_STEPS || out.textUsed + typeable > MAX_TEXT) return refuse();
      const uint16_t start = out.textUsed;
      for (const char* c = arg; *c; ++c) {
        uint8_t u = 0, m = 0;
        if (kb::asciiToHid(*c, u, m)) out.text[out.textUsed++] = *c;
      }
      out.steps[out.count++] = {Op::Text, 0, 0, 0, 0, start, static_cast<uint16_t>(out.textUsed - start)};
      continue;
    }
    while (*arg == ' ' || *arg == '\t') ++arg;
    char* end = arg + strlen(arg);
    while (end > arg && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
    if (same(s, "NAME")) {
      snprintf(out.name, sizeof(out.name), "%s", arg);
    } else if (same(s, "KEY")) {
      uint8_t usage = 0, mods = 0;
      if (parseCombo(arg, usage, mods) && !out.addChord(usage, mods)) return refuse();
    } else if (same(s, "WAIT") || same(s, "DELAY")) {
      const int ms = atoi(arg);
      if (ms > 0) {
        if (out.count >= MAX_STEPS) return refuse();
        out.steps[out.count++] = {Op::Wait, 0, 0, static_cast<int16_t>(ms > 30000 ? 30000 : ms), 0, 0, 0};
      }
    } else if (same(s, "MEDIA")) {
      for (const auto& m : kMedia)
        if (same(arg, m.name) && !out.addMedia(kMediaUsage[m.usage])) return refuse();
    } else if (same(s, "CLICK")) {
      uint8_t mask = 0x01;
      for (const auto& b : kButtons)
        if (same(arg, b.name)) mask = b.usage;
      if (out.count >= MAX_STEPS) return refuse();
      out.steps[out.count++] = {Op::Click, 0, mask, 0, 0, 0, 0};
    } else if (same(s, "MOVE")) {
      int dx = 0, dy = 0;
      if (sscanf(arg, "%d %d", &dx, &dy) == 2) {
        if (out.count >= MAX_STEPS) return refuse();
        out.steps[out.count++] = {Op::Move, 0, 0, static_cast<int16_t>(dx), static_cast<int16_t>(dy), 0, 0};
      }
    } else if (same(s, "SCROLL")) {
      const int v = atoi(arg);
      if (v) {
        if (out.count >= MAX_STEPS) return refuse();
        out.steps[out.count++] = {Op::Scroll, 0, 0, static_cast<int16_t>(v), 0, 0, 0};
      }
    }
  }
  return out.count > 0;
}

void describeStep(const Script& s, int i, char* out, size_t size) {
  const Step& st = s.steps[i];
  char combo[40];
  switch (st.op) {
    case Op::Key:
      comboText(static_cast<uint8_t>(st.code), st.mods, combo, sizeof(combo));
      snprintf(out, size, "KEY %s", combo);
      break;
    case Op::Text:
      snprintf(out, size, "TEXT %.*s", static_cast<int>(st.textLen), s.text + st.textAt);
      break;
    case Op::Wait: snprintf(out, size, "WAIT %d", st.a); break;
    case Op::Media: {
      const char* name = "PLAY";
      for (const auto& m : kMedia)
        if (kMediaUsage[m.usage] == st.code) name = m.name;
      snprintf(out, size, "MEDIA %s", name);
      break;
    }
    case Op::Click: {
      const char* name = "LEFT";
      for (const auto& b : kButtons)
        if (b.usage == st.code) name = b.name;
      snprintf(out, size, "CLICK %s", name);
      break;
    }
    case Op::Move: snprintf(out, size, "MOVE %d %d", st.a, st.b); break;
    case Op::Scroll: snprintf(out, size, "SCROLL %d", st.a); break;
  }
}

size_t format(const Script& s, char* out, size_t size) {
  size_t used = 0;
  if (size) out[0] = 0;
  if (s.name[0]) appendf(out, size, used, "NAME %s\n", s.name);
  char line[MAX_TEXT + 16];
  for (int i = 0; i < s.count; ++i) {
    describeStep(s, i, line, sizeof(line));
    appendf(out, size, used, "%s\n", line);
  }
  return used;
}

void summary(const Script& s, char* out, size_t size) {
  if (s.name[0]) {
    snprintf(out, size, "%s", s.name);
    return;
  }
  size_t used = 0;
  if (size) out[0] = 0;
  for (int i = 0; i < s.count && used + 4 < size; ++i) {
    const Step& st = s.steps[i];
    char part[40];
    if (st.op == Op::Wait) continue;
    if (st.op == Op::Key) {
      comboText(static_cast<uint8_t>(st.code), st.mods, part, sizeof(part));
    } else if (st.op == Op::Text) {
      snprintf(part, sizeof(part), "%.*s", static_cast<int>(st.textLen > 12 ? 12 : st.textLen), s.text + st.textAt);
    } else {
      describeStep(s, i, part, sizeof(part));
    }
    appendf(out, size, used, used ? ", %s" : "%s", part);
  }
}

void path(int page, int slot, char* out, size_t size) {
  snprintf(out, size, "/macros/%s-%02d.txt", page == 0 ? "shortcut" : "custom", slot + 1);
}

#ifdef ESP_PLATFORM
bool exists(int page, int slot) {
  char p[40];
  path(page, slot, p, sizeof(p));
  return SdMan.ready() && SdMan.exists(p);
}

Load load(int page, int slot, Script& out) {
  out.clear();
  out.name[0] = 0;
  if (!SdMan.ready() && !SdMan.begin()) return Load::Error;
  char p[40];
  path(page, slot, p, sizeof(p));
  if (!SdMan.exists(p)) return Load::Missing;
  static char buffer[2048];  // one script at a time, main task only
  const size_t read = SdMan.readFileToBuffer(p, buffer, sizeof(buffer));
  if (!read) return Load::Error;
  // A file that fills the buffer may have been cut off; save() never writes one that large, so refuse it.
  if (read >= sizeof(buffer) - 1) return Load::Error;
  bool tooLong = false;
  if (parse(buffer, out, &tooLong) || (!tooLong && out.name[0])) return Load::Ok;
  return Load::Error;
}

bool save(int page, int slot, const Script& s) {
  if (!SdMan.ready() && !SdMan.begin()) return false;
  char p[40];
  path(page, slot, p, sizeof(p));
  if (!s.count) return !SdMan.exists(p) || SdMan.remove(p);
  if (!SdMan.ensureDirectoryExists("/macros")) return false;
  static char buffer[2048];
  if (format(s, buffer, sizeof(buffer)) + 1 >= sizeof(buffer)) return false;  // would not fit: refuse, do not cut
  // Prove the saved text reads back as the same script before writing it.
  static Script check;
  if (!parse(buffer, check) || check.count != s.count || check.textUsed != s.textUsed) return false;
  return SdMan.writeFile(p, String(buffer));
}
#else
bool exists(int, int) { return false; }
Load load(int, int, Script&) { return Load::Missing; }
bool save(int, int, const Script&) { return false; }
#endif

}  // namespace script
