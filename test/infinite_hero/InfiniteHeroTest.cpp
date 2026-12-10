// Parity with the Infinite Hero studio's reference runtime.
//
// Needs a built pack and golden traces from the studio:
//   ih build <run>/story.json --out <run>/pack
//   ih trace <run> --seed 1 --out trace_1.txt
// then run with IH_PACK=<run>/pack IH_TRACES=trace_1.txt,trace_2.txt.
// Without IH_PACK the parity tests are skipped.

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "InfiniteHero.h"

namespace {

class FileReader : public ih::Reader {
 public:
  explicit FileReader(std::string root) : root_(std::move(root)) {}
  bool open(const char* rel) override {
    close();
    f_ = std::fopen((root_ + "/" + rel).c_str(), "rb");
    return f_ != nullptr;
  }
  size_t read(uint8_t* buf, size_t len) override { return f_ ? std::fread(buf, 1, len, f_) : 0; }
  void close() override {
    if (f_) std::fclose(f_);
    f_ = nullptr;
  }
  ~FileReader() override { close(); }

 private:
  std::string root_;
  FILE* f_ = nullptr;
};

class HashSink : public ih::RowSink {
 public:
  uint64_t h = 0xcbf29ce484222325ULL;
  int rows = 0;
  void row(int y, const uint8_t* bits) override {
    EXPECT_EQ(y, rows);
    h = ih::fnv1a64(bits, ih::kRowBytes, h);
    rows++;
  }
};

std::vector<uint8_t> slurp(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), {}};
}

std::string screenStr(const ih::Screen& s) {
  char b[32];
  switch (s.kind) {
    case ih::ScreenKind::Act:
      return "act";
    case ih::ScreenKind::Page:
      snprintf(b, sizeof b, "page:%d", s.a);
      return b;
    case ih::ScreenKind::Stances:
      snprintf(b, sizeof b, "stance:%d", s.a);
      return b;
    case ih::ScreenKind::Options:
      snprintf(b, sizeof b, "option:%d.%d", s.a, s.b);
      return b;
    case ih::ScreenKind::Oaths:
      snprintf(b, sizeof b, "oaths:%d", s.a);
      return b;
  }
  return "?";
}

const char* refreshStr(ih::Refresh r) {
  return r == ih::Refresh::None ? "none" : r == ih::Refresh::Strip ? "strip" : "full";
}

std::string frameHash(const ih::Player& p, FileReader& r) {
  HashSink sink;
  EXPECT_TRUE(p.render(r, sink));
  EXPECT_EQ(sink.rows, ih::kScreenH);
  char b[20];
  snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(sink.h));
  return b;
}

const char* packDir() { return std::getenv("IH_PACK"); }

}  // namespace

TEST(InfiniteHero, RejectsGarbage) {
  ih::Index idx;
  const uint8_t junk[] = {'I', 'H', 'P', '1', 2, 0};
  EXPECT_FALSE(idx.parse(junk, sizeof junk));
  EXPECT_FALSE(idx.parse(nullptr, 0));
}

TEST(InfiniteHero, FnvMatchesStudio) {
  EXPECT_EQ(ih::fnv1a64(nullptr, 0), 0xcbf29ce484222325ULL);
  const uint8_t a = 'a';
  EXPECT_EQ(ih::fnv1a64(&a, 1), 0xaf63dc4c8601ec8cULL);
}

TEST(InfiniteHero, ReplaysStudioTraces) {
  if (!packDir()) GTEST_SKIP() << "set IH_PACK and IH_TRACES";
  const auto bytes = slurp(std::string(packDir()) + "/play.bin");
  ih::Index idx;
  ASSERT_TRUE(idx.parse(bytes.data(), bytes.size()));
  FileReader reader(packDir());
  const uint64_t packHash = ih::fnv1a64(bytes.data(), bytes.size());

  std::stringstream list(std::getenv("IH_TRACES") ? std::getenv("IH_TRACES") : "");
  std::string file;
  int traces = 0;
  while (std::getline(list, file, ',')) {
    SCOPED_TRACE(file);
    std::ifstream in(file);
    ASSERT_TRUE(in) << "missing trace";
    ih::Player p(idx);
    ASSERT_TRUE(p.loadSprites(reader));
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
      std::istringstream f(line);
      std::string button, node, screen, refresh, hash;
      f >> button >> node >> screen >> refresh >> hash;
      ih::Refresh got = ih::Refresh::Full;
      if (button == "next") got = p.press(ih::Button::Next);
      if (button == "prev") got = p.press(ih::Button::Prev);
      if (button == "confirm") got = p.press(ih::Button::Confirm);
      if (button == "back") got = p.press(ih::Button::Back);
      SCOPED_TRACE("line " + std::to_string(n + 1) + ": " + line);
      ASSERT_EQ(p.node().id, node);
      ASSERT_EQ(screenStr(p.screen()), screen);
      ASSERT_STREQ(refreshStr(got), refresh.c_str());
      ASSERT_EQ(frameHash(p, reader), hash);

      // A save taken here resumes on the same frame.
      uint8_t save[ih::Player::kSaveMax];
      const size_t len = p.save(save, sizeof save, packHash);
      ASSERT_GT(len, 0u);
      ih::Player q(idx);
      ASSERT_TRUE(q.loadSprites(reader));
      ASSERT_TRUE(q.load(save, len, packHash));
      if (p.screen().kind == ih::ScreenKind::Oaths) {
        // Oaths is a view over the choice: it resumes on the same stance.
        ASSERT_EQ(screenStr(q.screen()), "stance:" + std::to_string(p.screen().a));
      } else {
        ASSERT_EQ(frameHash(q, reader), hash);
      }
      ASSERT_FALSE(q.load(save, len, packHash + 1));
      n++;
    }
    EXPECT_GT(n, 10);
    EXPECT_TRUE(p.finished());
    traces++;
  }
  EXPECT_GT(traces, 0);
}
