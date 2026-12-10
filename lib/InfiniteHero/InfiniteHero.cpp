#include "InfiniteHero.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ih {

namespace {

// Little-endian cursor over a byte buffer; every read fails softly.
struct Cursor {
  const uint8_t* p;
  size_t len;
  size_t at = 0;
  bool ok = true;

  bool take(void* out, size_t n) {
    if (!ok || at + n > len) {
      ok = false;
      return false;
    }
    memcpy(out, p + at, n);
    at += n;
    return true;
  }
  uint8_t u8() {
    uint8_t v = 0;
    take(&v, 1);
    return v;
  }
  uint16_t u16() {
    uint8_t b[2] = {};
    take(b, 2);
    return static_cast<uint16_t>(b[0] | b[1] << 8);
  }
  int16_t i16() { return static_cast<int16_t>(u16()); }
  uint64_t u64() {
    uint8_t b[8] = {};
    take(b, 8);
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = v << 8 | b[i];
    return v;
  }
  Rect rect() {
    Rect r;
    r.x = u16();
    r.y = u16();
    r.w = u16();
    r.h = u16();
    return r;
  }
  std::string str() {
    const uint8_t n = u8();
    if (!ok || at + n > len) {
      ok = false;
      return {};
    }
    std::string s(reinterpret_cast<const char*>(p + at), n);
    at += n;
    return s;
  }
};

struct Out {
  uint8_t* p;
  size_t cap;
  size_t at = 0;
  void put(const void* v, size_t n) {
    if (at + n <= cap) memcpy(p + at, v, n);
    at += n;
  }
  void u8(uint8_t v) { put(&v, 1); }
  void u16(uint16_t v) {
    const uint8_t b[2] = {static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8)};
    put(b, 2);
  }
  void i16(int16_t v) { u16(static_cast<uint16_t>(v)); }
  void u64(uint64_t v) {
    uint8_t b[8];
    for (int i = 0; i < 8; ++i) b[i] = static_cast<uint8_t>(v >> (8 * i));
    put(b, 8);
  }
};

constexpr uint8_t kBinOneIsWhite = 0x01;
constexpr uint16_t kPlayVersionMax = 2;

bool versionOk(uint16_t v) { return v >= 1 && v <= kPlayVersionMax; }

void lowerInto(std::string s, char* out, size_t cap) {
  for (auto& ch : s) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
  snprintf(out, cap, "%s", s.c_str());
}
constexpr char kDigitChars[] = "0123456789/";

inline bool getBit(const uint8_t* row, int x) { return (row[x >> 3] >> (7 - (x & 7))) & 1; }
inline void setBit(uint8_t* row, int x, bool white) {
  const uint8_t m = static_cast<uint8_t>(0x80 >> (x & 7));
  if (white) {
    row[x >> 3] |= m;
  } else {
    row[x >> 3] &= static_cast<uint8_t>(~m);
  }
}

struct BinHeader {
  uint16_t w = 0, h = 0;
  bool oneIsWhite = true;
  int stride() const { return (w + 7) / 8; }
};

bool readHeader(Reader& r, BinHeader& h) {
  uint8_t b[16];
  if (r.read(b, 16) != 16 || memcmp(b, "IHB1", 4) != 0) return false;
  h.w = static_cast<uint16_t>(b[4] | b[5] << 8);
  h.h = static_cast<uint16_t>(b[6] | b[7] << 8);
  h.oneIsWhite = (b[9] & kBinOneIsWhite) != 0;
  return true;
}

// Reads one packed source row into a full-width screen row at x = 0.
// Pixels past the source width keep their current value.
bool readRow(Reader& r, const BinHeader& h, uint8_t* screenRow) {
  uint8_t src[kRowBytes];
  const int stride = h.stride();
  if (stride > kRowBytes) return false;
  if (r.read(src, stride) != static_cast<size_t>(stride)) return false;
  if (!h.oneIsWhite) {
    for (int i = 0; i < stride; ++i) src[i] = static_cast<uint8_t>(~src[i]);
  }
  if (h.w == kScreenW) {
    memcpy(screenRow, src, kRowBytes);
  } else {
    for (int x = 0; x < h.w && x < kScreenW; ++x) setBit(screenRow, x, getBit(src, x));
  }
  return true;
}

