#pragma once

#include <string>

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

}  // namespace kindle3::clip_note_intent
