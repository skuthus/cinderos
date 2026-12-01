#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Kindle3NotesStore.h"
#include "activities/Activity.h"
#include "components/UITheme.h"

// CinderOS Editorial Notebook hub: tabbed Bookmarks, Quotes (highlights/clippings),
// and Notes (user-created reading notes via physical QWERTY keyboard).
class NotebookActivity final : public Activity {
 public:
  enum class Tab : uint8_t {
    Bookmarks = 0,
    Quotes = 1,
    Notes = 2,
  };

  explicit NotebookActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                            Tab initialTab = Tab::Bookmarks, std::string activeBookPath = {},
                            std::string activeBookTitle = {});

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  struct BookmarkRow {
    std::string bookPath;
    std::string bookTitle;
    std::string chapterTitle;
    std::string pageLabel;
    int percent = 0;
    int spineIndex = -1;
    int page = 0;
    int totalPages = 0;
    bool hasVisibleTextOffset = false;
    uint32_t visibleTextOffset = 0;
  };

  struct QuoteRow {
    std::string bookPath;
    std::string bookTitle;
    std::string bookAuthor;
    std::string chapter;
    std::string text;
    int spineIndex = -1;
    int page = 0;
    int totalPages = 0;
    bool hasVisibleTextOffset = false;
    uint32_t visibleTextOffset = 0;
  };

  Tab activeTab_ = Tab::Bookmarks;
  std::string activeBookPath_;
  std::string activeBookTitle_;

  std::vector<BookmarkRow> bookmarks_;
  std::vector<QuoteRow> quotes_;
  std::vector<kindle3::notes::NoteEntry> notes_;

  int sel_[3] = {0, 0, 0};
  int top_[3] = {0, 0, 0};

  // Detail sub-view state (full quote reader, note viewer/editor, or QR share sheet)
  bool inDetail_ = false;
  bool showingQr_ = false;
  int detailIndex_ = -1;
  int detailBtn_ = 0;  // Quote detail action: 0 = Go to Page, 1 = Share QR
  int qrMode_ = 0;     // 0 = SMS (Messages), 1 = Email (Mail), 2 = Plain Text
  bool deleteConfirm_ = false;
  std::string qrRawText_;
  std::string qrSubject_;
  std::string qrHeading_;
  std::string qrPreview_;

  void reloadAll();
  void loadBookmarks();
  void loadQuotes();
  void loadNotes();

  int currentCount() const;
  int visibleRowCount(int pageHeight) const;
  void clampSelection(int pageHeight);
  void openNewNoteKeyboard();
  void openEditNoteKeyboard(const kindle3::notes::NoteEntry& note);

  void renderList(const Rect& content, int pageWidth, int pageHeight);
  void renderDetail(const Rect& content, int pageWidth, int pageHeight);
  void renderQrShare(const Rect& content, int pageWidth, int pageHeight);
};