bool loadSprite(Reader& r, const char* path, Sprite& s) {
  if (!r.open(path)) return false;
  BinHeader h;
  bool ok = readHeader(r, h);
  if (ok) {
    s.w = h.w;
    s.h = h.h;
    s.bits.assign(static_cast<size_t>(h.stride()) * h.h, 0xFF);
    ok = r.read(s.bits.data(), s.bits.size()) == s.bits.size();
    if (ok && !h.oneIsWhite) {
      for (auto& b : s.bits) b = static_cast<uint8_t>(~b);
    }
  }
  r.close();
  return ok;
}

void fadeRow(uint8_t* row, const Rect& r, int y) {
  for (int x = r.x; x < r.x + r.w && x < kScreenW; ++x) {
    if ((x + y) % 2 == 0) setBit(row, x, true);
  }
}

void invertRow(uint8_t* row, const Rect& r) {
  for (int x = r.x; x < r.x + r.w && x < kScreenW; ++x) setBit(row, x, !getBit(row, x));
}

bool inRows(const Rect& r, int y) { return y >= r.y && y < r.y + r.h; }

}  // namespace

uint64_t fnv1a64(const uint8_t* data, size_t len, uint64_t h) {
  for (size_t i = 0; i < len; ++i) {
    h ^= data[i];
    h *= 0x100000001b3ULL;
  }
  return h;
}

bool readTitle(const uint8_t* data, size_t len, std::string& out) {
  Cursor c{data, len};
  uint8_t magic[4];
  if (!c.take(magic, 4) || memcmp(magic, "IHP1", 4) != 0 || !versionOk(c.u16())) return false;
  out = c.str();
  return c.ok;
}

bool Index::parse(const uint8_t* data, size_t len) {
  Cursor c{data, len};
  uint8_t magic[4];
  if (!c.take(magic, 4) || memcmp(magic, "IHP1", 4) != 0) return false;
  const uint16_t version = c.u16();
  if (!versionOk(version)) return false;
  title = c.str();
  const uint16_t nNodes = c.u16();
  const uint8_t nTags = c.u8();
  const uint8_t nThreads = c.u8();
  start = c.u16();
  hp = c.i16();
  maxHp = c.i16();
  coin = c.i16();
  threads = c.u64();
  tags.resize(c.u8());
  for (auto& t : tags) t = c.u8();
  stripY = c.u16();
  stripH = c.u16();
  hpSlot = c.rect();
  coinSlot = c.rect();
  tagSlot = c.rect();
  tagGap = c.u16();
  cellW = c.u16();
  cellH = c.u16();
  hasOaths = false;
  if (version >= 2) {
    hasOaths = c.u8() != 0;
    oathsTop = c.u16();
    oathsBottom = c.u16();
    if (hasOaths && (oathsTop >= oathsBottom || oathsBottom > kScreenH)) return false;
  }
  l1Rows.resize(c.u8());
  for (auto& r : l1Rows) r = c.rect();
  l2Rows.resize(c.u8());
  for (auto& r : l2Rows) r = c.rect();
  tagInfo.resize(nTags);
  for (auto& t : tagInfo) {
    t.name = c.str();
    const uint8_t f = c.u8();
    t.hasSprite = f & 1;
    t.hasRow = f & 2;
  }
  threadNames.resize(nThreads);
  echoRow.assign(nThreads, 0);
  for (int i = 0; i < nThreads; ++i) {
    threadNames[i] = c.str();
    if (version >= 2) echoRow[i] = c.u8() & 1;
  }

  auto tagOk = [&](uint8_t t) { return t == kNone || t < nTags; };
  auto threadOk = [&](uint8_t t) { return t == kNone || t < 64; };
  nodes.resize(nNodes);
  for (auto& n : nodes) {
    n.id = c.str();
    const uint8_t flags = c.u8();
    n.actCard = flags & 1;
    n.ending = flags & 2;
    n.pages = c.u8();
    n.passage.resize(c.u8());
    for (auto& v : n.passage) {
      v.need = c.u64();
      v.pages = c.u8();
    }
    n.cards.resize(c.u8());
    for (auto& v : n.cards) {
      v.need = c.u64();
      v.hasBitmap = c.u8() != 0;
    }
    n.stanceCount = c.u8();
    if (n.stanceCount > kStances) return false;
    for (int s = 0; s < n.stanceCount; ++s) {
      n.optionCount[s] = c.u8();
      if (n.optionCount[s] > kOptions) return false;
      for (int o = 0; o < n.optionCount[s]; ++o) {
        Option& op = n.options[s][o];
        op.next = c.u16();
        op.hpDelta = c.i16();
        op.coinDelta = c.i16();
        op.reqTag = c.u8();
        op.reqThread = c.u8();
        op.setThread = c.u8();
        op.addTag = c.u8();
        op.removeTag = c.u8();
        if (op.next >= nNodes || !tagOk(op.reqTag) || !tagOk(op.addTag) || !tagOk(op.removeTag) ||
            !threadOk(op.reqThread) || !threadOk(op.setThread)) {
          return false;
        }
      }
    }
    if (!c.ok) return false;
  }
  if (tags.size() > kMaxTags) return false;
  for (uint8_t t : tags) {
    if (t >= nTags) return false;
  }
  return c.ok && c.at == len && start < nNodes && !nodes.empty();
}

