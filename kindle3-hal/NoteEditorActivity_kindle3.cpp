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
#include <Memory.h>

#include "activities/util/KeyboardEntryActivity.h"
#include "components/HeaderBackTapTarget.h"
#endif

namespace {

#ifdef KINDLE_PW1_NATIVE
constexpr int kHitTextArea = 1;
constexpr int kHitSave = 2;
constexpr int kHitCancel = 3;
constexpr int kHitSymBase = 100;
kindle3::touch::HitList gNoteEditorHits;
#endif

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
  heldDir_ = -1;
  kindle3::keyboard::KeyEvent stale{};
  while (kindle3::keyboard::popKey(stale)) {}
  kindle3::keyboard::setTextInputActive(true);
#ifdef KINDLE_PW1_NATIVE
  gNoteEditorHits.clear();
#endif
  requestUpdate();
}

void NoteEditorActivity::onExit() {
#ifdef KINDLE_PW1_NATIVE
  gNoteEditorHits.clear();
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
}

bool NoteEditorActivity::backspaceUtf8() {
  if (text_.empty() || cursorPos_ == 0) return false;
  const size_t prev = utf8Prev(text_, cursorPos_);
  text_.erase(prev, cursorPos_ - prev);
  cursorPos_ = prev;
  desiredCursorX_ = -1;
  inActionBar_ = false;
  discardConfirm_ = false;
  return true;
}

