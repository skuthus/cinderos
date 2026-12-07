#pragma once

#include <cstddef>
#include <string>
#include <vector>

#ifdef KINDLE_PW1_NATIVE
#include <FreeInkUIGfxRenderer.h>

#include <atomic>
#endif

#include "activities/Activity.h"

// Multi-line Editorial Notepad activity tailored for Kindle Keyboard 3 & Kindle DXG.
// Supports physical QWERTY typing, real Enter newlines, word-wrapped multi-line canvas
// with subtle ruled lines, 4-way D-pad cursor navigation (with hold-to-repeat),
// optional pinned quote context box, compact Sym symbol picker, and unsaved-changes guard.
// Returns KeyboardResult{text} via ActivityResult on Save, or isCancelled=true on Cancel/Discard.
class NoteEditorActivity final : public Activity {
 public:
  NoteEditorActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string title,
                     std::string initialText = "", std::string bookContext = "", std::string quoteContext = "",
                     size_t maxLength = 4000);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  struct WrappedLine {
    size_t start = 0;  // inclusive byte index into text_
    size_t end = 0;    // exclusive byte index (excludes trailing '\n')
    bool hardBreak = false;
  };

  struct LayoutMetrics {
    bool isDxg = false;
    int pageW = 600;
    int pageH = 800;
    int leftX = 28;
    int rightX = 572;
    int innerW = 544;
    int bodyFontId = 0;
    int bodyLH = 24;
    int lineStep = 30;
    int textTop = 100;
    int textBottom = 680;
    int visibleLines = 12;
    int btnY = 700;
    int btnH = 40;
    int footTop = 752;
#ifdef KINDLE_PW1_NATIVE
    int kbTrayTop = 610;
#endif
  };

  std::string title_;
  std::string text_;
  std::string initialText_;
  std::string bookContext_;
  std::string quoteContext_;
  size_t maxLength_ = 4000;

  size_t cursorPos_ = 0;
  int desiredCursorX_ = -1;
  int scrollLine_ = 0;

  bool inActionBar_ = false;
  int actionBtn_ = 0;       // 0 = SAVE NOTE, 1 = CANCEL
  bool discardConfirm_ = false;
  bool symOpen_ = false;
  int symIndex_ = 0;
  bool firstRender_ = true;
#ifdef KINDLE_PW1_NATIVE
  freeink::ui::KeyboardLayoutId kbLayoutId_ = freeink::ui::KeyboardLayoutId::QwertyEn;
  bool kbShowLangKey_ = false;
  bool kbShift_ = false;
  bool kbSymbols_ = false;
  bool freeScroll_ = false;
  // 56+ slots hold all 48 keys on Cyrillic/Arabic layouts plus the action bar buttons.
  freeink::ui::InteractionBuffer<64> interactions_{};
  freeink::ui::TouchHoldRouter touchRouter_{};
  std::atomic<bool> interactionsReady_{false};
#endif

#ifndef KINDLE_PW1_NATIVE
  // Hold-to-repeat tracking for D-pad navigation in the notepad
  int heldDir_ = -1;  // 0=Left, 1=Right, 2=Up, 3=Down
  unsigned long dirHoldStartMs_ = 0;
  unsigned long dirLastRepeatMs_ = 0;
#endif

  LayoutMetrics computeLayout() const;
#ifdef KINDLE_PW1_NATIVE
  const freeink::ui::KeyboardLayout& currentKeyboardLayout() const;
  freeink::ui::Rect keyboardRect() const;
  bool activateTouchKey(int16_t value, bool longPress);
  void handleBackAction();
#endif
  std::vector<WrappedLine> buildWrappedLines(int maxWidth, int fontId) const;
  void findCursorLineCol(const std::vector<WrappedLine>& lines, int fontId, int& outLine, int& outPixelX) const;
  size_t bytePosForPixelX(const WrappedLine& line, int fontId, int targetX) const;
  void ensureCursorVisible(const std::vector<WrappedLine>& lines, int visibleLines, int cursorLine);

  static size_t utf8Prev(const std::string& s, size_t pos);
  static size_t utf8Next(const std::string& s, size_t pos);
  void insertUtf8(const char* s);
  bool backspaceUtf8();

  void moveCursorLeft();
  void moveCursorRight();
  void moveCursorVertical(int delta);
  void finishSave();
  void finishCancel();
};
