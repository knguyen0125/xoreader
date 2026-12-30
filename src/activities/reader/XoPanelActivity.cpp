#include "XoPanelActivity.h"

#if XO_ENGINE

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstdlib>

#include "ClippingStore.h"
#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {

constexpr unsigned long kMessageMs = 1500;
// A definition longer than this is cut, with a mark: its layout must fit in
// memory next to the text.
constexpr size_t kMaxDefinition = 20 * 1024;

void yieldToOthers(void*) { vTaskDelay(1); }

}  // namespace

void XoPanelActivity::onEnter() {
  Activity::onEnter();
  under_ = makeUniqueNoThrow<uint8_t[]>(kUnderCapacity);
  XoReaderBook* book = XoReaderBook::current();
  if (book != nullptr) {
    RenderLock lock;
    if (mode_ == Mode::Notes) {
      links_ = book->pageLinks();
    } else {
      readWords();
      // Start in the middle of the page: on average the shortest way.
      const int middle = renderer.getScreenHeight() / 2;
      while (selected_ + 1 < words_.words.size() && words_.words[selected_].baselineY < middle) ++selected_;
    }
  }
  if (count() == 0) {
    cancel_ = true;
    return;
  }
  // One link: open it at once, without a selection screen.
  if (mode_ == Mode::Notes && links_.size() == 1) {
    openLink_ = true;
    view_ = View::Panel;
  }
  requestUpdate();
}

XoPanelActivity::Box XoPanelActivity::boxOf(const size_t index) const {
  int x, y, w, h;
  if (mode_ == Mode::Notes) {
    const auto& l = links_[index];
    x = l.x - 3, y = l.y - 1, w = l.width + 6, h = l.height + 2;
  } else {
    const auto& word = words_.words[index];
    x = word.x - 2, y = word.top(), w = word.width + 4, h = word.tall();
  }
  // Inside the screen.
  const int right = std::min(x + w, renderer.getScreenWidth()), end = std::min(y + h, renderer.getScreenHeight());
  x = std::max(x, 0);
  y = std::max(y, 0);
  return {static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<int16_t>(right - x), static_cast<int16_t>(end - y)};
}

void XoPanelActivity::readWords() {
  words_ = XoReaderBook::current()->pageWords(renderer, chapter_, page_);
  if (mode_ != Mode::Clip) return;
  // A list marker has no place in the text.
  auto& words = words_.words;
  words.erase(std::remove_if(words.begin(), words.end(), [](const auto& w) { return w.from == w.to; }), words.end());
}

// Clip: the first or the last word of the next page in `direction`.
bool XoPanelActivity::turnPage(const int direction) {
  XoReaderBook* book = XoReaderBook::current();
  if (mode_ != Mode::Clip || book == nullptr) return false;
  RenderLock lock;
  const uint32_t pages = book->chapter(chapter_).pages, before = page_;
  for (;;) {  // over pages with no words
    if (direction < 0 ? page_ == 0 : page_ + 1 >= pages) {
      page_ = before;
      readWords();
      return false;
    }
    page_ += direction;
    readWords();
    if (!words_.words.empty()) break;
  }
  selected_ = direction < 0 ? words_.words.size() - 1 : 0;
  underValid_ = false;
  return true;
}

// The marks for drawPage: the clippings that exist, and the selection.
void XoPanelActivity::markClip() {
  XoReaderBook* book = XoReaderBook::current();
  if (mode_ != Mode::Clip || book == nullptr) return;
  auto marks = clippings_;
  if (started_) {
    const auto& word = words_.words[selected_];
    marks.insert(marks.begin(), {std::min(start_.first, word.from), std::max(start_.second, word.to)});
  }
  book->setHighlights(chapter_, std::move(marks));
}

