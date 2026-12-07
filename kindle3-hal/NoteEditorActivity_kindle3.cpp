#include "NoteEditorActivity.h"
#include "KindleTouch.h"
#include <HalGPIO.h>

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>

#include <algorithm>
#include <cstring>
#include <sstream>

#include "KindleKeyboardInput.h"
#include "MappedInputManager.h"
#include "activities/ActivityResult.h"
#include "components/UITheme.h"
#include "fontIds.h"

#ifdef KINDLE_PW1_NATIVE
#include <I18n.h>

#include "HapticFeedback.h"
#include "activities/util/KeyboardLayoutSet.h"
#endif

namespace {

#ifdef KINDLE_PW1_NATIVE
namespace fui = freeink::ui;

constexpr fui::ActionId ACTION_KEY = 1;
constexpr fui::ActionId ACTION_SAVE = 2;
constexpr fui::ActionId ACTION_CANCEL = 3;
constexpr fui::ActionId ACTION_DISCARD_CONFIRM = 4;
constexpr fui::ActionId ACTION_DISCARD_KEEP = 5;

constexpr int KEYBOARD_MIN_GAP = 6;
constexpr int KEYBOARD_PANEL_PADDING = 4;
constexpr uint16_t TOUCH_LONG_PRESS_MS = 350;
// Prevent holding Del from wiping an entire multi-line note in one shot.
constexpr uint16_t TOUCH_DEL_HOLD_DISABLE_MS = 65535;

int keyboardGap(const ThemeMetrics& metrics) { return std::max(metrics.keyboardKeySpacing, KEYBOARD_MIN_GAP); }

int keyboardKeysHeight(const ThemeMetrics& metrics, const int rows) {
  return rows * metrics.keyboardKeyHeight + (rows > 1 ? (rows - 1) * keyboardGap(metrics) : 0) +
         KEYBOARD_PANEL_PADDING * 2;
}

fui::StyleSet editorialActionButtonStyles(const bool primaryFilled) {
  fui::StyleSet styles;
  styles.explicitlySet = true;
  const fui::Color restBg = primaryFilled ? fui::Color::Black : fui::Color::White;
  const fui::Color restFg = primaryFilled ? fui::Color::White : fui::Color::Black;
  const fui::Color activeBg = primaryFilled ? fui::Color::White : fui::Color::Black;
  const fui::Color activeFg = primaryFilled ? fui::Color::Black : fui::Color::White;
  auto setBox = [](fui::BoxStyle& box, const fui::Color bg, const fui::Color fg) {
    box.background = fui::Paint::solid(bg);
    box.foreground = fui::Paint::solid(fg);
    box.border = fui::Paint::solid(fui::Color::Black);
    box.borderWidth = 1;
  };
  setBox(styles.normal, restBg, restFg);
  setBox(styles.selected, activeBg, activeFg);
  setBox(styles.focused, activeBg, activeFg);
  setBox(styles.active, activeBg, activeFg);
  setBox(styles.disabled, restBg, fui::Color::LightGray);
  return styles;
}

#else

constexpr unsigned long kNavRepeatDelayMs = 340;
constexpr unsigned long kNavRepeatIntervalMs = 70;

constexpr const char* kSymChars[] = {
    "\xE2\x80\x94",  // — em dash
    "\xE2\x80\xA6",  // … ellipsis
    "\"", "'", "(", ")", "[", "]", ":", ";",
    "!",  "?", "-", "+", "=", "/", "@", "#", "$", "%",
    "&",  "*", "_", "~", "1", "2", "3", "4", "5", "6",
    "7",  "8", "9", "0", ",", "."
};
constexpr int kSymCount = static_cast<int>(sizeof(kSymChars) / sizeof(kSymChars[0]));
constexpr int kSymCols = 12;

#endif

void drawDottedRule(GfxRenderer& renderer, int x1, int x2, int y) {
  for (int x = x1; x <= x2; x += 5) {
    renderer.drawPixel(x, y, true);
  }
}

std::string trimWhitespace(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  size_t b = s.size();
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
  return s.substr(a, b - a);
}

}  // namespace

NoteEditorActivity::NoteEditorActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string title,
                                       std::string initialText, std::string bookContext, std::string quoteContext,
                                       const size_t maxLength)
    : Activity("NoteEditor", renderer, mappedInput),
      title_(std::move(title)),
      text_(initialText),
      initialText_(std::move(initialText)),
      bookContext_(std::move(bookContext)),
      quoteContext_(std::move(quoteContext)),
      maxLength_(maxLength) {}

void NoteEditorActivity::onEnter() {
  Activity::onEnter();
  cursorPos_ = text_.size();
  desiredCursorX_ = -1;
  scrollLine_ = 0;
  inActionBar_ = false;
  actionBtn_ = 0;
  discardConfirm_ = false;
  symOpen_ = false;
  symIndex_ = 0;
  firstRender_ = true;
#ifndef KINDLE_PW1_NATIVE
  heldDir_ = -1;
#endif
  kindle3::keyboard::KeyEvent stale{};
  while (kindle3::keyboard::popKey(stale)) {}
  kindle3::keyboard::setTextInputActive(true);
#ifdef KINDLE_PW1_NATIVE
  kbLayoutId_ = keyboard_layouts::startingLayout();
  const uint16_t enabledLayouts = keyboard_layouts::enabled();
  kbShowLangKey_ = (enabledLayouts & (enabledLayouts - 1)) != 0;
  kbShift_ = text_.empty();
  kbSymbols_ = false;
  freeScroll_ = false;
  touchRouter_.reset();
  touchRouter_.holdMs = TOUCH_LONG_PRESS_MS;
  touchRouter_.overrideHoldMs = TOUCH_DEL_HOLD_DISABLE_MS;
  touchRouter_.overrideValue = fui::QWERTY_KEY_BACKSPACE;
  interactionsReady_.store(false, std::memory_order_release);
#endif
  requestUpdate();
}

void NoteEditorActivity::onExit() {
#ifdef KINDLE_PW1_NATIVE
  touchRouter_.reset();
  interactionsReady_.store(false, std::memory_order_release);
#endif
  kindle3::keyboard::setTextInputActive(false);
  Activity::onExit();
}