bool State::hasTag(uint8_t t) const {
  for (int i = 0; i < tagCount; ++i) {
    if (tags[i] == t) return true;
  }
  return false;
}

bool Sprite::get(int x, int y) const {
  if (x < 0 || y < 0 || x >= w || y >= h) return true;  // out of range reads as white
  return getBit(bits.data() + static_cast<size_t>(y) * ((w + 7) / 8), x);
}

Player::Player(const Index& index) : idx(index) { reset(); }

bool Player::loadSprites(Reader& r) {
  if (!loadSprite(r, "hud/digits.bin", digits)) return false;
  tagSprites.assign(idx.tagInfo.size(), Sprite{});
  char path[96];
  for (size_t i = 0; i < idx.tagInfo.size(); ++i) {
    if (!idx.tagInfo[i].hasSprite) continue;
    std::string lower = idx.tagInfo[i].name;
    for (auto& ch : lower) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
    snprintf(path, sizeof path, "hud/tags/%s.bin", lower.c_str());
    if (!loadSprite(r, path, tagSprites[i])) return false;
  }
  return true;
}

void Player::reset() {
  st = State{};
  st.hp = idx.hp;
  st.maxHp = idx.maxHp;
  st.coin = idx.coin;
  st.threads = idx.threads;
  for (uint8_t t : idx.tags) {
    if (st.tagCount < kMaxTags) st.tags[st.tagCount++] = t;
  }
  history = 0;
  scr = Screen{};
  enter(idx.start);
}

void Player::enter(uint16_t n) {
  nodeIx = n;
  scr = Screen{idx.nodes[n].actCard ? ScreenKind::Act : ScreenKind::Page, 0, 0};
}

int Player::passageVariant() const {
  const Node& n = node();
  for (size_t i = 0; i < n.passage.size(); ++i) {
    if ((n.passage[i].need & st.threads) == n.passage[i].need) {
      return n.passage[i].pages > 0 ? static_cast<int>(i) : -1;
    }
  }
  return -1;
}

int Player::cardVariant() const {
  const Node& n = node();
  for (size_t i = 0; i < n.cards.size(); ++i) {
    if ((n.cards[i].need & st.threads) == n.cards[i].need) {
      return n.cards[i].hasBitmap ? static_cast<int>(i) : -1;
    }
  }
  return -1;
}

uint8_t Player::pageCount() const {
  const int v = passageVariant();
  return v < 0 ? node().pages : node().passage[v].pages;
}

bool Player::available(int s, int o) const {
  const Node& n = node();
  if (s >= n.stanceCount || o >= n.optionCount[s]) return false;
  const Option& op = n.options[s][o];
  return (op.reqTag == kNone || st.hasTag(op.reqTag)) && (op.reqThread == kNone || (st.threads >> op.reqThread & 1));
}

