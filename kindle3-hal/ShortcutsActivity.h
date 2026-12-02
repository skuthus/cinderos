#pragma once

#include "activities/Activity.h"

// Single-page Editorial Keyboard Shortcuts reference card for CinderOS (K3 & DXG).
// Opened globally via Shift+. / Sym+. / Alt+. / ?, Reader Menu, or Settings -> Controls.
class ShortcutsActivity final : public Activity {
 public:
  ShortcutsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  bool swallowInitialRelease_ = false;
};