size_t NoteEditorActivity::utf8Prev(const std::string& s, size_t pos) {
  if (pos == 0) return 0;
  pos--;
  while (pos > 0 && (static_cast<uint8_t>(s[pos]) & 0xC0) == 0x80) pos--;
  return pos;
}

size_t NoteEditorActivity::utf8Next(const std::string& s, size_t pos) {
  if (pos >= s.size()) return s.size();
  pos++;
  while (pos < s.size() && (static_cast<uint8_t>(s[pos]) & 0xC0) == 0x80) pos++;
  return pos;
}

void NoteEditorActivity::insertUtf8(const char* s) {
  if (!s || !*s) return;
  const size_t n = std::strlen(s);
  if (maxLength_ != 0 && text_.size() + n > maxLength_) return;
  if (cursorPos_ > text_.size()) cursorPos_ = text_.size();
  text_.insert(cursorPos_, s, n);
  cursorPos_ += n;
  desiredCursorX_ = -1;
  inActionBar_ = false;
  discardConfirm_ = false;
#ifdef KINDLE_PW1_NATIVE
  freeScroll_ = false;
#endif
}

bool NoteEditorActivity::backspaceUtf8() {
  if (text_.empty() || cursorPos_ == 0) return false;
  const size_t prev = utf8Prev(text_, cursorPos_);
  text_.erase(prev, cursorPos_ - prev);
  cursorPos_ = prev;
  desiredCursorX_ = -1;
  inActionBar_ = false;
  discardConfirm_ = false;
#ifdef KINDLE_PW1_NATIVE
  freeScroll_ = false;
#endif
  return true;
}

NoteEditorActivity::LayoutMetrics NoteEditorActivity::computeLayout() const {
  LayoutMetrics m;
  m.pageW = renderer.getScreenWidth();
  m.pageH = renderer.getScreenHeight();
#ifdef KINDLE_PW1_NATIVE
  m.isDxg = true;
  const auto& metrics = UITheme::getInstance().getMetrics();

  constexpr int padX = 30;
  m.leftX = padX;
  m.rightX = m.pageW - padX;
  m.innerW = m.rightX - m.leftX;

  m.bodyFontId = UI_12_FONT_ID;
  m.bodyLH = renderer.getLineHeight(m.bodyFontId);
  m.lineStep = m.bodyLH + 9;

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int headerBottom = metrics.topPadding + metrics.headerHeight;
  int y = headerBottom + 10;

  // Meta bar (book title + line/char counter + hairline)
  y += smallLH + 14;

  // Optional pinned quote context block (up to 2 lines on PW1 so canvas stays roomy)
  if (!quoteContext_.empty()) {
    constexpr int quoteIndent = 16;
    const auto qLines = renderer.wrappedText(SMALL_FONT_ID, quoteContext_.c_str(), m.innerW - quoteIndent, 2,
                                             EpdFontFamily::ITALIC);
    const int qCount = std::max(1, static_cast<int>(qLines.size()));
    y += qCount * (smallLH + 3) + 12;
  }

  m.textTop = y + 8;

  // Bottom-up layout: exact FreeInkUI keyboard rect at bottom + action bar directly above it
  const fui::Rect kbRect = keyboardRect();
  m.kbTrayTop = kbRect.y;

  m.btnH = 48;
  m.btnY = m.kbTrayTop - 10 - m.btnH;
  m.footTop = m.kbTrayTop;

  m.textBottom = m.btnY - 10;
  m.visibleLines = std::max(1, (m.textBottom - m.textTop) / m.lineStep);
  return m;
#else
  m.isDxg = (m.pageW >= 750 || m.pageH >= 1000);
  const auto& metrics = UITheme::getInstance().getMetrics();

  const int padX = m.isDxg ? 36 : 24;
  m.leftX = padX;
  m.rightX = m.pageW - padX;
  m.innerW = m.rightX - m.leftX;

  m.bodyFontId = m.isDxg ? UI_12_FONT_ID : UI_10_FONT_ID;
  m.bodyLH = renderer.getLineHeight(m.bodyFontId);
  m.lineStep = m.bodyLH + (m.isDxg ? 12 : 9);

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int headerBottom = metrics.topPadding + metrics.headerHeight;
  int y = headerBottom + (m.isDxg ? 14 : 10);

  // Meta bar (book title + line/char counter)
  y += smallLH + (m.isDxg ? 12 : 8);

  // Optional pinned quote context block
  if (!quoteContext_.empty()) {
    const int quoteIndent = m.isDxg ? 18 : 14;
    const auto qLines = renderer.wrappedText(SMALL_FONT_ID, quoteContext_.c_str(), m.innerW - quoteIndent, 3,
                                             EpdFontFamily::ITALIC);
    const int qCount = std::max(1, static_cast<int>(qLines.size()));
    y += qCount * (smallLH + (m.isDxg ? 4 : 3)) + (m.isDxg ? 16 : 12);
  }

  m.textTop = y + (m.isDxg ? 16 : 12);

  m.footTop = m.pageH - (m.isDxg ? 46 : 36);
  m.btnH = m.isDxg ? 42 : 34;
  m.btnY = m.footTop - (m.isDxg ? 14 : 10) - m.btnH;

  int bottomChromeTop = m.btnY - (m.isDxg ? 12 : 8);
  if (symOpen_) {
    const int symRows = (kSymCount + kSymCols - 1) / kSymCols;
    const int symCellH = m.isDxg ? 38 : 30;
    const int symPanelH = symRows * symCellH + (m.isDxg ? 20 : 14);
    bottomChromeTop = m.footTop - symPanelH - (m.isDxg ? 10 : 8);
  }

  m.textBottom = bottomChromeTop;
  m.visibleLines = std::max(3, (m.textBottom - m.textTop) / m.lineStep);
  return m;
#endif
}