bool Player::stanceOpen(int s) const {
  for (int o = 0; o < kOptions; ++o) {
    if (available(s, o)) return true;
  }
  return false;
}

bool Player::finished() const { return node().ending && scr.kind == ScreenKind::Page && scr.a + 1 >= pageCount(); }

int Player::step(int from, int len, int dir, bool stances, int stance) const {
  int i = from;
  for (int k = 0; k < len; ++k) {
    i = ((i + dir) % len + len) % len;
    if (stances ? stanceOpen(i) : available(stance, i)) return i;
  }
  return from;
}

Rect Player::stripRect() const { return Rect{0, idx.stripY, kScreenW, idx.stripH}; }

Refresh Player::press(Button b) {
  const Screen before = scr;
  const bool fwd = b == Button::Next || b == Button::Confirm;
  const bool backish = b == Button::Prev || b == Button::Back;
  switch (scr.kind) {
    case ScreenKind::Act:
      if (b != Button::Back) scr = Screen{ScreenKind::Page, 0, 0};
      break;
    case ScreenKind::Page:
      if (fwd) {
        if (scr.a + 1 < pageCount()) {
          scr.a++;
        } else if (!node().ending) {
          int first = 0;
          for (int s = 0; s < kStances; ++s) {
            if (stanceOpen(s)) {
              first = s;
              break;
            }
          }
          scr = Screen{ScreenKind::Stances, static_cast<uint8_t>(first), 0};
        }
      } else if (backish) {
        if (scr.a > 0) {
          scr.a--;
        } else if (node().actCard) {
          scr = Screen{ScreenKind::Act, 0, 0};
        }
      }
      break;
    case ScreenKind::Stances:
      if (b == Button::Prev || b == Button::Next) {
        const int s = step(scr.a, kStances, b == Button::Next ? 1 : -1, true, 0);
        if (s == scr.a) return Refresh::None;
        scr.a = static_cast<uint8_t>(s);
        return Refresh::Strip;
      }
      if (b == Button::Confirm) {
        int first = 0;
        for (int o = 0; o < kOptions; ++o) {
          if (available(scr.a, o)) {
            first = o;
            break;
          }
        }
        scr = Screen{ScreenKind::Options, scr.a, static_cast<uint8_t>(first)};
        return Refresh::Strip;
      }
      // Back: Oaths and Echoes, or (older packs) re-read the last page.
      if (idx.hasOaths) {
        scr = Screen{ScreenKind::Oaths, scr.a, 0};
      } else {
        const int pages = pageCount();
        scr = Screen{ScreenKind::Page, static_cast<uint8_t>(pages > 0 ? pages - 1 : 0), 0};
      }
      break;
    case ScreenKind::Oaths:
      if (b == Button::Back || b == Button::Confirm) {
        scr = Screen{ScreenKind::Stances, scr.a, 0};
      } else if (b == Button::Prev) {
        const int pages = pageCount();
        scr = Screen{ScreenKind::Page, static_cast<uint8_t>(pages > 0 ? pages - 1 : 0), 0};
      }
      break;
    case ScreenKind::Options:
      if (b == Button::Prev || b == Button::Next) {
        const int o = step(scr.b, kOptions, b == Button::Next ? 1 : -1, false, scr.a);
        if (o == scr.b) return Refresh::None;
        scr.b = static_cast<uint8_t>(o);
        return Refresh::Strip;
      }
      if (b == Button::Back) {
        scr = Screen{ScreenKind::Stances, scr.a, 0};
        return Refresh::Strip;
      }
      {
        if (!available(scr.a, scr.b)) return Refresh::None;
        const Option op = node().options[scr.a][scr.b];
        st.hp = static_cast<int16_t>(std::clamp<int>(st.hp + op.hpDelta, 0, st.maxHp));
        st.coin = static_cast<int16_t>(std::max<int>(st.coin + op.coinDelta, 0));
        if (op.setThread != kNone) st.threads |= uint64_t{1} << op.setThread;
        if (op.addTag != kNone && !st.hasTag(op.addTag) && st.tagCount < kMaxTags) {
          st.tags[st.tagCount++] = op.addTag;
        }
        if (op.removeTag != kNone) {
          int w = 0;
          for (int i = 0; i < st.tagCount; ++i) {
            if (st.tags[i] != op.removeTag) st.tags[w++] = st.tags[i];
          }
          st.tagCount = static_cast<uint8_t>(w);
        }
        history++;
        enter(op.next);
      }
      break;
  }
  return scr == before ? Refresh::None : Refresh::Full;
}

