#include "GamebookLibraryActivity.h"

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <InfiniteHero.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>

#include "GamebookPlayerActivity.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"

namespace fui = freeink::ui;

namespace {
constexpr char kPacksDir[] = "/InfiniteHero/packs";
constexpr size_t kTitleProbe = 300;  // magic + version + a title of up to 255 bytes
}  // namespace

GamebookLibraryActivity::GamebookLibraryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("GamebookLibrary", renderer, mappedInput) {}

void GamebookLibraryActivity::onEnter() {
  UiListActivity::onEnter();
  scan();
  nav.reset(0);
}

void GamebookLibraryActivity::scan() {
  struct Pack {
    std::string title, dir;
    bool saved;
  };
  std::vector<Pack> packs;
  auto root = Storage.open(kPacksDir);
  if (root && root.isDirectory()) {
    char name[64];
    for (auto entry = root.openNextFile(); entry; entry = root.openNextFile()) {
      if (!entry.isDirectory()) continue;
      entry.getName(name, sizeof name);
      entry.close();
      if (name[0] == '.') continue;
      const std::string dir = std::string(kPacksDir) + "/" + name;
      HalFile f = Storage.open((dir + "/play.bin").c_str());
      if (!f) continue;
      uint8_t head[kTitleProbe];
      const int n = f.read(head, sizeof head);
      f.close();
      std::string title;
      if (n <= 0 || !ih::readTitle(head, static_cast<size_t>(n), title) || title.empty()) title = name;
      packs.push_back({title, dir, Storage.exists((dir + "/save.bin").c_str())});
    }
  }
  if (root) root.close();
  std::sort(packs.begin(), packs.end(), [](const Pack& a, const Pack& b) { return a.title < b.title; });

  rows.clear();
  for (const auto& p : packs) {
    if (p.saved) rows.push_back({"Continue: " + p.title, p.dir, true});
    rows.push_back({(p.saved ? "New game: " : "") + p.title, p.dir, false});
  }
  items.assign(rows.size(), fui::ListItem{});
  for (size_t i = 0; i < rows.size(); ++i) {
    items[i].label = rows[i].label.c_str();
    items[i].actionValue = static_cast<int16_t>(i);
  }
}

void GamebookLibraryActivity::activateIndex(const int index) {
  if (index < 0 || index >= static_cast<int>(rows.size())) return;
  app.clearTapFlash();
  const Row& row = rows[index];
  if (!row.resume && Storage.exists((row.dir + "/save.bin").c_str())) {
    Storage.remove((row.dir + "/save.bin").c_str());
  }
  auto player = makeUniqueNoThrow<GamebookPlayerActivity>(renderer, mappedInput, row.dir, row.resume);
  if (!player) {
    LOG_ERR("IH", "OOM: gamebook player");
    return;
  }
  startActivityForResult(std::move(player), [this](const ActivityResult&) {
    scan();
    nav.reset(0);
  });
}

void GamebookLibraryActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  if (items.empty()) {
    screen.centeredText("No gamebooks yet. Push one from the Infinite Hero studio.", screen.theme().bodyText);
    return;
  }
  fui::ListProps props;
  props.items = items.data();
  props.count = static_cast<uint16_t>(items.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}