void XoPanelActivity::finishClip() {
  XoReaderBook* book = XoReaderBook::current();
  if (book == nullptr) {
    cancel_ = true;
    return;
  }
  const auto& word = words_.words[selected_];
  ClippingResult clip;
  clip.startOffset = std::min(start_.first, word.from);
  clip.endOffset = std::max(start_.second, word.to);
  const uint32_t first = std::min(startPage_, page_), last = std::max(startPage_, page_);
  bool ok = false;
  {
    RenderLock lock;
    ok = book->clipText(renderer, chapter_, first, last, &clip.startOffset, &clip.endOffset, CLIPPING_TEXT_MAX, &clip.text);
    underValid_ = false;
  }
  if (!ok) {
    showMessage(StrId::STR_CLIPPING_TOO_LONG);
    return;
  }
  clip.startPageOffset = static_cast<uint16_t>(first);  // here: the pages of the chapter
  clip.endPageOffset = static_cast<uint16_t>(last);
  clip.wordCount = static_cast<uint16_t>(1 + std::count(clip.text.begin(), clip.text.end(), ' '));
  ActivityResult result;
  result.data = std::move(clip);
  setResult(std::move(result));
  finish();
}

// The nearest item on the next line in `direction`.
void XoPanelActivity::moveLine(const int direction) {
  const XoReaderBook* book = XoReaderBook::current();
  if (book != nullptr && book->drawnVertical()) {  // the next line is at the left
    const Box from = boxOf(selected_);
    size_t best = selected_;
    int bestX = 0, bestY = 0;
    for (size_t i = 0; i < count(); ++i) {
      const Box b = boxOf(i);
      const int dx = (from.x + from.width - (b.x + b.width)) * direction;
      if (dx <= from.width / 2) continue;
      const int dy = std::abs(b.y + b.height / 2 - (from.y + from.height / 2));
      if (best == selected_ || dx < bestX - from.width / 2 || (dx < bestX + from.width / 2 && dy < bestY)) best = i, bestX = dx, bestY = dy;
    }
    if (best == selected_ && turnPage(direction)) return;
    selected_ = best;
    return;
  }
  const Box from = boxOf(selected_);
  const int fromX = from.x + from.width / 2, fromY = from.y + from.height;
  size_t best = selected_;
  int bestY = 0, bestX = 0;
  for (size_t i = 0; i < count(); ++i) {
    const Box b = boxOf(i);
    const int dy = (b.y + b.height - fromY) * direction;
    if (dy <= from.height / 2) continue;  // the same line, or the other way
    const int dx = std::abs(b.x + b.width / 2 - fromX);
    const bool nearerLine = best == selected_ || dy < bestY - from.height / 2;
    if (nearerLine || (dy < bestY + from.height / 2 && dx < bestX)) {
      best = i;
      bestY = dy;
      bestX = dx;
    }
  }
  if (best == selected_ && turnPage(direction)) return;
  selected_ = best;
}

void XoPanelActivity::close() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

void XoPanelActivity::showMessage(const StrId message) {
  message_ = message;
  messageShown_ = false;
  view_ = View::Message;
  requestUpdate();
}

void XoPanelActivity::confirm() {
  if (mode_ == Mode::Notes) {
    openLink_ = true;
    again_ = false;
    view_ = View::Panel;
    requestUpdate();
  } else if (mode_ == Mode::Clip) {
    if (started_) {
      finishClip();
      return;
    }
    const auto& word = words_.words[selected_];
    started_ = true;
    keeps_ = Keeps::Moves;
    start_ = {word.from, word.to};
    startPage_ = page_;
    underValid_ = false;  // draw the page with the marks
    requestUpdate();
  } else {
    again_ = false;
    lookUp();
  }
}

