#pragma once

#include <string>
#include <vector>

#include "activities/UiListActivity.h"

// Lists the Infinite Hero packs in /InfiniteHero/packs. A pack with a saved
// game gets two rows: Continue and New game.
class GamebookLibraryActivity final : public UiListActivity {
 public:
  explicit GamebookLibraryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;

 private:
  struct Row {
    std::string label;
    std::string dir;
    bool resume = false;
  };
  std::vector<Row> rows;
  std::vector<freeink::ui::ListItem> items;

  void scan();
  int listCount() const override { return static_cast<int>(items.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override { return "Gamebooks"; }
};
