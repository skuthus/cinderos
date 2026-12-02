#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Kindle3NotesStore.h"
#include "activities/Activity.h"
#include "components/OptionPopup.h"
#include "components/UITheme.h"

// CinderOS Editorial Notebook hub: tabbed Bookmarks, Highlights,
// and Book-Organized Notes (Book Notes & Highlight Notes via physical QWERTY keyboard).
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
  void onExit() override;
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
    uint64_t timestamp = 0;
    size_t loadOrder = 0;
    int spineIndex = -1;
    int page = 0;
    int totalPages = 0;
    bool hasVisibleTextOffset = false;
    uint32_t visibleTextOffset = 0;
  };

  enum class BookmarkSort : uint8_t {
    Recent = 0,
    BookAZ = 1,
    Progress = 2,
  };

  enum class HighlightSort : uint8_t {
    Recent = 0,
    BookAZ = 1,
    Oldest = 2,
  };

  struct NoteBookGroup {
    std::string key;        // normalized bookPath, or title, or "" for General Notes
    std::string bookPath;   // empty for General Notes
    std::string bookTitle;  // "General Notes" when bookPath & title empty
    bool isGeneral = false;
    uint64_t latestAt = 0;
    int bookNoteCount = 0;
    int clippingNoteCount = 0;
    std::vector<size_t> noteIndices;  // indices into notes_ (book notes first, then highlight notes)
  };

  struct BookChoice {
    std::string path;
    std::string title;
    bool isGeneral = false;
  };

  Tab activeTab_ = Tab::Bookmarks;
  std::string activeBookPath_;
  std::string activeBookTitle_;

  std::vector<BookmarkRow> bookmarks_;
  std::vector<size_t> visibleBookmarkIndices_;
  BookmarkSort bookmarkSort_ = BookmarkSort::Recent;
  std::string bookmarkBookFilter_;  // empty = All Books (matches BookmarkRow::bookTitle)
  std::vector<QuoteRow> quotes_;
  std::vector<size_t> visibleQuoteIndices_;
  HighlightSort highlightSort_ = HighlightSort::Recent;
  std::string highlightBookFilter_;  // empty = All Books (matches QuoteRow::bookTitle)
  OptionPopup highlightPopup_;
  std::vector<kindle3::notes::NoteEntry> notes_;
  std::vector<NoteBookGroup> noteGroups_;

  int sel_[3] = {0, 0, 0};
  int top_[3] = {0, 0, 0};

  // Sub-list state when viewing notes inside a single selected book
  bool inNoteBook_ = false;
  std::string selectedNoteGroupKey_;
  int noteBookSel_ = 0;
  int noteBookTop_ = 0;

  // Full-screen searchable book picker for "+ New Book Note"
  bool inBookPicker_ = false;
  std::string bookPickerQuery_;
  std::vector<BookChoice> allBookChoices_;
  std::vector<size_t> filteredBookChoices_;
  int bookPickerSel_ = 0;
  int bookPickerTop_ = 0;

  // Detail sub-view state (full highlight reader, note viewer/editor, or QR share sheet)
  bool inDetail_ = false;
  bool showingQr_ = false;
  int detailIndex_ = -1;
  int detailBtn_ = 0;  // Highlight detail action: 0 = Go to Page, 1 = Add/Edit Note, 2 = Share QR, 3 = Delete
  bool deleteConfirm_ = false;
  std::string qrPayload_;
  std::string qrHeading_;
  std::string qrPreview_;

  void reloadAll();
  void loadBookmarks();
  void rebuildVisibleBookmarks();
  void openBookmarkFilterMenu();
  void openBookmarkBookFilterPicker();
  void loadQuotes();
  void rebuildVisibleQuotes();
  void openHighlightFilterMenu();
  void openHighlightBookFilterPicker();
  void loadNotes();
  void rebuildNoteGroups();
  const NoteBookGroup* findSelectedNoteGroup() const;

  int currentCount() const;
  int visibleRowCount(int pageHeight) const;
  int bookPickerVisibleRowCount(int pageHeight) const;
  void clampSelection(int pageHeight);
  void clampNoteBookSelection(int pageHeight);
  void clampBookPickerSelection(int pageHeight);
  void filterBookChoices();
  void closeBookPicker();
  void openBookNotePicker();
  void openBookNoteEditor(const std::string& bookPath, const std::string& bookTitle);
  void openNewGeneralNoteEditor();
  void openEditNoteKeyboard(const kindle3::notes::NoteEntry& note);
  void openQuoteNoteKeyboard(const QuoteRow& quote);
  void deleteQuote(const QuoteRow& quote);

  void renderList(const Rect& content, int pageWidth, int pageHeight);
  void renderNoteBookList(const Rect& content, int pageWidth, int pageHeight);
  void renderBookPicker(const Rect& content, int pageWidth, int pageHeight);
  void renderDetail(const Rect& content, int pageWidth, int pageHeight);
  void renderQrShare(const Rect& content, int pageWidth, int pageHeight);
};
