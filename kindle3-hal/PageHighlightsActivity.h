#pragma once

#include <ClippingStore.h>
#include "KindleTouch.h"
#include "components/HeaderBackTapTarget.h"
#include <HalGPIO.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <Memory.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

#include "Kindle3NotesExport.h"
#include "Kindle3NotesStore.h"
#include "Kindle3PageCache.h"
#include "MappedInputManager.h"
#include "NoteEditorActivity.h"
#include "activities/Activity.h"
#include "activities/ActivityResult.h"
#include "components/UITheme.h"
#include "fontIds.h"

// Lightweight editorial picker for highlights on the CURRENT reading page.
// Triggered with 1 keypress ('H' or 'N') while reading so the user can pick a highlight
// right on this page and immediately Add/Edit a Note or Delete it without navigating
// through Reader Menu -> View Clippings -> full book list.
class PageHighlightsActivity final : public Activity {
 public:
  struct Item {
    size_t clippingIndex = 0;
    std::string text;
    bool hasNote = false;
  };

  // Result encoded in KeyboardResult::text so no upstream ActivityResult variant changes are needed:
  //   "new_highlight" -> caller should immediately launch startClipSelection()
  //   "changed"       -> a highlight or note was modified (refresh page)
  PageHighlightsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string bookPath,
                         std::string bookTitle, std::vector<Item> items, bool directNoteMode)
      : Activity("PageHighlights", renderer, mappedInput),
        bookPath_(std::move(bookPath)),
        bookTitle_(std::move(bookTitle)),
        items_(std::move(items)),
        directNoteMode_(directNoteMode) {}

  void onEnter() override {
    Activity::onEnter();
    selected_ = 0;
    top_ = 0;
    deleteConfirm_ = false;
#ifdef KINDLE_PW1_NATIVE
    hits_.clear();
#endif
    requestUpdate();
  }

  void loop() override {
    // Paperwhite touch: swipes act as keys (left-edge swipe = Back); taps hit-test against
    // rendered rows or delete confirmation buttons. No-op on Kindle Keyboard 3 / DX.
    kindle3::touch::claimKeyEmulation();
#ifdef KINDLE_PW1_NATIVE
    if (int tx = 0, ty = 0; kindle3::touch::tapped(mappedInput, tx, ty)) {
      if (HeaderBackTapTarget::contains(tx, ty)) {
        if (deleteConfirm_) {
          deleteConfirm_ = false;
          requestUpdate();
        } else {
          kindle3::touch::injectButton(HalGPIO::BTN_BACK);
        }
        return;
      }
      const int hit = hits_.at(tx, ty);
      if (deleteConfirm_) {
        if (hit == kHitDeleteConfirm) {
          kindle3::touch::injectButton(HalGPIO::BTN_CONFIRM);
        } else if (hit == kHitDeleteCancel) {
          deleteConfirm_ = false;
          requestUpdate();
        }
        return;
      }
      if (hit >= 0 && hit < static_cast<int>(items_.size()) + 1) {
        selected_ = hit;
        requestUpdate();
        kindle3::touch::injectButton(HalGPIO::BTN_CONFIRM);
      }
      return;
    }
#endif
    const int totalRows = static_cast<int>(items_.size()) + 1;  // +1 for "+ New Highlight" or "+ Book Note"

    if (deleteConfirm_) {
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        if (selected_ >= 0 && selected_ < static_cast<int>(items_.size())) {
          const size_t clipIdx = items_[selected_].clippingIndex;
          if (CLIPPINGS.removeClippingAt(clipIdx)) {
            kindle3::page_cache::invalidate();
            kindle3::notes_export::syncAllToNotesFolder();
            changed_ = true;
            // Adjust remaining clipping indices after removal
            items_.erase(items_.begin() + selected_);
            for (auto& it : items_) {
              if (it.clippingIndex > clipIdx) --it.clippingIndex;
            }
            if (items_.empty()) {
              deleteConfirm_ = false;
              finishWith("changed");
              return;
            }
            selected_ = std::clamp(selected_, 0, static_cast<int>(items_.size()));
          }
        }
        deleteConfirm_ = false;
        requestUpdate();
        return;
      }
      if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
        deleteConfirm_ = false;
        requestUpdate();
      }
      return;
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      finishWith(changed_ ? "changed" : "");
      return;
    }

    if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
      selected_ = (selected_ + 1) % totalRows;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
      selected_ = (selected_ + totalRows - 1) % totalRows;
      requestUpdate();
      return;
    }

    // Left key on a highlight row offers quick 1-step Delete confirmation
    if (mappedInput.wasReleased(MappedInputManager::Button::Left) && selected_ >= 0 &&
        selected_ < static_cast<int>(items_.size())) {
      deleteConfirm_ = true;
      requestUpdate();
      return;
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (selected_ == static_cast<int>(items_.size())) {
        if (directNoteMode_) {
          // "+ Book Note" -> open Editorial Notepad for a standalone book note
          auto ed = makeUniqueNoThrow<NoteEditorActivity>(renderer, mappedInput, "New Note", "", bookTitle_, "");
          if (!ed) return;
          startActivityForResult(std::move(ed), [this](const ActivityResult& res) {
            if (!res.isCancelled) {
              const std::string nt = std::get<KeyboardResult>(res.data).text;
              if (!nt.empty()) {
                kindle3::notes::addNote(bookPath_, bookTitle_, nt);
                kindle3::notes_export::syncAllToNotesFolder();
                changed_ = true;
              }
            }
            finishWith(changed_ ? "changed" : "");
          });
        } else {
          finishWith("new_highlight");
        }
        return;
      }

      // Highlight row selected -> jump straight into Editorial Notepad for that highlight!
      openNoteForSelected();
      return;
    }
  }

  void render(RenderLock&&) override {
    renderer.clearScreen();
#ifdef KINDLE_PW1_NATIVE
    kindle3::touch::HitList::Builder hits(hits_);
#endif
    const int pageW = renderer.getScreenWidth();
    const int pageH = renderer.getScreenHeight();
    const Rect content = UITheme::getInstance().getContentArea(renderer);
    const auto& metrics = UITheme::getInstance().getMetrics();
    const bool isDxg = (pageH >= 1000);
    const int padX = isDxg ? 36 : 24;
    const int leftX = content.x + padX;
    const int rightX = content.x + content.width - padX;
    const int innerW = rightX - leftX;

    const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
    const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);

    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageW, metrics.headerHeight},
                   directNoteMode_ ? "Add Note to Highlight" : "Highlights on This Page", nullptr, true);

    const int listTop = metrics.topPadding + metrics.headerHeight + (isDxg ? 16 : 10);
