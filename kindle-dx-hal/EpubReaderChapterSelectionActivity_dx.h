#pragma once
#include <Epub.h>

#include <memory>
#include <string>

#include "activities/UiListActivity.h"

// Kindle DX (824x1200) override of EpubReaderChapterSelectionActivity.h:
// A 1200px tall panel fits ~31 list rows (and up to ~40 at 8pt UI font), exceeding
// upstream's hardcoded TOC_WINDOW = 24 which caused an out-of-bounds read/SIGSEGV on
// any book with > 24 chapters (e.g. The Three-Body Problem with 48 TOC entries).
class EpubReaderChapterSelectionActivity final : public UiListActivity {
  std::shared_ptr<Epub> epub;
  int currentTocIndex = 0;

  static constexpr int TOC_WINDOW = 48;
  std::string windowLabels[TOC_WINDOW];
  freeink::ui::ListItem windowItems[TOC_WINDOW];
  int windowStart = -1;
  int windowCount = 0;
  void refreshTocWindow(int start);

  int listCount() const override { return epub ? epub->getTocItemsCount() : 0; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleButtons() override;
  void drawChrome() override;

 public:
  explicit EpubReaderChapterSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                              const std::shared_ptr<Epub>& epub, int currentTocIndex);
  void onEnter() override;
};