void XoPanelActivity::lookUp() {
  if (SETTINGS.dictionaryName[0] == '\0') {
    showMessage(StrId::STR_DICT_NO_DICT_SET);
    return;
  }
  const uint32_t t0 = millis();
  if (!dictionary_) {
    dictionary_ = makeUniqueNoThrow<Dictionary>();
    dictionaryOk_ = dictionary_ && dictionary_->open(SETTINGS.dictionaryName);
    if (dictionaryOk_ && dictionary_->needsIndex()) {
      // Once per dictionary: its index is a file next to it.
      view_ = View::Message;
      message_ = StrId::STR_DICT_INDEXING;
      requestUpdateAndWait();
      dictionaryOk_ = dictionary_->buildIndex(&yieldToOthers, nullptr, nullptr);
    }
  }
  if (!dictionaryOk_) {
    dictionary_.reset();
    showMessage(StrId::STR_DICT_ERROR);
    return;
  }
  const char* word = words_.textOf(selected_);
  std::string raw, headword;
  auto result = Dictionary::LookupResult::NotFound;
  bool found = false;
  if (words_.words[selected_].hyphen && selected_ + 1 < words_.words.size()) {
    // A word cut at the line end: first without the hyphen, then with it.
    std::string first = word;
    while (!first.empty() && first.back() == '-') first.pop_back();
    const char* second = words_.textOf(selected_ + 1);
    found = dictionary_->lookup((first + second).c_str(), raw, headword, &result) ||
            dictionary_->lookup((first + "-" + second).c_str(), raw, headword, &result);
  }
  if (!found) found = dictionary_->lookup(word, raw, headword, &result);
  LOG_INF("XO", "[DICT] lookup: %s in %u ms, %u B", found ? "found" : "not found", static_cast<unsigned>(millis() - t0),
          static_cast<unsigned>(raw.size()));
  if (!found) {
    showMessage(result == Dictionary::LookupResult::LowMemory    ? StrId::STR_DICT_LOW_MEMORY
                : result == Dictionary::LookupResult::Decompress ? StrId::STR_DICT_DECOMPRESS_ERROR
                : result == Dictionary::LookupResult::ReadError  ? StrId::STR_DICT_READ_FAILED
                                                                 : StrId::STR_DICT_NOT_FOUND);
    return;
  }
  const bool cut = raw.size() > kMaxDefinition;
  if (cut) {
    size_t end = kMaxDefinition;
    while (end > 0 && (static_cast<uint8_t>(raw[end]) & 0xC0) == 0x80) --end;  // not inside a character
    const size_t tag = raw.rfind('<', end);
    if (dictionary_->definitionsAreHtml() && tag != std::string::npos && raw.find('>', tag) >= end) end = tag;
    raw.resize(end);
  }
  RenderLock lock;
  definition_ = "<h4>" + xo::Reader::cleanMarkup(headword, false) + "</h4>" +
                xo::Reader::cleanMarkup(raw, dictionary_->definitionsAreHtml());
  if (cut) definition_ += "<p>[...]</p>";
  openText_ = true;
  view_ = View::Panel;
  requestUpdate();
}

void XoPanelActivity::loop() {
  if (cancel_) {
    close();
    return;
  }
  if (jump_) {
    ActivityResult result;
    const auto& l = links_[selected_];
    result.data = FootnoteResult{l.file + (l.id.empty() ? "" : "#" + l.id)};
    setResult(std::move(result));
    finish();
    return;
  }
  // A press during a drawing waits for its end, if keeps_ says so. While another
  // view opens, all presses are dropped: they are for a screen not yet shown.
  using Button = MappedInputManager::Button;
  const bool backPressed = mappedInput.wasReleased(Button::Back);
  const bool okPressed = mappedInput.wasReleased(Button::Confirm) || mappedInput.wasPowerSingleClick();
  const bool left = mappedInput.wasPressed(Button::Left);
  const bool right = mappedInput.wasPressed(Button::Right);
  const bool up = mappedInput.wasPressed(Button::Up);
  const bool down = mappedInput.wasPressed(Button::Down);
  // In a vertical line the next word is below, and the next line at the left.
  const XoReaderBook* shown = XoReaderBook::current();
  const bool lines = view_ != View::Panel && shown != nullptr && shown->drawnVertical();
  const int step = lines ? (down ? 1 : up ? -1 : left ? 2 : right ? -2 : 0) : right ? 1 : left ? -1 : down ? 2 : up ? -2 : 0;
  if (view_ == View::Message) {  // "not found": it ends by itself, or with a move or Back
    if (!messageShown_) return;
    if (step != 0 && moveCount_ < kMaxMoves) moves_[moveCount_++] = static_cast<int8_t>(step);
    if (moveCount_ == 0 && !backPressed && millis() - messageTime_ < kMessageMs) return;
    if (mode_ == Mode::Notes && links_.size() == 1) {
      close();
      return;
    }
    ready_ = false;
    keeps_ = Keeps::Moves;
    messageShown_ = false;
    view_ = View::Select;
    requestUpdate();
    return;
  }
  const bool open = then_ == Then::Nothing;  // a press after "open this word" is too late
  if (open && (backPressed || okPressed) && (ready_ || keeps_ == Keeps::All)) then_ = backPressed ? Then::Back : Then::Open;
  else if (open && (ready_ || keeps_ != Keeps::Nothing) && step != 0 && moveCount_ < kMaxMoves) moves_[moveCount_++] = static_cast<int8_t>(step);
  if (!ready_) return;
  keeps_ = Keeps::Nothing;
  const bool back = then_ == Then::Back, ok = then_ == Then::Open;
  then_ = Then::Nothing;
  if (back) moveCount_ = 0;
  if (ok) applyMoves();  // without a drawing: the next view shows the word

  if (view_ == View::Panel) {
    if (back) {
      if (count() == 1) {
        close();
        return;
      }
      ready_ = false;
      keeps_ = Keeps::Moves;
      view_ = View::Select;
      requestUpdate();
    } else if (ok) {
      if (mode_ == Mode::Notes) jump_ = true;
    } else {
      makeMoves();
    }
    return;
  }

  if (back) {
    if (started_) {  // select the first word again
      ready_ = false;
      keeps_ = Keeps::Moves;
      started_ = false;
      underValid_ = false;
      requestUpdate();
      return;
    }
    close();
    return;
  }
  if (ok) {
    ready_ = false;
    confirm();
    return;
  }
  makeMoves();
}

