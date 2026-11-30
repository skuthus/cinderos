#pragma once
#include "activities/UiListActivity.h"

// Clock configuration under System settings: timezone, DST, 12/24-hour format,
// home-header display, manual Set Date & Time (essential for offline/DXG Kindles),
// and optional NTP sync.
class ClockSettingsActivity final : public UiListActivity {
 public:
  explicit ClockSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  static constexpr int ITEM_COUNT = 6;

  void onEnter() override;

 private:
  int listCount() const override { return ITEM_COUNT; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;

  char manualDateTime_[28] = {0};
  char syncTime_[9] = {0};
  freeink::ui::ListItem rowItems_[ITEM_COUNT]{};
};