std::vector<NoteEditorActivity::WrappedLine> NoteEditorActivity::buildWrappedLines(const int maxWidth,
                                                                                   const int fontId) const {
  std::vector<WrappedLine> lines;
  const size_t n = text_.size();
  size_t pos = 0;

  while (true) {
    // Find end of current logical paragraph (up to '\n' or end of string)
    size_t nl = text_.find('\n', pos);
    const bool hasNl = (nl != std::string::npos);
    const size_t paraEnd = hasNl ? nl : n;

    if (pos == paraEnd) {
      lines.push_back({pos, pos, hasNl});
    } else {
      size_t lineStart = pos;
      while (lineStart < paraEnd) {
        // Measure whole remaining paragraph slice first (fast path for short lines)
        const std::string fullSlice = text_.substr(lineStart, paraEnd - lineStart);
        if (renderer.getTextAdvanceX(fontId, fullSlice.c_str(), EpdFontFamily::REGULAR) <= maxWidth) {
          lines.push_back({lineStart, paraEnd, hasNl});
          lineStart = paraEnd;
          break;
        }

        // Binary search longest UTF-8 prefix that fits within maxWidth
        size_t lo = utf8Next(text_, lineStart);
        size_t hi = paraEnd;
        size_t bestFit = lo;
        while (lo <= hi) {
          size_t mid = lo + (hi - lo) / 2;
          // Snap mid forward to UTF-8 boundary
          while (mid < paraEnd && (static_cast<uint8_t>(text_[mid]) & 0xC0) == 0x80) ++mid;
          if (mid > hi) {
            mid = utf8Prev(text_, mid);
            if (mid < lo) break;
          }
          const std::string sub = text_.substr(lineStart, mid - lineStart);
          if (renderer.getTextAdvanceX(fontId, sub.c_str(), EpdFontFamily::REGULAR) <= maxWidth) {
            bestFit = mid;
            if (mid == paraEnd) break;
            lo = utf8Next(text_, mid);
          } else {
            if (mid <= lineStart) break;
            hi = utf8Prev(text_, mid);
          }
        }
        if (bestFit <= lineStart) bestFit = utf8Next(text_, lineStart);

        // Prefer breaking at the last space/hyphen inside (lineStart, bestFit] for natural word wrap.
        size_t breakAt = bestFit;
        if (bestFit < paraEnd) {
          size_t scan = bestFit;
          while (scan > lineStart) {
            const char c = text_[scan - 1];
            if (c == ' ' || c == '\t' || c == '-') {
              breakAt = scan;
              break;
            }
            --scan;
          }
        }
        lines.push_back({lineStart, breakAt, false});
        lineStart = breakAt;
      }
    }

    if (!hasNl) break;
    pos = nl + 1;
  }

  if (lines.empty()) {
    lines.push_back({0, 0, false});
  }
  return lines;
}

void NoteEditorActivity::findCursorLineCol(const std::vector<WrappedLine>& lines, const int fontId, int& outLine,
                                           int& outPixelX) const {
  outLine = static_cast<int>(lines.size()) - 1;
  for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
    const auto& ln = lines[i];
    const bool isLast = (i + 1 == static_cast<int>(lines.size()));
    if (cursorPos_ >= ln.start &&
        ((ln.hardBreak || isLast) ? (cursorPos_ <= ln.end) : (cursorPos_ < ln.end))) {
      outLine = i;
      break;
    }
  }
  const auto& cur = lines[outLine];
  const size_t clamped = std::clamp(cursorPos_, cur.start, cur.end);
  if (clamped <= cur.start) {
    outPixelX = 0;
  } else {
    const std::string prefix = text_.substr(cur.start, clamped - cur.start);
    outPixelX = renderer.getTextAdvanceX(fontId, prefix.c_str(), EpdFontFamily::REGULAR);
  }
}

size_t NoteEditorActivity::bytePosForPixelX(const WrappedLine& line, const int fontId, const int targetX) const {
  if (targetX <= 0 || line.start >= line.end) return line.start;
  size_t bestPos = line.start;
  int bestDist = targetX;
  size_t p = line.start;
  while (p < line.end) {
    const size_t next = utf8Next(text_, p);
    const std::string prefix = text_.substr(line.start, next - line.start);
    const int w = renderer.getTextAdvanceX(fontId, prefix.c_str(), EpdFontFamily::REGULAR);
    const int dist = std::abs(w - targetX);
    if (dist <= bestDist) {
      bestDist = dist;
      bestPos = next;
    } else {
      break;
    }
    p = next;
  }
  // On soft-wrapped lines, keep cursor before the next line's first char when landing at end
  if (!line.hardBreak && bestPos == line.end && line.end > line.start && line.end < text_.size() &&
      text_[line.end] != '\n') {
    bestPos = utf8Prev(text_, line.end);
  }
  return bestPos;
}

void NoteEditorActivity::ensureCursorVisible(const std::vector<WrappedLine>& lines, const int visibleLines,
                                             const int cursorLine) {
  if (cursorLine < scrollLine_) {
    scrollLine_ = cursorLine;
  } else if (cursorLine >= scrollLine_ + visibleLines) {
    scrollLine_ = cursorLine - visibleLines + 1;
  }
  const int maxScroll = std::max(0, static_cast<int>(lines.size()) - visibleLines);
  scrollLine_ = std::clamp(scrollLine_, 0, maxScroll);
}

void NoteEditorActivity::moveCursorLeft() {
  if (cursorPos_ > 0) {
    cursorPos_ = utf8Prev(text_, cursorPos_);
    desiredCursorX_ = -1;
  }
}

void NoteEditorActivity::moveCursorRight() {
  if (cursorPos_ < text_.size()) {
    cursorPos_ = utf8Next(text_, cursorPos_);
    desiredCursorX_ = -1;
  }
}

void NoteEditorActivity::moveCursorVertical(const int delta) {
  const auto m = computeLayout();
  const int textW = m.innerW - (m.isDxg ? 14 : 10);
  const auto lines = buildWrappedLines(textW, m.bodyFontId);
  int curLine = 0;
  int curX = 0;
  findCursorLineCol(lines, m.bodyFontId, curLine, curX);
  if (desiredCursorX_ < 0) desiredCursorX_ = curX;

  const int targetLine = curLine + delta;
  if (targetLine < 0) {
    // Already on top line: jump cursor to start of note
    cursorPos_ = 0;
    desiredCursorX_ = 0;
    return;
  }
  if (targetLine >= static_cast<int>(lines.size())) {
    // Moving Down past the last line enters the bottom [SAVE NOTE] / [CANCEL] bar
    inActionBar_ = true;
    actionBtn_ = 0;
    discardConfirm_ = false;
    return;
  }
  cursorPos_ = bytePosForPixelX(lines[targetLine], m.bodyFontId, desiredCursorX_);
  ensureCursorVisible(lines, m.visibleLines, targetLine);
}