void Player::pagePath(char* out, size_t cap, int page) const {
  const int v = passageVariant();
  if (v < 0) {
    snprintf(out, cap, "nodes/%s/p%02d.bin", node().id.c_str(), page + 1);
  } else {
    snprintf(out, cap, "nodes/%s/v%d_p%02d.bin", node().id.c_str(), v + 1, page + 1);
  }
}

bool Player::streamFull(Reader& r, const char* path, RowSink& sink) const {
  if (!r.open(path)) return false;
  BinHeader h;
  bool ok = readHeader(r, h);
  uint8_t row[kRowBytes];
  for (int y = 0; y < kScreenH; ++y) {
    memset(row, 0xFF, sizeof row);
    if (ok && y < h.h) ok = readRow(r, h, row);
    sink.row(y, row);
  }
  r.close();
  return ok;
}

// HUD on one card row (card coordinates), in the reference order: clear the
// three slots, then HP, coin, and tags left to right.
void Player::applyHud(uint8_t* row, int y) const {
  for (const Rect* r : {&idx.hpSlot, &idx.coinSlot, &idx.tagSlot}) {
    if (!inRows(*r, y)) continue;
    for (int x = r->x; x < r->x + r->w && x < kScreenW; ++x) setBit(row, x, true);
  }
  auto number = [&](const Rect& slot, const char* s) {
    if (y < slot.y || y >= slot.y + idx.cellH || idx.cellW == 0) return;
    int cells[12];
    int n = 0;
    for (const char* c = s; *c && n < 12; ++c) {
      const char* hit = strchr(kDigitChars, *c);
      if (hit && *c) cells[n++] = static_cast<int>(hit - kDigitChars);
    }
    const int fit = slot.w / idx.cellW;
    const int skip = n > fit ? n - fit : 0;
    int x = slot.x + slot.w - (n - skip) * idx.cellW;
    const int dy = y - slot.y;
    for (int i = skip; i < n; ++i) {
      for (int dx = 0; dx < idx.cellW; ++dx) {
        const int px = x + dx;
        if (px >= 0 && px < kScreenW) setBit(row, px, digits.get(cells[i] * idx.cellW + dx, dy));
      }
      x += idx.cellW;
    }
  };
  char buf[16];
  snprintf(buf, sizeof buf, "%d/%d", std::max<int>(st.hp, 0), st.maxHp);
  number(idx.hpSlot, buf);
  snprintf(buf, sizeof buf, "%02d", std::clamp<int>(st.coin, 0, 99));
  number(idx.coinSlot, buf);

  int x = idx.tagSlot.x;
  for (int i = 0; i < st.tagCount; ++i) {
    const uint8_t t = st.tags[i];
    if (t >= tagSprites.size() || tagSprites[t].w == 0) continue;
    const Sprite& s = tagSprites[t];
    if (x + s.w > idx.tagSlot.x + idx.tagSlot.w) break;
    if (y >= idx.tagSlot.y && y < idx.tagSlot.y + s.h) {
      for (int dx = 0; dx < s.w; ++dx) {
        if (x + dx < kScreenW) setBit(row, x + dx, s.get(dx, y - idx.tagSlot.y));
      }
    }
    x += s.w + idx.tagGap;
  }
}

