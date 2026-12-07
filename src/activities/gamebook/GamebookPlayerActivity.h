#pragma once

#include <InfiniteHero.h>

#include <memory>
#include <string>

#include "activities/Activity.h"

// Plays one Infinite Hero pack (/InfiniteHero/packs/<id>/). Pages and cards
// are pre-rendered 1-bit bitmaps streamed from the SD card row by row; the
// game rules live in lib/InfiniteHero. Progress is saved to save.bin in the
// pack folder on every choice and when leaving or sleeping.
class GamebookPlayerActivity final : public Activity {
 public:
  GamebookPlayerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string packDir, bool resume);

  void onEnter() override;
  void onExit() override;
  void prepareForSleep() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  std::string packDir;
  bool resume;
  std::unique_ptr<ih::Index> index;
  std::unique_ptr<ih::Player> player;
  uint64_t packHash = 0;
  bool loadFailed = false;
  bool saveDirty = false;
  uint16_t savedChoices = 0;
  ih::Refresh pending = ih::Refresh::Full;
  bool forceHalf = true;
  int pagesUntilFullRefresh = 0;

  bool loadPack();
  void press(ih::Button b);
  void saveGame();
  void deleteSave();
  std::string savePath() const { return packDir + "/save.bin"; }
};