void NoteEditorActivity::finishSave() {
  setResult(KeyboardResult{trimWhitespace(text_)});
  finish();
}

void NoteEditorActivity::finishCancel() {
  ActivityResult res;
  res.isCancelled = true;
  setResult(std::move(res));
  finish();
}

#ifdef KINDLE_PW1_NATIVE
const fui::KeyboardLayout& NoteEditorActivity::currentKeyboardLayout() const {
  if (kbSymbols_) return fui::builtinKeyboardLayout(kbLayoutId_, kbShift_, true);
  return fui::builtinKeyboardLayout(kbLayoutId_, kbShift_, false, /*numberRow=*/true, kbShowLangKey_);
}

fui::Rect NoteEditorActivity::keyboardRect() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect content = UITheme::getContentArea(renderer);
  const int pageHeight = renderer.getScreenHeight();
  const int rows = currentKeyboardLayout().rowCount;
  const int height = keyboardKeysHeight(metrics, rows);
  const int hintGap = metrics.verticalSpacing - metrics.keyboardVerticalOffset;
  const int y = pageHeight - metrics.buttonHintsHeight - height - hintGap;
  return fui::Rect{static_cast<int16_t>(content.x), static_cast<int16_t>(y), static_cast<int16_t>(content.width),
                   static_cast<int16_t>(pageHeight - y)};
}

void NoteEditorActivity::handleBackAction() {
  if (discardConfirm_ || text_ == initialText_) {
    finishCancel();
  } else {
    discardConfirm_ = true;
    requestUpdate();
  }
}

bool NoteEditorActivity::activateTouchKey(const int16_t value, const bool longPress) {
  switch (value) {
    case fui::QWERTY_KEY_SHIFT:
      discardConfirm_ = false;
      kbShift_ = !kbShift_;
      return true;
    case fui::QWERTY_KEY_MODE:
      discardConfirm_ = false;
      kbSymbols_ = !kbSymbols_;
      kbShift_ = false;
      return true;
    case fui::QWERTY_KEY_LANG: {
      discardConfirm_ = false;
      const fui::KeyboardLayoutId nextId = keyboard_layouts::next(kbLayoutId_);
      if (nextId == kbLayoutId_) return false;
      kbLayoutId_ = nextId;
      kbShift_ = false;
      return true;
    }
    case fui::QWERTY_KEY_ENTER:
      insertUtf8("\n");
      return true;
    case fui::QWERTY_KEY_BACKSPACE: {
      const bool hadDiscard = discardConfirm_;
      const bool erased = backspaceUtf8();
      discardConfirm_ = false;
      freeScroll_ = false;
      return erased || hadDiscard;
    }
    default: {
      const fui::KeyboardLayout& layer = currentKeyboardLayout();
      const char* out = longPress ? fui::keyboardAltOutputFor(layer, value) : nullptr;
      if (!out) out = fui::keyboardOutputFor(layer, value);
      if (!out) return false;
      const bool hadDiscard = discardConfirm_;
      const size_t prevLen = text_.size();
      insertUtf8(out);
      const bool inserted = (text_.size() != prevLen);
      if (inserted && kbShift_ && !kbSymbols_) {
        kbShift_ = false;
      }
      return inserted || hadDiscard;
    }
  }
}
#endif