bool Player::render(Reader& r, RowSink& sink) const {
  char path[96];
  const Node& n = node();
  if (scr.kind == ScreenKind::Act) {
    snprintf(path, sizeof path, "nodes/%s/act.bin", n.id.c_str());
    return streamFull(r, path, sink);
  }
  if (scr.kind == ScreenKind::Page) {
    pagePath(path, sizeof path, scr.a);
    return streamFull(r, path, sink);
  }
  if (scr.kind == ScreenKind::Oaths) return renderOaths(r, sink);

  // Choice screen: card (with HUD) on top, the strip below at stripY.
  const int cv = cardVariant();
  if (cv < 0) {
    snprintf(path, sizeof path, "nodes/%s/card.bin", n.id.c_str());
  } else {
    snprintf(path, sizeof path, "nodes/%s/card_v%d.bin", n.id.c_str(), cv + 1);
  }
  bool ok = r.open(path);
  BinHeader h;
  ok = ok && readHeader(r, h);
  uint8_t row[kRowBytes];
  const int cardRows = std::min<int>(ok ? h.h : 0, idx.stripY);
  for (int y = 0; y < idx.stripY; ++y) {
    memset(row, 0xFF, sizeof row);
    if (ok && y < cardRows) {
      ok = readRow(r, h, row);
      applyHud(row, y);
    }
    sink.row(y, row);
  }
  r.close();

  const bool options = scr.kind == ScreenKind::Options;
  if (options) {
    snprintf(path, sizeof path, "nodes/%s/l2_%d.bin", n.id.c_str(), scr.a + 1);
  } else {
    snprintf(path, sizeof path, "nodes/%s/l1.bin", n.id.c_str());
  }
  bool strip = r.open(path);
  BinHeader sh;
  strip = strip && readHeader(r, sh);
  const std::vector<Rect>& rows = options ? idx.l2Rows : idx.l1Rows;
  const int hi = options ? scr.b : scr.a;
  for (int y = idx.stripY; y < kScreenH; ++y) {
    const int ly = y - idx.stripY;
    memset(row, 0xFF, sizeof row);
    if (strip && ly < sh.h) {
      strip = readRow(r, sh, row);
      if (options) {
        for (int o = 0; o < kOptions && o < static_cast<int>(rows.size()); ++o) {
          if (!available(scr.a, o) && inRows(rows[o], ly)) fadeRow(row, rows[o], ly);
        }
      }
      if (hi < static_cast<int>(rows.size()) && inRows(rows[hi], ly)) invertRow(row, rows[hi]);
    }
    sink.row(y, row);
  }
  r.close();
  return ok && strip;
}

// Oaths and Echoes: the background, with full-width row sprites stacked from
// oathsTop (headers, held tags in held order, held threads in table order),
// stopping at the first that does not fit. Rows replace whole screen rows, so
// the frame streams top to bottom with one file open at a time.
bool Player::renderOaths(Reader& r, RowSink& sink) const {
  struct Entry {
    char path[96];
    uint16_t h;
  };
  std::vector<Entry> entries;
  int y = idx.oathsTop;
  bool full = false;
  auto add = [&](const char* path) {
    if (full) return;
    BinHeader h;
    const bool ok = r.open(path) && readHeader(r, h);
    r.close();
    if (!ok) return;
    if (y + h.h > idx.oathsBottom) {
      full = true;
      return;
    }
    Entry e{};
    snprintf(e.path, sizeof e.path, "%s", path);
    e.h = h.h;
    entries.push_back(e);
    y += h.h;
  };
  char name[80];
  char path[96];
  std::vector<int> tagRows;
  for (int i = 0; i < st.tagCount; ++i) {
    const uint8_t t = st.tags[i];
    if (t < idx.tagInfo.size() && idx.tagInfo[t].hasRow) tagRows.push_back(t);
  }
  std::vector<int> echoes;
  for (size_t t = 0; t < idx.threadNames.size() && t < 64; ++t) {
    if (idx.echoRow[t] && (st.threads >> t & 1)) echoes.push_back(static_cast<int>(t));
  }
  if (tagRows.empty() && echoes.empty()) {
    add("hud/oaths/none.bin");
  }
  if (!tagRows.empty()) {
    add("hud/oaths/head_oaths.bin");
    for (int t : tagRows) {
      lowerInto(idx.tagInfo[t].name, name, sizeof name);
      snprintf(path, sizeof path, "hud/oaths/tag_%s.bin", name);
      add(path);
    }
  }
  if (!echoes.empty()) {
    add("hud/oaths/head_echoes.bin");
    for (int t : echoes) {
      lowerInto(idx.threadNames[t], name, sizeof name);
      snprintf(path, sizeof path, "hud/oaths/echo_%s.bin", name);
      add(path);
    }
  }
  const int end = y;

  uint8_t row[kRowBytes];
  BinHeader bg;
  bool ok = r.open("hud/oaths/bg.bin") && readHeader(r, bg);
  int sy = 0;
  for (; sy < idx.oathsTop; ++sy) {
    memset(row, 0xFF, sizeof row);
    if (ok && sy < bg.h) ok = readRow(r, bg, row);
    sink.row(sy, row);
  }
  r.close();
  for (const Entry& e : entries) {
    BinHeader h;
    bool eok = r.open(e.path) && readHeader(r, h);
    for (int k = 0; k < e.h; ++k, ++sy) {
      memset(row, 0xFF, sizeof row);
      if (eok) eok = readRow(r, h, row);
      sink.row(sy, row);
    }
    r.close();
    ok = ok && eok;
  }
  bool rest = r.open("hud/oaths/bg.bin") && readHeader(r, bg);
  for (int k = 0; k < end && rest; ++k) {
    if (k < bg.h) rest = readRow(r, bg, row);
  }
  for (; sy < kScreenH; ++sy) {
    memset(row, 0xFF, sizeof row);
    if (rest && sy < bg.h) rest = readRow(r, bg, row);
    sink.row(sy, row);
  }
  r.close();
  return ok && rest;
}

