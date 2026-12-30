#pragma once

// XOReader: endnotes and word lookup over the current page. The page stays
// on the screen; the note or the definition is laid out alone by the engine
// and shown in a panel. Built only in env:xoreader.

#if XO_ENGINE

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "XoReaderBook.h"
#include "activities/Activity.h"
#include "util/Dictionary.h"

// The panel is at the bottom, or at the top when the link or the word is in
// the bottom half of the page: the link or word stays visible, with its mark.
//
// Notes: the page's links are marked; one link opens at once. Previous and
// Next select a link, Confirm opens it. In the panel, Previous and Next turn
// its pages, Confirm goes to the note in the book, Back closes it. A link
// that is no note goes to its place at once.
// Words: Left and Right select a word, Up and Down a line, Confirm looks the
// word up.
// Clip: the same way to select the first and the last word, also on another
// page of the chapter. The words between them are marked.
// Result: cancelled, a FootnoteResult with the place to go to, or a
// ClippingResult.
class XoPanelActivity final : public Activity {
 public:
  enum class Mode : uint8_t { Notes, Words, Clip };

  XoPanelActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Mode mode, size_t chapter, uint32_t page,
                  std::vector<XoReaderBook::Range> clippings = {})
      : Activity("XoPanel", renderer, mappedInput),
        mode_(mode),
        chapter_(chapter),
        page_(page),
        clippings_(std::move(clippings)) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool acceptsRemoteInput() const override { return ready_; }

 private:
  enum class View : uint8_t { Select, Panel, Message };
  using Box = XoReaderBook::Box;

  size_t count() const { return mode_ == Mode::Notes ? links_.size() : words_.words.size(); }
  Box boxOf(size_t index) const;
  void moveLine(int direction);
  void move(int step);
  bool applyMoves();
  void makeMoves();
  void confirm();
  void close();
  void lookUp();
  void readWords();
  bool turnPage(int direction);
  void markClip();
  void finishClip();
  void showMessage(StrId message);
  bool drawPage();
  void drawMark();
  void drawHints();
  bool hintsFit() const;
  void renderSelect();
  void renderPanel();

  const Mode mode_;
  const size_t chapter_;
  uint32_t page_;
  const uint32_t firstPage_ = page_;
  std::vector<XoReaderBook::Link> links_;
  XoReaderBook::PageWords words_;
  size_t selected_ = 0;

  View view_ = View::Select;
  bool ready_ = false;
  // The moves that the reader asked for while the screen was drawn: a refresh
  // takes 0.5 s, and a move must not get lost. 1 and -1: an item or a page,
  // 2 and -2: a line.
  static constexpr size_t kMaxMoves = 16;
  int8_t moves_[kMaxMoves] = {};
  size_t moveCount_ = 0;
  // Which presses count during the drawing in work. After a move: all, because the
  // reader knows which word comes. When a panel closes or a clipping starts: only
  // moves, because a second Back or Confirm would leave or end it.
  enum class Keeps : uint8_t { Nothing, Moves, All };
  Keeps keeps_ = Keeps::Nothing;
  // The press after these moves: "to that word, and open it", in one go.
  enum class Then : uint8_t { Nothing, Open, Back };
  Then then_ = Then::Nothing;
  bool openLink_ = false;      // render: lay the selected note out first
  bool again_ = false;         // this note was drawn again for its letters
  bool openText_ = false;      // render: lay out definition_ first
  bool jump_ = false;          // loop: leave, to the selected link's place
  bool cancel_ = false;        // loop: leave
  // Clip: the word where the selection started, and its page.
  bool started_ = false;
  XoReaderBook::Range start_{};
  uint32_t startPage_ = 0;
  std::vector<XoReaderBook::Range> clippings_;  // the marks of the clippings that exist
  uint32_t panelPage_ = 0;
  uint32_t panelPages_ = 0;
  StrId message_ = StrId::STR_DICT_NOT_FOUND;
  bool messageShown_ = false;
  unsigned long messageTime_ = 0;

  std::string definition_;     // clean XHTML
  std::unique_ptr<Dictionary> dictionary_;
  bool dictionaryOk_ = false;

  // The pixels under the selection mark: a move redraws only two boxes.
  static constexpr size_t kUnderCapacity = 4096;
  std::unique_ptr<uint8_t[]> under_;
  Box underBox_{};
  bool underValid_ = false;
};

#endif  // XO_ENGINE