void NoteEditorActivity::loop() {
#ifdef KINDLE_PW1_NATIVE
  // 1. Drain physical/injected QWERTY events if any arrive
  bool changed = false;
  kindle3::keyboard::KeyEvent kev{};
  while (kindle3::keyboard::popKey(kev)) {
    switch (kev.type) {
      case kindle3::keyboard::KeyEventType::Char: {
        char buf[2] = {kev.ch, '\0'};
        insertUtf8(buf);
        changed = true;
        break;
      }
      case kindle3::keyboard::KeyEventType::Enter:
        insertUtf8("\n");
        changed = true;
        break;
      case kindle3::keyboard::KeyEventType::Backspace:
        if (backspaceUtf8()) changed = true;
        break;
      case kindle3::keyboard::KeyEventType::ClearAll:
        if (!text_.empty()) {
          text_.clear();
          cursorPos_ = 0;
          desiredCursorX_ = -1;
          scrollLine_ = 0;
          inActionBar_ = false;
          discardConfirm_ = false;
          freeScroll_ = false;
          kbShift_ = true;
          changed = true;
        }
        break;
      case kindle3::keyboard::KeyEventType::ToggleSymbols:
        kbSymbols_ = !kbSymbols_;
        kbShift_ = false;
        inActionBar_ = false;
        discardConfirm_ = false;
        changed = true;
        break;
      case kindle3::keyboard::KeyEventType::CursorLeft:
        inActionBar_ = false;
        freeScroll_ = false;
        moveCursorLeft();
        changed = true;
        break;
      case kindle3::keyboard::KeyEventType::CursorRight:
        inActionBar_ = false;
        freeScroll_ = false;
        moveCursorRight();
        changed = true;
        break;
    }
  }
  if (changed) {
    requestUpdate();
    return;
  }

  // 2. Swipes: handle canvas vertical scroll and above-keyboard left-edge Back swipe;
  //    never let swipes inside the keyboard trigger Back or stray cursor jumps.
  int sx = 0, sy = 0;
  if (const auto swipe = mappedInput.wasSwipe(&sx, &sy); swipe != MappedInputManager::SwipeDir::None) {
    if (interactionsReady_.load(std::memory_order_acquire) && interactions_.activeIndex() >= 0) {
      const auto cancel = touchRouter_.update(interactions_, false, 0, 0, false, 0, 0, false, millis());
      if (cancel.activeChanged) requestUpdate();
    } else {
      touchRouter_.reset();
    }
    const auto m = computeLayout();
    if (sy < m.btnY && mappedInput.wasBackGesture()) {
      handleBackAction();
      return;
    }
    if (sy >= m.textTop && sy < m.textBottom &&
        (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down)) {
      const int textW = m.innerW - 14;
      const auto lines = buildWrappedLines(textW, m.bodyFontId);
      const int maxScroll = std::max(0, static_cast<int>(lines.size()) - m.visibleLines);
      if (maxScroll > 0) {
        const int step = std::max(2, m.visibleLines / 2);
        const int delta = (swipe == MappedInputManager::SwipeDir::Up) ? step : -step;
        const int nextScroll = std::clamp(scrollLine_ + delta, 0, maxScroll);
        if (nextScroll != scrollLine_) {
          scrollLine_ = nextScroll;
          freeScroll_ = true;
          discardConfirm_ = false;
          requestUpdate();
        }
      }
    }
    return;
  }

  // 3. Header back tap (<- button): mappedInput.wasScreenTapped filters out HeaderBackTapTarget,
  //    so check wasBackGesture() after all swipes have already been handled above.
  if (mappedInput.wasBackGesture()) {
    touchRouter_.reset();
    handleBackAction();
    return;
  }

  // 4. Canvas tap-to-place cursor (checked before touchRouter_, matching KeyboardEntryActivity)
  int tx = 0;
  int ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    const auto m = computeLayout();
    if (tx >= std::max(0, m.leftX - 12) && tx < std::min(m.pageW, m.rightX + 12) && ty >= m.textTop &&
        ty < m.textBottom) {
      haptic_feedback::touchAction();
      const int textW = m.innerW - 14;
      const auto lines = buildWrappedLines(textW, m.bodyFontId);
      const int visualRow = std::max(0, (ty - m.textTop) / m.lineStep);
      const int targetLine = scrollLine_ + visualRow;
      if (targetLine >= static_cast<int>(lines.size())) {
        cursorPos_ = text_.size();
      } else {
        const int relX = tx - m.leftX;
        cursorPos_ = bytePosForPixelX(lines[targetLine], m.bodyFontId, relX);
      }
      desiredCursorX_ = -1;
      inActionBar_ = false;
      discardConfirm_ = false;
      freeScroll_ = false;
      touchRouter_.reset();
      requestUpdate();
      return;
    }
  }

  // 5. Action bar & FreeInkUI keyboard touch routing (identical TouchHoldRouter flow to KeyboardEntryActivity)
  if (interactionsReady_.load(std::memory_order_acquire)) {
    const bool pressedDown = mappedInput.wasScreenTouchDown(tx, ty);
    int tapX = 0;
    int tapY = 0;
    const bool tapped = mappedInput.wasScreenTapped(tapX, tapY);
    int hx = 0;
    int hy = 0;
    const bool inContact = mappedInput.isScreenTouchHeld(hx, hy);
    const bool hadActive = interactions_.activeIndex() >= 0;

    const fui::TouchHoldRouter::Result result =
        touchRouter_.update(interactions_, pressedDown, static_cast<int16_t>(tx), static_cast<int16_t>(ty), tapped,
                            static_cast<int16_t>(tapX), static_cast<int16_t>(tapY), inContact, millis());
    if (result.event) {
      haptic_feedback::touchAction(result.event.longPress);
      switch (result.event.action) {
        case ACTION_SAVE:
          finishSave();
          return;
        case ACTION_CANCEL:
          handleBackAction();
          return;
        case ACTION_DISCARD_CONFIRM:
          finishCancel();
          return;
        case ACTION_DISCARD_KEEP:
          discardConfirm_ = false;
          requestUpdate();
          return;
        case ACTION_KEY:
          if (activateTouchKey(result.event.value, result.event.longPress) || hadActive) {
            requestUpdate();
          }
          return;
        default:
          break;
      }
    }
    if (result.activeChanged) {
      requestUpdate();
    }
    if (pressedDown || tapped) {
      return;
    }
  }
  return;
#else
  // No-op on Kindle Keyboard 3 / DX.
  kindle3::touch::claimKeyEmulation();
  // 1. Drain physical Kindle QWERTY keyboard events first
  bool changed = false;
  kindle3::keyboard::KeyEvent kev{};
  while (kindle3::keyboard::popKey(kev)) {
    switch (kev.type) {
      case kindle3::keyboard::KeyEventType::Char: {
        char buf[2] = {kev.ch, '\0'};
        symOpen_ = false;
        insertUtf8(buf);
        changed = true;
        break;
      }
      case kindle3::keyboard::KeyEventType::Enter:
        symOpen_ = false;
        insertUtf8("\n");
        changed = true;
        break;
      case kindle3::keyboard::KeyEventType::Backspace:
        symOpen_ = false;
        if (backspaceUtf8()) changed = true;
        break;
      case kindle3::keyboard::KeyEventType::ClearAll:
        if (!text_.empty()) {
          text_.clear();
          cursorPos_ = 0;
          desiredCursorX_ = -1;
          scrollLine_ = 0;
          inActionBar_ = false;
          discardConfirm_ = false;
          changed = true;
        }
        break;
      case kindle3::keyboard::KeyEventType::ToggleSymbols:
        symOpen_ = !symOpen_;
        inActionBar_ = false;
        discardConfirm_ = false;
        changed = true;
        break;
      case kindle3::keyboard::KeyEventType::CursorLeft:
        inActionBar_ = false;
        moveCursorLeft();
        changed = true;
        break;
      case kindle3::keyboard::KeyEventType::CursorRight:
        inActionBar_ = false;
        moveCursorRight();
        changed = true;
        break;
    }
  }
  if (changed) {
    requestUpdate();
    return;
  }

  // 2. Symbol picker navigation (when Sym is open)
  if (symOpen_) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
      symIndex_ = (symIndex_ + kSymCount - 1) % kSymCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
      symIndex_ = (symIndex_ + 1) % kSymCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
      symIndex_ = (symIndex_ - kSymCols + kSymCount) % kSymCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
      symIndex_ = (symIndex_ + kSymCols) % kSymCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      insertUtf8(kSymChars[symIndex_]);
      symOpen_ = false;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      symOpen_ = false;
      requestUpdate();
      return;
    }
    return;
  }

  // 3. Unsaved-changes guard when user pressed Back after editing
  if (discardConfirm_) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      finishSave();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      finishCancel();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Up) ||
        mappedInput.wasPressed(MappedInputManager::Button::Down) ||
        mappedInput.wasPressed(MappedInputManager::Button::Left) ||
        mappedInput.wasPressed(MappedInputManager::Button::Right)) {
      discardConfirm_ = false;
      requestUpdate();
      return;
    }
    return;
  }

  // 4. Bottom Action Bar ([SAVE NOTE] | [CANCEL]) when focused via D-pad Down
  if (inActionBar_) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Left) ||
        mappedInput.wasPressed(MappedInputManager::Button::Right)) {
      actionBtn_ = 1 - actionBtn_;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
      inActionBar_ = false;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (actionBtn_ == 0) {
        finishSave();
      } else {
        if (text_ != initialText_ && !trimWhitespace(text_).empty()) {
          discardConfirm_ = true;
          inActionBar_ = false;
          requestUpdate();
        } else {
          finishCancel();
        }
      }
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      inActionBar_ = false;
      requestUpdate();
      return;
    }
    return;
  }

  // 5. 4-way D-pad cursor navigation with smooth hold-to-repeat
  const unsigned long now = millis();
  auto handleDir = [&](const int dir, const MappedInputManager::Button btn, auto&& action) -> bool {
    if (mappedInput.wasPressed(btn)) {
      heldDir_ = dir;
      dirHoldStartMs_ = now;
      dirLastRepeatMs_ = now;
      action();
      requestUpdate();
      return true;
    }
    if (heldDir_ == dir && mappedInput.isPressed(btn)) {
      if (now - dirHoldStartMs_ >= kNavRepeatDelayMs && now - dirLastRepeatMs_ >= kNavRepeatIntervalMs) {
        dirLastRepeatMs_ = now;
        action();
        requestUpdate();
        return true;
      }
    } else if (heldDir_ == dir && !mappedInput.isPressed(btn)) {
      heldDir_ = -1;
    }
    return false;
  };

  if (handleDir(0, MappedInputManager::Button::Left, [this] { moveCursorLeft(); })) return;
  if (handleDir(1, MappedInputManager::Button::Right, [this] { moveCursorRight(); })) return;
  if (handleDir(2, MappedInputManager::Button::Up, [this] { moveCursorVertical(-1); })) return;
  if (handleDir(3, MappedInputManager::Button::Down, [this] { moveCursorVertical(1); })) return;

  // 5-way Center (Confirm): save immediately
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    finishSave();
    return;
  }

  // Back: exit immediately if unchanged/empty, otherwise guard unsaved edits
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (text_ != initialText_ && !trimWhitespace(text_).empty()) {
      discardConfirm_ = true;
      requestUpdate();
    } else {
      finishCancel();
    }
    return;
  }
