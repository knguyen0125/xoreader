#pragma once

// XOReader: endnotes and word lookup over the current page. The page stays
// on the screen; the note or the definition is laid out alone by the engine
// and shown in a panel. Built only in env:xoreader.

#if XO_ENGINE

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "XoReaderBook.h"
#include "XoSelect.h"
#include "activities/Activity.h"
#include "util/Dictionary.h"

// Select on the page: words, notes, or a clipping. A strip shows which one, and a
// hold of Confirm goes to the next one (XoSelect.h). Previous and Next move, Up
// and Down go by lines, Confirm opens.
//
// Words: the word is looked up in the dictionary.
// Notes: the note shows in a panel, at the bottom, or at the top when its link is
// in the bottom half: the link stays visible, with its mark. In the panel,
// Previous and Next go through its pages and then to the next note, Confirm goes
// on and then closes, Back goes to the selection. A link that is no note goes to
// its place.
// Clip: the first word, then the last one, also on another page of the chapter.
// The words between them are marked.
// Result: cancelled, a FootnoteResult with the place to go to, or a
// ClippingResult.
class XoPanelActivity final : public Activity {
 public:
  using Kind = xoSelect::Kind;

  // `kind`: what to start with. Nothing: what the book remembers.
  XoPanelActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::optional<Kind> kind, size_t chapter,
                  uint32_t page, std::vector<XoReaderBook::Range> clippings = {})
      : Activity("XoPanel", renderer, mappedInput),
        wanted_(kind),
        chapter_(chapter),
        page_(page),
        clippings_(std::move(clippings)) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool acceptsRemoteInput() const override { return ready_; }

 private:
  enum class View : uint8_t { Select, Panel, Message };
  using Box = XoReaderBook::Box;

  size_t count() const { return kind_ == Kind::Notes ? links_.size() : words_.words.size(); }
  void start(Kind kind, const Box* from);
  void switchKind();
  void nextNote(int direction);
  uint32_t idOf(size_t link) const { return xoSelect::noteId(links_[link].file.c_str(), links_[link].id.c_str()); }
  // The strip with Words, Notes and Clip: at the bottom, or at the top when the
  // selection is under it. True: it changed its side.
  bool placeStrip();
  int stripHeight() const;
  int bottomOfPage() const;
  void drawStrip();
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

  const std::optional<Kind> wanted_;
  Kind kind_ = Kind::Words;
  xoSelect::Memory memory_;
  bool remember_ = false;  // memory_ changed
  bool stripAtTop_ = false;
  const size_t chapter_;
  uint32_t page_;
  std::vector<XoReaderBook::Link> links_;
  uint32_t linksPage_ = 0;  // links_ are of this page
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
  enum class Then : uint8_t { Nothing, Open, Back, Switch };
  Then then_ = Then::Nothing;
  bool openLink_ = false;      // render: lay the selected note out first
  bool byMove_ = false;        // it came with Next: a link that is no note must not jump
  bool again_ = false;         // this note was drawn again for its letters
  bool openText_ = false;      // render: lay out definition_ first
  bool jump_ = false;          // loop: leave, to the selected link's place
  bool cancel_ = false;        // loop: leave
  // Clip: the word where the selection started, and its page.
  bool started_ = false;
  XoReaderBook::Range start_{};
  size_t startWord_ = 0;
  uint32_t startPage_ = 0;
  std::vector<XoReaderBook::Range> clippings_;  // the marks of the clippings that exist
  uint32_t panelPage_ = 0;
  uint32_t panelPages_ = 0;
  StrId message_ = StrId::STR_DICT_NOT_FOUND;
  bool messageShown_ = false;
  View resume_ = View::Select;  // the view after the message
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