NoteEditorActivity::LayoutMetrics NoteEditorActivity::computeLayout() const {
  LayoutMetrics m;
  m.pageW = renderer.getScreenWidth();
  m.pageH = renderer.getScreenHeight();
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

void NoteEditorActivity::loop() {
  // Paperwhite touch: swipes act as keys (left-edge swipe = Back); taps hit-test against
  // rendered note area, action buttons, and symbol grid. No-op on Kindle Keyboard 3 / DX.
  kindle3::touch::claimKeyEmulation();
#ifdef KINDLE_PW1_NATIVE
  if (int tx = 0, ty = 0; kindle3::touch::tapped(mappedInput, tx, ty)) {
    if (HeaderBackTapTarget::contains(tx, ty)) {
      finishCancel();
      return;
    }
    const int hit = gNoteEditorHits.at(tx, ty);
    if (symOpen_) {
      if (hit >= kHitSymBase && hit < kHitSymBase + kSymCount) {
        const int idx = hit - kHitSymBase;
        symIndex_ = idx;
        insertUtf8(kSymChars[idx]);
        symOpen_ = false;
        requestUpdate();
      } else if (hit == kHitTextArea) {
        symOpen_ = false;
        requestUpdate();
      }
      return;
    }
    if (hit == kHitSave) {
      finishSave();
      return;
    }
    if (hit == kHitCancel) {
      finishCancel();
      return;
    }
    if (hit == kHitTextArea) {
      discardConfirm_ = false;
      inActionBar_ = false;
      if (auto kb = makeUniqueNoThrow<KeyboardEntryActivity>(
              renderer, mappedInput, title_.empty() ? "Note" : title_, text_, maxLength_, InputType::Text)) {
        startActivityForResult(std::move(kb), [this](const ActivityResult& res) {
          if (!res.isCancelled) {
            text_ = std::get<KeyboardResult>(res.data).text;
            cursorPos_ = text_.size();
            desiredCursorX_ = -1;
            inActionBar_ = false;
            discardConfirm_ = false;
          }
          kindle3::keyboard::setTextInputActive(true);
          requestUpdate();
        });
      }
      return;
    }
    return;
  }
#endif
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
}

void NoteEditorActivity::render(RenderLock&&) {
  renderer.clearScreen();
#ifdef KINDLE_PW1_NATIVE
  kindle3::touch::HitList::Builder hits(gNoteEditorHits);
#endif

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
  ensureCursorVisible(lines, m.visibleLines, curLine);

  // Meta bar: book title on left, Ln / char count on right
  int y = metrics.topPadding + metrics.headerHeight + (m.isDxg ? 14 : 10);
  char statsBuf[48];
  std::snprintf(statsBuf, sizeof(statsBuf), "Ln %d/%d  ·  %u/%u", curLine + 1, static_cast<int>(lines.size()),
                static_cast<unsigned>(text_.size()), static_cast<unsigned>(maxLength_));
  const int statsW = renderer.getTextWidth(SMALL_FONT_ID, statsBuf, EpdFontFamily::REGULAR);
  renderer.drawText(SMALL_FONT_ID, m.rightX - statsW, y, statsBuf, true, EpdFontFamily::REGULAR);

  const std::string ctxLabel = bookContext_.empty() ? "General Note" : bookContext_;
  const int ctxMaxW = std::max(60, m.innerW - statsW - 16);
  const std::string ctxTrunc = renderer.truncatedText(SMALL_FONT_ID, ctxLabel.c_str(), ctxMaxW, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, m.leftX, y, ctxTrunc.c_str(), true, EpdFontFamily::BOLD);
  y += smallLH + (m.isDxg ? 8 : 5);
  renderer.drawLine(m.leftX, y, m.rightX, y, true);
  y += m.isDxg ? 10 : 7;

  // Optional pinned quote blockquote
  if (!quoteContext_.empty()) {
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
  }

  // Ruled Notepad Canvas
#ifdef KINDLE_PW1_NATIVE
  hits.add(kHitTextArea, m.leftX, m.textTop, m.innerW, std::max(0, m.textBottom - m.textTop));
#endif
  const int totalLines = static_cast<int>(lines.size());
  for (int row = 0; row < m.visibleLines; ++row) {
    const int lineIdx = scrollLine_ + row;
    const int rowY = m.textTop + row * m.lineStep;
    const int ruleY = rowY + m.bodyLH + (m.isDxg ? 5 : 4);
    drawDottedRule(renderer, m.leftX, m.leftX + textW, ruleY);

    if (lineIdx < totalLines) {
      const auto& ln = lines[lineIdx];
      if (ln.end > ln.start) {
        const std::string slice = text_.substr(ln.start, ln.end - ln.start);
        renderer.drawText(m.bodyFontId, m.leftX, rowY, slice.c_str(), true, EpdFontFamily::REGULAR);
      } else if (text_.empty() && lineIdx == 0) {
#ifdef KINDLE_PW1_NATIVE
        renderer.drawText(m.bodyFontId, m.leftX + 10, rowY, "Tap here to write your note...", true,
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
#ifdef KINDLE_PW1_NATIVE
      hits.add(kHitSymBase + i, cx, cy, cellW, symCellH);
#endif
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
#ifdef KINDLE_PW1_NATIVE
      hits.add(i == 0 ? kHitSave : kHitCancel, bx, m.btnY, btnW, m.btnH);
#endif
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
#ifdef KINDLE_PW1_NATIVE
  if (discardConfirm_) {
    hint = "Unsaved changes  ·  Tap SAVE NOTE or CANCEL";
    boldHint = true;
  } else if (symOpen_) {
    hint = "Tap symbol to insert  ·  Swipe left edge: Close";
  } else {
    hint = "Tap note to edit  ·  Tap SAVE NOTE or CANCEL";
  }
#else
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
#endif
  const std::string truncHint =
      renderer.truncatedText(SMALL_FONT_ID, hint, m.innerW, boldHint ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
  renderer.drawText(SMALL_FONT_ID, m.leftX, m.footTop + (m.isDxg ? 10 : 7), truncHint.c_str(), true,
                    boldHint ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);

#ifdef KINDLE_PW1_NATIVE
  hits.commit();
#endif
  const auto refresh = firstRender_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
  firstRender_ = false;
  renderer.displayBuffer(refresh);
}