#endif
}

void NoteEditorActivity::render(RenderLock&&) {
  renderer.clearScreen();

  const auto m = computeLayout();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);

  // Header
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, m.pageW, metrics.headerHeight},
                 title_.empty() ? "Note" : title_.c_str());

  const int textW = m.innerW - (m.isDxg ? 14 : 10);
  const auto lines = buildWrappedLines(textW, m.bodyFontId);
  int curLine = 0;
  int curPixelX = 0;
  findCursorLineCol(lines, m.bodyFontId, curLine, curPixelX);
#ifdef KINDLE_PW1_NATIVE
  if (!freeScroll_) {
    ensureCursorVisible(lines, m.visibleLines, curLine);
  } else {
    const int maxScroll = std::max(0, static_cast<int>(lines.size()) - m.visibleLines);
    scrollLine_ = std::clamp(scrollLine_, 0, maxScroll);
  }
#else
  ensureCursorVisible(lines, m.visibleLines, curLine);
#endif

  // Meta bar: book title on left, Ln / char count on right
#ifdef KINDLE_PW1_NATIVE
  int y = metrics.topPadding + metrics.headerHeight + 10;
#else
  int y = metrics.topPadding + metrics.headerHeight + (m.isDxg ? 14 : 10);
#endif
  char statsBuf[48];
  std::snprintf(statsBuf, sizeof(statsBuf), "Ln %d/%d  ·  %u/%u", curLine + 1, static_cast<int>(lines.size()),
                static_cast<unsigned>(text_.size()), static_cast<unsigned>(maxLength_));
  const int statsW = renderer.getTextWidth(SMALL_FONT_ID, statsBuf, EpdFontFamily::REGULAR);
  renderer.drawText(SMALL_FONT_ID, m.rightX - statsW, y, statsBuf, true, EpdFontFamily::REGULAR);

  const std::string ctxLabel = bookContext_.empty() ? "General Note" : bookContext_;
  const int ctxMaxW = std::max(60, m.innerW - statsW - 16);
  const std::string ctxTrunc = renderer.truncatedText(SMALL_FONT_ID, ctxLabel.c_str(), ctxMaxW, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, m.leftX, y, ctxTrunc.c_str(), true, EpdFontFamily::BOLD);
#ifdef KINDLE_PW1_NATIVE
  y += smallLH + 6;
  renderer.drawLine(m.leftX, y, m.rightX, y, true);
  y += 8;
#else
  y += smallLH + (m.isDxg ? 8 : 5);
  renderer.drawLine(m.leftX, y, m.rightX, y, true);
  y += m.isDxg ? 10 : 7;