void XoPanelActivity::move(const int step) {
  const int direction = step > 0 ? 1 : -1;
  if (view_ == View::Panel) {
    if (direction > 0 ? panelPage_ + 1 < panelPages_ : panelPage_ > 0) panelPage_ += direction;
  } else if (step == 2 || step == -2) {
    moveLine(direction);
  } else if (direction > 0 ? selected_ + 1 < count() : selected_ > 0) {
    selected_ += direction;
  } else {
    turnPage(direction);
  }
}

// All waiting moves. False: nothing is different.
bool XoPanelActivity::applyMoves() {
  if (moveCount_ == 0) return false;
  const size_t before = selected_;
  const uint32_t pageBefore = page_, panelBefore = panelPage_;
  for (size_t i = 0; i < moveCount_; ++i) move(moves_[i]);
  LOG_DBG("XO", "[PANEL] %u moves: item %u to %u", static_cast<unsigned>(moveCount_), static_cast<unsigned>(before),
          static_cast<unsigned>(selected_));
  moveCount_ = 0;
  return selected_ != before || page_ != pageBefore || panelPage_ != panelBefore;
}

// All waiting moves, then one drawing.
void XoPanelActivity::makeMoves() {
  if (!applyMoves()) return;
  keeps_ = Keeps::All;
  ready_ = false;
  if (started_) underValid_ = false;  // the marks change
  requestUpdate();
}

bool XoPanelActivity::drawPage() {
  XoReaderBook* book = XoReaderBook::current();
  underValid_ = false;
  markClip();
  if (book != nullptr && book->drawPage(renderer, chapter_, page_)) return true;
  renderer.clearScreen();
  return false;
}

void XoPanelActivity::drawMark() {
  const Box b = boxOf(selected_);
  underBox_ = b;
  underValid_ = under_ && renderer.readFramebufferRegion(b.x, b.y, b.width, b.height, under_.get(), kUnderCapacity) > 0;
  XoReaderBook::drawMark(renderer, b);
}

// The hints are at the buttons: only in portrait is that below the text. Else
// they would hide a part of the page.
bool XoPanelActivity::hintsFit() const { return renderer.getOrientation() == GfxRenderer::Portrait; }

