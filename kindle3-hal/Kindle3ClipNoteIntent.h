#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace kindle3::clip_note_intent {

inline bool& addNoteFlag() {
  static bool flag = false;
  return flag;
}

inline void setAddNoteAfterClip(const bool v) { addNoteFlag() = v; }

inline bool consumeAddNoteAfterClip() {
  const bool v = addNoteFlag();
  addNoteFlag() = false;
  return v;
}

// Physical keyboard reader shortcuts (H = Highlights, N = Book Note, D = Dictionary Lookup, B = Toggle Bookmark).
enum class ReaderKeyAction : int { None = 0, Highlights = 1, Note = 2, Lookup = 3, Bookmark = 4 };

inline std::atomic<int>& readerKeySlot() {
  static std::atomic<int> slot{0};
  return slot;
}

inline void postReaderKeyAction(const ReaderKeyAction act) {
  readerKeySlot().store(static_cast<int>(act), std::memory_order_release);
}

inline ReaderKeyAction consumeReaderKeyAction() {
  return static_cast<ReaderKeyAction>(readerKeySlot().exchange(0, std::memory_order_acq_rel));
}

inline void clearReaderKeyAction() { readerKeySlot().store(0, std::memory_order_release); }

// Active book metadata for in-book clipping/note activities.
struct ActiveBook {
  std::string path;
  std::string title;
};

inline ActiveBook& activeBook() {
  static ActiveBook book;
  return book;
}

inline void setActiveReaderBook(std::string path, std::string title) {
  auto& b = activeBook();
  b.path = std::move(path);
  b.title = std::move(title);
}

inline void clearActiveReaderBook() {
  auto& b = activeBook();
  b.path.clear();
  b.title.clear();
}

inline ActiveBook getActiveReaderBook() { return activeBook(); }

// Highlights present on the current reader page, shared with ClipSelectionActivity
// so selecting an already-highlighted word lets the user immediately Add/Edit Note or Delete.
struct PageHighlightSpan {
  size_t clippingIndex = 0;
  uint16_t startWord = 0;
  uint16_t endWord = 0;
  uint32_t startOffset = UINT32_MAX;
  uint32_t endOffset = 0;
  bool hasNote = false;
};

inline std::vector<PageHighlightSpan>& pageHighlightsStore() {
  static std::vector<PageHighlightSpan> spans;
  return spans;
}

inline void setPageHighlights(std::vector<PageHighlightSpan> spans) { pageHighlightsStore() = std::move(spans); }

inline void clearPageHighlights() { pageHighlightsStore().clear(); }

inline const std::vector<PageHighlightSpan>& getPageHighlights() { return pageHighlightsStore(); }

// Action chosen on an existing highlight from inside ClipSelectionActivity.
enum class ExistingClipAction : int { None = 0, EditNote = 1, Delete = 2 };

struct ExistingActionState {
  ExistingClipAction action = ExistingClipAction::None;
  size_t clippingIndex = 0;
};

inline ExistingActionState& existingActionState() {
  static ExistingActionState st;
  return st;
}

inline void setExistingAction(const ExistingClipAction act, const size_t clippingIndex) {
  auto& st = existingActionState();
  st.action = act;
  st.clippingIndex = clippingIndex;
}

inline bool consumeExistingAction(ExistingClipAction& outAct, size_t& outIndex) {
  auto& st = existingActionState();
  if (st.action == ExistingClipAction::None) return false;
  outAct = st.action;
  outIndex = st.clippingIndex;
  st.action = ExistingClipAction::None;
  st.clippingIndex = 0;
  return true;
}

inline void clearExistingAction() {
  auto& st = existingActionState();
  st.action = ExistingClipAction::None;
  st.clippingIndex = 0;
}

// Vertical screen coordinate of the most recently looked-up word so the floating
// dictionary card positions itself in the opposite half of the book page.
inline int& lastLookupWordYSlot() {
  static int y = -1;
  return y;
}

inline void setLastLookupWordY(const int y) { lastLookupWordYSlot() = y; }
inline int getLastLookupWordY() { return lastLookupWordYSlot(); }

}  // namespace kindle3::clip_note_intent