#endif

  // Optional pinned quote blockquote
  if (!quoteContext_.empty()) {
#ifdef KINDLE_PW1_NATIVE
    constexpr int quoteIndent = 16;
    const auto qLines = renderer.wrappedText(SMALL_FONT_ID, quoteContext_.c_str(), m.innerW - quoteIndent, 2,
                                             EpdFontFamily::ITALIC);
    const int qTop = y;
    for (const auto& ql : qLines) {
      renderer.drawText(SMALL_FONT_ID, m.leftX + quoteIndent, y, ql.c_str(), true, EpdFontFamily::ITALIC);
      y += smallLH + 3;
    }
    y = qTop + std::max(1, static_cast<int>(qLines.size())) * (smallLH + 3);
    renderer.fillRect(m.leftX, qTop, 4, std::max(smallLH, y - qTop - 2), true);
    y += 5;
    renderer.drawLine(m.leftX, y, m.rightX, y, true);
#else
    const int quoteIndent = m.isDxg ? 18 : 14;
    const auto qLines = renderer.wrappedText(SMALL_FONT_ID, quoteContext_.c_str(), m.innerW - quoteIndent, 3,
                                             EpdFontFamily::ITALIC);
    const int qTop = y;
    for (const auto& ql : qLines) {
      renderer.drawText(SMALL_FONT_ID, m.leftX + quoteIndent, y, ql.c_str(), true, EpdFontFamily::ITALIC);
      y += smallLH + (m.isDxg ? 4 : 3);
    }
    renderer.fillRect(m.leftX, qTop, m.isDxg ? 4 : 3, std::max(smallLH, y - qTop - 2), true);
    y += m.isDxg ? 6 : 4;
    renderer.drawLine(m.leftX, y, m.rightX, y, true);
#endif
  }

  // Ruled Notepad Canvas
  const int totalLines = static_cast<int>(lines.size());
  for (int row = 0; row < m.visibleLines; ++row) {
    const int lineIdx = scrollLine_ + row;
    const int rowY = m.textTop + row * m.lineStep;
#ifdef KINDLE_PW1_NATIVE
    const int ruleY = rowY + m.bodyLH + 4;
#else
    const int ruleY = rowY + m.bodyLH + (m.isDxg ? 5 : 4);
#endif
    drawDottedRule(renderer, m.leftX, m.leftX + textW, ruleY);

    if (lineIdx < totalLines) {
      const auto& ln = lines[lineIdx];
      if (ln.end > ln.start) {
        const std::string slice = text_.substr(ln.start, ln.end - ln.start);
        renderer.drawText(m.bodyFontId, m.leftX, rowY, slice.c_str(), true, EpdFontFamily::REGULAR);
      } else if (text_.empty() && lineIdx == 0) {
#ifdef KINDLE_PW1_NATIVE
        renderer.drawText(m.bodyFontId, m.leftX + 10, rowY, "Tap keys below to write your note...", true,
                          EpdFontFamily::ITALIC);
#else
        renderer.drawText(m.bodyFontId, m.leftX + 10, rowY, "Start typing your note...", true, EpdFontFamily::ITALIC);
#endif
      }

      // Draw crisp editorial I-beam cursor when focused inside notepad
      if (!inActionBar_ && lineIdx == curLine) {
        const int cx = std::min(m.leftX + curPixelX, m.leftX + textW - 2);
        const int cTop = rowY;
        const int cBot = rowY + m.bodyLH - 1;
        renderer.fillRect(cx, cTop, 2, m.bodyLH, true);
        renderer.drawLine(cx - 3, cTop, cx + 4, cTop, true);
        renderer.drawLine(cx - 3, cBot, cx + 4, cBot, true);
      }
    }
  }

  // Vertical scrollbar when note exceeds viewport
  if (totalLines > m.visibleLines) {
    const int trackX = m.rightX - 4;
    const int trackTop = m.textTop;
    const int trackH = m.visibleLines * m.lineStep - 4;
    renderer.drawLine(trackX + 1, trackTop, trackX + 1, trackTop + trackH, true);
    const int thumbH = std::max(18, (trackH * m.visibleLines) / totalLines);
    const int maxScroll = std::max(1, totalLines - m.visibleLines);
    const int thumbY = trackTop + ((trackH - thumbH) * scrollLine_) / maxScroll;
    renderer.fillRect(trackX - 1, thumbY, 5, thumbH, true);
  }

#ifdef KINDLE_PW1_NATIVE
  // Action bar + FreeInkUI touch keyboard (double-buffered interaction table via beginPublishCycle/publish)
  interactions_.beginPublishCycle();
  fui::GfxRendererTarget target(renderer);
  target.setFont(fui::GfxRendererTarget::FONT_SMALL, SMALL_FONT_ID);
  target.setFont(fui::GfxRendererTarget::FONT_BODY, UI_12_FONT_ID);
  target.setFont(fui::GfxRendererTarget::FONT_LABEL, UI_10_FONT_ID);
  const fui::DeviceContext device = target.deviceContext();
  const fui::InputSnapshot noInput{};
  fui::Frame<64> frame(target, device, noInput, interactions_);

  // Action Bar directly above the keyboard ([SAVE NOTE] | [CANCEL], or Discard confirmation)
  {
    auto drawActionBtn = [&](const fui::ActionId actionId, const int bx, const int bw, const char* label,
                             const bool primaryFilled, const bool bold) {
      fui::ButtonProps bp;
      bp.label = label;
      bp.action = actionId;
      bp.value = 0;
      bp.inputMask = static_cast<uint16_t>(fui::InputTouch | fui::InputLongPress);
      bp.styles = editorialActionButtonStyles(primaryFilled);
      bp.radius = 0;
      bp.minTouchSize = 44;
      bp.text.bold = bold;
      bp.text.maxLines = 1;
      const auto epdStyle = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      bp.text.font = (renderer.getTextWidth(UI_10_FONT_ID, label, epdStyle) <= bw - 10)
                         ? fui::GfxRendererTarget::FONT_LABEL
                         : fui::GfxRendererTarget::FONT_SMALL;
      fui::button(frame,
                  fui::Rect{static_cast<int16_t>(bx), static_cast<int16_t>(m.btnY), static_cast<int16_t>(bw),
                            static_cast<int16_t>(m.btnH)},
                  bp);
    };

    if (discardConfirm_) {
      const char* prompt = "Discard changes?";
      const int promptFont = (renderer.getTextWidth(UI_10_FONT_ID, prompt, EpdFontFamily::BOLD) <= m.innerW / 2)
                                 ? UI_10_FONT_ID
                                 : SMALL_FONT_ID;
      const int promptW = renderer.getTextWidth(promptFont, prompt, EpdFontFamily::BOLD);
      const int promptLH = renderer.getLineHeight(promptFont);
      renderer.drawText(promptFont, m.leftX, m.btnY + (m.btnH - promptLH) / 2, prompt, true, EpdFontFamily::BOLD);

      constexpr int gap = 12;
      const int btnsAvail = std::max(180, m.innerW - promptW - 18);
      int discW = std::max(130, renderer.getTextWidth(UI_10_FONT_ID, "DISCARD", EpdFontFamily::BOLD) + 28);
      int keepW = std::max(168, renderer.getTextWidth(UI_10_FONT_ID, "KEEP EDITING", EpdFontFamily::BOLD) + 28);
      if (discW + gap + keepW > btnsAvail) {
        const int maxBtns = std::max(100, btnsAvail - gap);
        discW = maxBtns * 42 / 100;
        keepW = maxBtns - discW;
      }
      const int keepX = m.rightX - keepW;
      const int discX = keepX - gap - discW;

      drawActionBtn(ACTION_DISCARD_CONFIRM, discX, discW, "DISCARD", true, true);
      drawActionBtn(ACTION_DISCARD_KEEP, keepX, keepW, "KEEP EDITING", false, true);
    } else {
      constexpr int gap = 14;
      const int btnW = (m.innerW - gap) / 2;
      drawActionBtn(ACTION_SAVE, m.leftX, btnW, "SAVE NOTE", true, true);
      drawActionBtn(ACTION_CANCEL, m.leftX + btnW + gap, btnW, "CANCEL", false, false);
    }
  }

  // Exact shared FreeInkUI touch keyboard (identical layout, styling, and press highlight to Search)
  {
    const fui::KeyboardLayout& layout = currentKeyboardLayout();
    const fui::Rect kbRect = keyboardRect();
    const int keysHeight = keyboardKeysHeight(metrics, layout.rowCount);
    const fui::Rect keysRect{kbRect.x, static_cast<int16_t>(kbRect.y + (kbRect.height - keysHeight) / 2), kbRect.width,
                             static_cast<int16_t>(keysHeight)};

    renderer.drawLine(0, kbRect.y - 1, m.pageW - 1, kbRect.y - 1, true);

    fui::KeyboardProps props;
    props.layout = &layout;
    props.keyAction = ACTION_KEY;
    props.okLabel = "Enter";
    props.modeLabel = kbSymbols_ ? tr(STR_KEY_MODE_ABC) : tr(STR_KEY_MODE_SYMBOLS);
    props.inputMask = static_cast<uint16_t>(fui::InputTouch | fui::InputLongPress);
    props.selectedIndex = -1;
    props.labelText.font = (kbLayoutId_ == fui::KeyboardLayoutId::ArabicAr && !kbSymbols_)
                               ? fui::GfxRendererTarget::FONT_SMALL
                               : fui::GfxRendererTarget::FONT_BODY;
    props.altText.font = fui::GfxRendererTarget::FONT_SMALL;
    props.gap = props.rowGap = static_cast<int16_t>(keyboardGap(metrics));
    frame.target().fill(kbRect, props.background);
    props.bottomHitOverflow = static_cast<int16_t>(std::max(0, renderer.getScreenHeight() - keysRect.bottom()));
    fui::keyboard(frame, keysRect, props);
  }

  interactions_.publish();
  interactionsReady_.store(true, std::memory_order_release);