void XoPanelActivity::drawHints() {
  if (!hintsFit()) return;
  if (view_ == View::Panel) {
    const bool more = panelPages_ > 1;
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), mode_ == Mode::Notes ? tr(STR_OPEN) : "",
                                              more ? tr(STR_DIR_LEFT) : "", more ? tr(STR_DIR_RIGHT) : "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    return;
  }
  const char* ok = mode_ != Mode::Clip ? tr(STR_OPEN) : started_ ? tr(STR_CLIP) : tr(STR_SELECT);
  // On a Hebrew page the next word is on the left: "Right" would be wrong.
  const XoReaderBook* book = XoReaderBook::current();
  const bool toLeft = book != nullptr && book->drawnToLeft();
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), ok, toLeft ? tr(STR_PREVIOUS) : tr(STR_DIR_LEFT),
                                            toLeft ? tr(STR_NEXT) : tr(STR_DIR_RIGHT));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void XoPanelActivity::renderSelect() {
  if (underValid_) {
    renderer.writeFramebufferRegion(underBox_.x, underBox_.y, underBox_.width, underBox_.height, under_.get());
    drawMark();
  } else {
    drawPage();
    drawMark();
    drawHints();
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void XoPanelActivity::renderPanel() {
  XoReaderBook* book = XoReaderBook::current();
  if (book == nullptr) {
    cancel_ = true;
    return;
  }
  const int bottom = renderer.getScreenHeight() - (hintsFit() ? UITheme::getInstance().getMetrics().buttonHintsHeight : 0);
  int rounds = 0;
  while (openLink_ || openText_) {
    const bool link = openLink_;
    panelPage_ = 0;
    panelPages_ = 0;
    book->placePanel(boxOf(selected_), bottom);
    if (openLink_) {
      openLink_ = false;
      const auto& l = links_[selected_];
      const std::string& file = l.file;
      if (l.id.empty()) {
        jump_ = true;
        return;
      }
      // One pass over a note file, the first time one of its notes opens.
      if (!book->noteFileReady(file)) GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
      const auto result = book->openNote(renderer, chapter_, file, l.id);
      if (result == xo::Reader::NoteResult::Opened) {
        panelPages_ = book->reader().panelPages();
      } else {
        jump_ = true;  // a place in the book, or a note that cannot be read alone
        return;
      }
    } else {
      openText_ = false;
      if (book->openText(renderer, definition_)) panelPages_ = book->reader().panelPages();
      if (panelPages_ == 0) {
        std::string().swap(definition_);
        drawPage();
        GUI.drawPopup(renderer, tr(STR_DICT_ERROR));
        message_ = StrId::STR_DICT_ERROR;
        messageShown_ = true;
        messageTime_ = millis();
        view_ = View::Message;
        return;
      }
    }
    // As for a page: a script whose font has no index yet. Then the same text again.
    const bool boxes = book->reader().panelFewFonts() && !again_;
    again_ = again_ || boxes;
    if ((!book->wantsFonts() && !boxes) || ++rounds > 2) break;
    drawPage();  // it stays on the screen, with "Loading" over it
    drawMark();
    book = XoReaderBook::readyFonts(renderer);
    if (book == nullptr) {
      cancel_ = true;
      return;
    }
    (link ? openLink_ : openText_) = true;
  }
  std::string().swap(definition_);
  underValid_ = false;
  if (!book->drawPanel(renderer, chapter_, page_, panelPage_)) {
    cancel_ = true;
    return;
  }
  if (book->lettersMissing() && mode_ == Mode::Notes && !again_) {  // as the reader does it for a page
    again_ = true;
    openLink_ = XoReaderBook::readyFonts(renderer) != nullptr;
    cancel_ = !openLink_;
    if (openLink_) renderPanel();
    return;
  }
  drawHints();
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void XoPanelActivity::render(RenderLock&&) {
  if (cancel_ || jump_) return;
  switch (view_) {
    case View::Select: renderSelect(); break;
    case View::Panel: renderPanel(); break;
    case View::Message:
      if (underValid_) {  // the moves before this press had no drawing
        renderer.writeFramebufferRegion(underBox_.x, underBox_.y, underBox_.width, underBox_.height, under_.get());
        drawMark();
      }
      GUI.drawPopup(renderer, I18N.get(message_));
      underValid_ = false;  // the popup is on the page
      messageTime_ = millis();
      messageShown_ = message_ != StrId::STR_DICT_INDEXING;
      break;
  }
  ready_ = true;
}

#endif  // XO_ENGINE
