#include "GamebookPlayerActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "fontIds.h"

namespace {

constexpr size_t kMaxIndexBytes = 64 * 1024;
constexpr unsigned long kExitHoldMs = 800;

// Pack files through the HAL (which owns the storage mutex). One file open at a
// time; the player opens, streams and closes each bitmap.
class StorageReader final : public ih::Reader {
 public:
  explicit StorageReader(const std::string& root) : root_(root) {}
  bool open(const char* rel) override {
    close();
    char path[160];
    snprintf(path, sizeof path, "%s/%s", root_.c_str(), rel);
    file_ = Storage.open(path);
    if (!file_) LOG_ERR("IH", "missing %s", path);
    return static_cast<bool>(file_);
  }
  size_t read(uint8_t* buf, size_t len) override {
    if (!file_) return 0;
    const int n = file_.read(buf, len);
    return n > 0 ? static_cast<size_t>(n) : 0;
  }
  void close() override {
    if (file_) file_.close();
  }
  ~StorageReader() override { close(); }

 private:
  const std::string& root_;
  HalFile file_;
};

// Rows go straight into the framebuffer (cleared to white first); only ink
// pixels are drawn.
class FramebufferSink final : public ih::RowSink {
 public:
  explicit FramebufferSink(const GfxRenderer& r) : r_(r) {}
  void row(const int y, const uint8_t* bits) override {
    for (int b = 0; b < ih::kRowBytes; ++b) {
      const uint8_t v = bits[b];
      if (v == 0xFF) continue;
      for (int i = 0; i < 8; ++i) {
        if (!(v & (0x80 >> i))) r_.drawPixel(b * 8 + i, y, true);
      }
    }
  }

 private:
  const GfxRenderer& r_;
};

}  // namespace

GamebookPlayerActivity::GamebookPlayerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                               std::string packDir, const bool resume)
    : Activity("GamebookPlayer", renderer, mappedInput), packDir(std::move(packDir)), resume(resume) {}

bool GamebookPlayerActivity::loadPack() {
  const std::string path = packDir + "/play.bin";
  HalFile f = Storage.open(path.c_str());
  if (!f) return false;
  const size_t size = f.fileSize();
  if (size == 0 || size > kMaxIndexBytes) {
    f.close();
    return false;
  }
  // Freed when the index is parsed; the parsed index (a few KB for a full run)
  // lives for the activity.
  auto bytes = makeUniqueNoThrow<uint8_t[]>(size);
  if (!bytes) {
    f.close();
    return false;
  }
  const bool read = f.read(bytes.get(), size) == static_cast<int>(size);
  f.close();
  if (!read) return false;

  index = makeUniqueNoThrow<ih::Index>();
  if (!index || !index->parse(bytes.get(), size)) return false;
  packHash = ih::fnv1a64(bytes.get(), size);
  player = makeUniqueNoThrow<ih::Player>(*index);
  if (!player) return false;
  StorageReader reader(packDir);
  if (!player->loadSprites(reader)) return false;

  if (resume) {
    uint8_t save[ih::Player::kSaveMax];
    HalFile s = Storage.open(savePath().c_str());
    if (s) {
      const int n = s.read(save, sizeof save);
      s.close();
      if (n <= 0 || !player->load(save, static_cast<size_t>(n), packHash)) {
        LOG_INF("IH", "save does not match this pack; starting over");
        player->reset();
      }
    }
  }
  savedChoices = player->choices();
  return true;
}

void GamebookPlayerActivity::onEnter() {
  Activity::onEnter();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  loadFailed = !loadPack();
  if (loadFailed) LOG_ERR("IH", "cannot open pack %s", packDir.c_str());
  pending = ih::Refresh::Full;
  forceHalf = true;
  pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
  requestUpdate();
}

void GamebookPlayerActivity::onExit() {
  saveGame();
  player.reset();
  index.reset();
  Activity::onExit();
}

void GamebookPlayerActivity::prepareForSleep() { saveGame(); }

void GamebookPlayerActivity::saveGame() {
  if (!player || !saveDirty) return;
  uint8_t buf[ih::Player::kSaveMax];
  const size_t n = player->save(buf, sizeof buf, packHash);
  if (n == 0) return;
  const std::string tmp = packDir + "/save.tmp";
  HalFile f = Storage.open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) {
    LOG_ERR("IH", "cannot write %s", tmp.c_str());
    return;
  }
  const bool ok = f.write(buf, n) == n;
  f.close();
  if (ok && Storage.replaceFile(tmp.c_str(), savePath().c_str())) {
    saveDirty = false;
    savedChoices = player->choices();
  }
}

void GamebookPlayerActivity::deleteSave() {
  saveDirty = false;
  if (Storage.exists(savePath().c_str())) Storage.remove(savePath().c_str());
}

void GamebookPlayerActivity::press(const ih::Button b) {
  ih::Refresh r;
  bool done = false;
  {
    RenderLock lock(*this);
    if (player->finished() && (b == ih::Button::Next || b == ih::Button::Confirm)) {
      done = true;
    } else {
      const bool wasAct = player->screen().kind == ih::ScreenKind::Act;
      r = player->press(b);
      if (r == ih::Refresh::None) return;
      saveDirty = true;
      pending = r;
      // Act cards are full-bleed art: clear ghosting when one appears or leaves.
      forceHalf = wasAct || player->screen().kind == ih::ScreenKind::Act;
    }
  }
  if (done) {
    deleteSave();  // the run is over; the library offers a new game
    finish();
    return;
  }
  if (player->choices() != savedChoices) saveGame();
  requestUpdate();
}

void GamebookPlayerActivity::loop() {
  if (loadFailed || !player) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      finish();
    }
    return;
  }
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Back, kExitHoldMs)) {
    saveDirty = true;
    saveGame();
    finish();
    return;
  }
  using B = MappedInputManager::Button;
  if (mappedInput.wasPressed(B::Left) || mappedInput.wasPressed(B::PageBack) || mappedInput.wasPressed(B::Up)) {
    press(ih::Button::Prev);
  } else if (mappedInput.wasPressed(B::Right) || mappedInput.wasPressed(B::PageForward) ||
             mappedInput.wasPressed(B::Down)) {
    press(ih::Button::Next);
  } else if (mappedInput.wasPressed(B::Confirm)) {
    press(ih::Button::Confirm);
  } else if (mappedInput.wasReleased(B::Back)) {
    press(ih::Button::Back);
  }
}

void GamebookPlayerActivity::render(RenderLock&&) {
  renderer.clearScreen();
  if (loadFailed || !player) {
    const int top = (renderer.getScreenHeight() - renderer.getLineHeight(UI_10_FONT_ID)) / 2;
    renderer.drawCenteredText(UI_10_FONT_ID, top, "Cannot open this gamebook", true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_10_FONT_ID, top + 40, "Push it again from the studio", true);
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    return;
  }

  StorageReader reader(packDir);
  FramebufferSink sink(renderer);
  if (!player->render(reader, sink)) LOG_ERR("IH", "missing bitmap at node %s", player->node().id.c_str());

  if (pending == ih::Refresh::Strip) {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  } else if (forceHalf) {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
  } else {
    const auto mode = pagesUntilFullRefresh <= 1 ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
    renderer.displayBuffer(mode);
    pagesUntilFullRefresh = pagesUntilFullRefresh <= 1 ? SETTINGS.getRefreshFrequency() : pagesUntilFullRefresh - 1;
  }
  pending = ih::Refresh::Full;
  forceHalf = false;
}