#else
  // Symbol Picker Strip (if Sym is open) OR Bottom Action Bar ([SAVE NOTE] | [CANCEL])
  if (symOpen_) {
    const int symRows = (kSymCount + kSymCols - 1) / kSymCols;
    const int symCellH = m.isDxg ? 38 : 30;
    const int symPanelH = symRows * symCellH + (m.isDxg ? 16 : 12);
    const int panelY = m.footTop - symPanelH - (m.isDxg ? 6 : 4);
    renderer.fillRect(m.leftX, panelY, m.innerW, symPanelH, false);
    renderer.drawRect(m.leftX, panelY, m.innerW, symPanelH, true);

    const int cellW = m.innerW / kSymCols;
    const int padTop = (symPanelH - symRows * symCellH) / 2;
    for (int i = 0; i < kSymCount; ++i) {
      const int r = i / kSymCols;
      const int c = i % kSymCols;
      const int cx = m.leftX + c * cellW;
      const int cy = panelY + padTop + r * symCellH;
      const bool sel = (i == symIndex_);
      const auto st = sel ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      const int tw = renderer.getTextWidth(SMALL_FONT_ID, kSymChars[i], st);
      const int tx = cx + (cellW - tw) / 2;
      const int ty = cy + (symCellH - smallLH) / 2;
      if (sel) {
        renderer.fillRect(cx + 2, cy + 2, cellW - 4, symCellH - 4, true);
        renderer.drawText(SMALL_FONT_ID, tx, ty, kSymChars[i], false, EpdFontFamily::BOLD);
      } else {
        renderer.drawText(SMALL_FONT_ID, tx, ty, kSymChars[i], true, EpdFontFamily::REGULAR);
      }
    }
  } else {
    const char* labels[2] = {"SAVE NOTE", "CANCEL"};
    const int gap = m.isDxg ? 14 : 10;
    const int btnW = (m.innerW - gap) / 2;
    for (int i = 0; i < 2; ++i) {
      const int bx = m.leftX + i * (btnW + gap);
      const bool active = inActionBar_ && (actionBtn_ == i);
      const auto st = active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      const int tw = renderer.getTextWidth(SMALL_FONT_ID, labels[i], st);
      const int tx = bx + (btnW - tw) / 2;
      const int ty = m.btnY + (m.btnH - smallLH) / 2;
      if (active) {
        renderer.fillRect(bx, m.btnY, btnW, m.btnH, true);
        renderer.drawText(SMALL_FONT_ID, tx, ty, labels[i], false, EpdFontFamily::BOLD);
      } else {
        renderer.fillRect(bx, m.btnY, btnW, m.btnH, false);
        renderer.drawRect(bx, m.btnY, btnW, m.btnH, true);
        renderer.drawText(SMALL_FONT_ID, tx, ty, labels[i], true, EpdFontFamily::REGULAR);
      }
    }
  }

  // Footer hint
  renderer.drawLine(m.leftX, m.footTop, m.rightX, m.footTop, true);
  const char* hint = nullptr;
  bool boldHint = false;
  if (discardConfirm_) {
    hint = "Unsaved changes  ·  Center: Save  ·  Back: Discard";
    boldHint = true;
  } else if (symOpen_) {
    hint = "D-pad: Pick symbol  ·  Center: Insert  ·  Sym/Back: Close";
  } else if (inActionBar_) {
    hint = "Left/Right: Action  ·  Center: Select  ·  Up: Back to note";
  } else {
    hint = "D-pad: Cursor  ·  Enter: New line  ·  Center: Save  ·  Sym: Symbols";
  }
  const std::string truncHint =
      renderer.truncatedText(SMALL_FONT_ID, hint, m.innerW, boldHint ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
  renderer.drawText(SMALL_FONT_ID, m.leftX, m.footTop + (m.isDxg ? 10 : 7), truncHint.c_str(), true,
                    boldHint ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
#endif

  const auto refresh = firstRender_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
  firstRender_ = false;
  renderer.displayBuffer(refresh);
}
