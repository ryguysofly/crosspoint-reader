#pragma once
// Infinite Hero gamebook runtime: plays a pack built by the Infinite Hero
// studio (play.bin + pre-rendered 1-bit .bin bitmaps). A line-for-line port of
// the reference runtime in the studio (crates/ih-play/src/runtime.rs); host
// tests replay the studio's golden traces against it.
//
// No Arduino or firmware includes: files come through ih::Reader and frames
// leave row by row through ih::RowSink, so no full-screen buffer is needed.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ih {

constexpr int kScreenW = 480;
constexpr int kScreenH = 800;
constexpr int kRowBytes = kScreenW / 8;
constexpr uint8_t kNone = 0xFF;
constexpr int kStances = 4;
constexpr int kOptions = 3;
constexpr int kMaxTags = 16;

struct Rect {
  uint16_t x = 0, y = 0, w = 0, h = 0;
};

struct Option {
  uint16_t next = 0;
  int16_t hpDelta = 0;
  int16_t coinDelta = 0;
  uint8_t reqTag = kNone;
  uint8_t reqThread = kNone;
  uint8_t setThread = kNone;
  uint8_t addTag = kNone;
  uint8_t removeTag = kNone;
};

struct Variant {
  uint64_t need = 0;  // threads that must all be held
  uint8_t pages = 0;  // 0: no bitmaps, use the default pages
};

struct CardVariant {
  uint64_t need = 0;  // threads that must all be held
  bool hasBitmap = false;
};

struct Node {
  std::string id;
  bool actCard = false;
  bool ending = false;
  uint8_t pages = 0;
  std::vector<Variant> passage;
  std::vector<CardVariant> cards;
  uint8_t stanceCount = 0;
  uint8_t optionCount[kStances] = {};
  Option options[kStances][kOptions];
};

struct TagInfo {
  std::string name;
  bool hasSprite = false;  // hud/tags/<name>.bin
  bool hasRow = false;     // hud/oaths/tag_<name>.bin
};

// play.bin, parsed (format: docs/pack-format.md in the studio repo).
struct Index {
  std::string title;
  uint16_t start = 0;
  int16_t hp = 0, maxHp = 0, coin = 0;
  std::vector<uint8_t> tags;
  uint64_t threads = 0;
  uint16_t stripY = 0, stripH = 0;
  Rect hpSlot, coinSlot, tagSlot;
  uint16_t tagGap = 0, cellW = 0, cellH = 0;
  std::vector<Rect> l1Rows, l2Rows;
  std::vector<TagInfo> tagInfo;
  std::vector<std::string> threadNames;
  std::vector<uint8_t> echoRow;  // per thread: hud/oaths/echo_<name>.bin exists
  // Oaths and Echoes screen (play.bin version 2); rows stack in [oathsTop, oathsBottom).
  bool hasOaths = false;
  uint16_t oathsTop = 0, oathsBottom = 0;
  std::vector<Node> nodes;

  bool parse(const uint8_t* data, size_t len);
};

// Reads just the title of a play.bin (for library lists).
bool readTitle(const uint8_t* data, size_t len, std::string& out);

uint64_t fnv1a64(const uint8_t* data, size_t len, uint64_t h = 0xcbf29ce484222325ULL);

enum class Button : uint8_t { Prev, Next, Confirm, Back };
enum class Refresh : uint8_t { None, Strip, Full };
enum class ScreenKind : uint8_t { Act, Page, Stances, Options, Oaths };

struct Screen {
  ScreenKind kind = ScreenKind::Page;
  uint8_t a = 0;  // page index, or stance
  uint8_t b = 0;  // option
  bool operator==(const Screen& o) const { return kind == o.kind && a == o.a && b == o.b; }
  bool operator!=(const Screen& o) const { return !(*this == o); }
};

struct State {
  int16_t hp = 0, maxHp = 0, coin = 0;
  uint64_t threads = 0;
  uint8_t tags[kMaxTags] = {};
  uint8_t tagCount = 0;
  bool hasTag(uint8_t t) const;
};

// Opens pack files by path relative to the pack root ("nodes/a1/p01.bin").
class Reader {
 public:
  virtual ~Reader() = default;
  virtual bool open(const char* relPath) = 0;
  virtual size_t read(uint8_t* buf, size_t len) = 0;
  virtual void close() = 0;
};

// Receives a frame top to bottom, one 60-byte row at a time (MSB = leftmost
// pixel, 1 = white).
class RowSink {
 public:
  virtual ~RowSink() = default;
  virtual void row(int y, const uint8_t* bits) = 0;
};

// A small 1-bit image held in RAM (HUD digits and tag sprites). 1 = white.
struct Sprite {
  uint16_t w = 0, h = 0;
  std::vector<uint8_t> bits;
  bool get(int x, int y) const;
};

class Player {
 public:
  explicit Player(const Index& index);

  // Loads hud/digits.bin and every tag sprite. Call once per pack.
  bool loadSprites(Reader& r);
  // Starts a new game at the start node.
  void reset();
  Refresh press(Button b);
  // Writes the current frame to `sink`. Returns false if a file is missing.
  bool render(Reader& r, RowSink& sink) const;

  bool finished() const;
  bool available(int stance, int option) const;
  uint8_t pageCount() const;
  const Node& node() const { return idx.nodes[nodeIx]; }
  uint16_t nodeIndex() const { return nodeIx; }
  const Screen& screen() const { return scr; }
  const State& state() const { return st; }
  uint16_t choices() const { return history; }

  // The strip's screen rectangle (for a partial refresh).
  Rect stripRect() const;

  // Save files: a few dozen bytes. `packHash` ties a save to its play.bin.
  static constexpr size_t kSaveMax = 64;
  size_t save(uint8_t* out, size_t cap, uint64_t packHash) const;
  bool load(const uint8_t* data, size_t len, uint64_t packHash);

 private:
  const Index& idx;
  uint16_t nodeIx = 0;
  Screen scr;
  State st;
  uint16_t history = 0;
  Sprite digits;
  std::vector<Sprite> tagSprites;

  void enter(uint16_t node);
  int passageVariant() const;  // -1: default pages
  int cardVariant() const;     // -1: card.bin
  bool stanceOpen(int s) const;
  int step(int from, int len, int dir, bool stances, int stance) const;
  void pagePath(char* out, size_t cap, int page) const;
  bool streamFull(Reader& r, const char* path, RowSink& sink) const;
  bool renderOaths(Reader& r, RowSink& sink) const;
  void applyHud(uint8_t* row, int y) const;
};

}  // namespace ih