size_t Player::save(uint8_t* out, size_t cap, uint64_t packHash) const {
  Out o{out, cap};
  o.put("IHS1", 4);
  o.u16(1);
  o.u64(packHash);
  o.u16(nodeIx);
  // The Oaths screen is a view over the choice; resume on the stance.
  o.u8(static_cast<uint8_t>(scr.kind == ScreenKind::Oaths ? ScreenKind::Stances : scr.kind));
  o.u8(scr.a);
  o.u8(scr.b);
  o.i16(st.hp);
  o.i16(st.maxHp);
  o.i16(st.coin);
  o.u64(st.threads);
  o.u8(st.tagCount);
  for (int i = 0; i < st.tagCount; ++i) o.u8(st.tags[i]);
  o.u16(history);
  return o.at <= cap ? o.at : 0;
}

bool Player::load(const uint8_t* data, size_t len, uint64_t packHash) {
  Cursor c{data, len};
  uint8_t magic[4];
  if (!c.take(magic, 4) || memcmp(magic, "IHS1", 4) != 0 || c.u16() != 1) return false;
  if (c.u64() != packHash) return false;
  const uint16_t n = c.u16();
  Screen s;
  const uint8_t kind = c.u8();
  s.a = c.u8();
  s.b = c.u8();
  State ns;
  ns.hp = c.i16();
  ns.maxHp = c.i16();
  ns.coin = c.i16();
  ns.threads = c.u64();
  ns.tagCount = c.u8();
  if (ns.tagCount > kMaxTags) return false;
  for (int i = 0; i < ns.tagCount; ++i) {
    ns.tags[i] = c.u8();
    if (ns.tags[i] >= idx.tagInfo.size()) return false;
  }
  const uint16_t hist = c.u16();
  if (!c.ok || n >= idx.nodes.size() || kind > static_cast<uint8_t>(ScreenKind::Options)) return false;
  s.kind = static_cast<ScreenKind>(kind);

  // Apply, then check the screen is valid for this node.
  const uint16_t oldNode = nodeIx;
  const Screen oldScr = scr;
  const State oldSt = st;
  nodeIx = n;
  scr = s;
  st = ns;
  bool valid = true;
  switch (s.kind) {
    case ScreenKind::Act:
      valid = node().actCard;
      break;
    case ScreenKind::Page:
      valid = s.a < std::max<int>(pageCount(), 1);
      break;
    case ScreenKind::Stances:
      valid = !node().ending && s.a < kStances;
      break;
    case ScreenKind::Options:
      valid = !node().ending && s.a < kStances && s.b < kOptions;
      break;
  }
  if (!valid) {
    nodeIx = oldNode;
    scr = oldScr;
    st = oldSt;
    return false;
  }
  history = hist;
  return true;
}

}  // namespace ih