#ifdef KINDLE_PW1_NATIVE
    const int delBtnH = std::max(46, smallLH + 22);
    const int footH = deleteConfirm_ ? (smallLH + 12 + delBtnH + 14) : (smallLH + (isDxg ? 24 : 16));
#else
    const int footH = smallLH + (isDxg ? 24 : 16);
#endif
    const int footTop = content.y + content.height - footH - (isDxg ? 10 : 6);
    const int rowH = std::max(isDxg ? 92 : 70, ui10LH + smallLH + (isDxg ? 30 : 22));
    const int vis = std::max(1, (footTop - listTop - 6) / rowH);

    const int totalRows = static_cast<int>(items_.size()) + 1;
    if (selected_ < top_) top_ = selected_;
    if (selected_ >= top_ + vis) top_ = selected_ - vis + 1;
    top_ = std::clamp(top_, 0, std::max(0, totalRows - vis));

    for (int i = 0; i < vis; ++i) {
      const int idx = top_ + i;
      if (idx >= totalRows) break;
      const int ry = listTop + i * rowH;
      const bool focused = (idx == selected_);

#ifdef KINDLE_PW1_NATIVE
      if (!deleteConfirm_) {
        hits.add(idx, leftX, ry, innerW, rowH);
      }
#endif

      if (focused) {
        renderer.drawRect(leftX, ry, innerW, rowH - 4, true);
        renderer.fillRect(leftX, ry, isDxg ? 6 : 5, rowH - 4, true);
      }

      const int tx = leftX + (isDxg ? 18 : 14);
      if (idx == static_cast<int>(items_.size())) {
        const char* actionLbl = directNoteMode_ ? "+  New Book Note (no highlight)" : "+  Highlight New Passage";
        const int ty = ry + std::max(4, (rowH - 4 - ui10LH) / 2);
        renderer.drawText(UI_10_FONT_ID, tx, ty, actionLbl, true, EpdFontFamily::BOLD);
      } else {
        const auto& it = items_[idx];
        const char* badge = it.hasNote ? "Edit Note  >" : "Add Note  >";
        const int bw = renderer.getTextWidth(SMALL_FONT_ID, badge, focused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
        const int bx = rightX - bw - (isDxg ? 14 : 10);
        renderer.drawText(SMALL_FONT_ID, bx, ry + (rowH - 4 - smallLH) / 2, badge, true,
                          focused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);

        const int maxW = std::max(60, bx - tx - (isDxg ? 18 : 12));
        std::string quoted = "\"" + it.text + "\"";
        for (char& c : quoted) {
          if (c == '\n' || c == '\r') c = ' ';
        }
        const auto qLines = renderer.wrappedText(UI_10_FONT_ID, quoted.c_str(), maxW, 2,
                                                 focused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
        const int blockH = static_cast<int>(qLines.size()) * (ui10LH + 2);
        int ty = ry + std::max(4, (rowH - 4 - blockH) / 2);
        for (const auto& ql : qLines) {
          renderer.drawText(UI_10_FONT_ID, tx, ty, ql.c_str(), true,
                            focused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
          ty += ui10LH + 2;
        }
      }

      if (!focused && i + 1 < vis && idx + 1 < totalRows) {
        renderer.drawLine(leftX, ry + rowH - 2, rightX, ry + rowH - 2, true);
      }
    }

    renderer.drawLine(leftX, footTop, rightX, footTop, true);
#ifdef KINDLE_PW1_NATIVE
    if (deleteConfirm_) {
      renderer.drawText(SMALL_FONT_ID, leftX, footTop + 8, "Delete this highlight?", true, EpdFontFamily::BOLD);
      const int btnY = footTop + 8 + smallLH + 8;
      const int gap = 14;
      const int btnW = (innerW - gap) / 2;
      const char* delLbl = "DELETE HIGHLIGHT";
      const char* canLbl = "CANCEL";
      const int delW = renderer.getTextWidth(SMALL_FONT_ID, delLbl, EpdFontFamily::BOLD);
      const int canW = renderer.getTextWidth(SMALL_FONT_ID, canLbl, EpdFontFamily::BOLD);
      const int delX = leftX;
      const int canX = leftX + btnW + gap;

      renderer.fillRect(delX, btnY, btnW, delBtnH, true);
      renderer.drawText(SMALL_FONT_ID, delX + std::max(4, (btnW - delW) / 2),
                        btnY + std::max(0, (delBtnH - smallLH) / 2), delLbl, false, EpdFontFamily::BOLD);
      hits.add(kHitDeleteConfirm, delX, btnY, btnW, delBtnH);

      renderer.fillRect(canX, btnY, btnW, delBtnH, false);
      renderer.drawRect(canX, btnY, btnW, delBtnH, true);
      renderer.drawText(SMALL_FONT_ID, canX + std::max(4, (btnW - canW) / 2),
                        btnY + std::max(0, (delBtnH - smallLH) / 2), canLbl, true, EpdFontFamily::BOLD);
      hits.add(kHitDeleteCancel, canX, btnY, btnW, delBtnH);
    } else {
      const std::string truncHint = renderer.truncatedText(
          SMALL_FONT_ID, "Tap row: Add/Edit Note  ·  Swipe right: Delete", innerW, EpdFontFamily::REGULAR);
      renderer.drawText(SMALL_FONT_ID, leftX, footTop + (isDxg ? 10 : 7), truncHint.c_str(), true,
                        EpdFontFamily::REGULAR);
    }
    hits.commit();
#else
    const char* hint = deleteConfirm_
                           ? "Confirm: Delete this highlight  ·  Back: Cancel"
                           : "Confirm: Add/Edit Note  ·  Left: Delete Highlight  ·  Back: Return";
    renderer.drawText(SMALL_FONT_ID, leftX, footTop + (isDxg ? 10 : 7), hint, true,
                      deleteConfirm_ ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
#endif
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }

 private:
  void openNoteForSelected() {
    if (selected_ < 0 || selected_ >= static_cast<int>(items_.size())) return;
    const std::string qText = items_[selected_].text;
    kindle3::notes::NoteEntry existing;
    const bool hasExisting = kindle3::notes::findNoteForQuote(qText, existing);
    const uint64_t existingId = existing.id;

    auto ed = makeUniqueNoThrow<NoteEditorActivity>(
        renderer, mappedInput, hasExisting ? "Edit Highlight Note" : "Highlight Note", hasExisting ? existing.text : "",
        bookTitle_, qText);
    if (!ed) return;
    startActivityForResult(std::move(ed), [this, hasExisting, existingId, qText](const ActivityResult& res) {
      if (!res.isCancelled) {
        const std::string nt = std::get<KeyboardResult>(res.data).text;
        if (!nt.empty()) {
          if (hasExisting) {
            kindle3::notes::updateNote(existingId, nt);
          } else {
            kindle3::notes::addNote(bookPath_, bookTitle_, nt, qText);
          }
          kindle3::notes_export::syncAllToNotesFolder();
          changed_ = true;
        }
      }
      finishWith(changed_ ? "changed" : "");
    });
  }

  void finishWith(std::string tag) {
    if (tag.empty()) {
      ActivityResult res;
      res.isCancelled = true;
      setResult(std::move(res));
    } else {
      setResult(KeyboardResult{std::move(tag)});
    }
    finish();
  }

  std::string bookPath_;
  std::string bookTitle_;
  std::vector<Item> items_;
  bool directNoteMode_ = false;
  int selected_ = 0;
  int top_ = 0;
  bool deleteConfirm_ = false;
  bool changed_ = false;
#ifdef KINDLE_PW1_NATIVE
  static constexpr int kHitDeleteConfirm = 100000;
  static constexpr int kHitDeleteCancel = 100001;
  kindle3::touch::HitList hits_;
#endif
};
