#include "XoPanelActivity.h"

#if XO_ENGINE

#include <GfxRenderer.h>
#include <HalStorage.h>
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

std::string memoryFile(const XoReaderBook& book) { return XoReaderBook::folderOf(book.path()) + "/select.bin"; }

xoSelect::Memory readMemory(const XoReaderBook& book) {
  xoSelect::Memory memory;
  HalFile file = Storage.open(memoryFile(book).c_str());
  if (!file) return memory;
  uint8_t bytes[xoSelect::Memory::kBytes + 1];
  const int n = file.read(bytes, sizeof(bytes));
  file.close();
  if (n > 0) memory.read(bytes, static_cast<size_t>(n));
  return memory;
}

// A damaged file only means that the next selection starts with words.
void writeMemory(const XoReaderBook& book, const xoSelect::Memory& memory) {
  uint8_t bytes[xoSelect::Memory::kBytes];
  memory.write(bytes);
  HalFile file = Storage.open(memoryFile(book).c_str(), O_RDWR | O_CREAT | O_TRUNC);
  if (!file) return;
  file.write(bytes, sizeof(bytes));
  file.close();
}

}  // namespace

void XoPanelActivity::onEnter() {
  Activity::onEnter();
  under_ = makeUniqueNoThrow<uint8_t[]>(kUnderCapacity);
  if (XoReaderBook* book = XoReaderBook::current()) {
    RenderLock lock;
    links_ = book->pageLinks();
    linksPage_ = page_;
    memory_ = readMemory(*book);
    readWords();
    const Kind kind = wanted_.value_or(memory_.kind);
    start(words_.words.empty() || (kind == Kind::Notes && !links_.empty()) ? Kind::Notes
          : kind == Kind::Notes                                            ? Kind::Words
                                                                           : kind,
          nullptr);
  }
  if (count() == 0) {
    cancel_ = true;
    return;
  }
  requestUpdate();
}

void XoPanelActivity::onExit() {
  // ActivityManager holds the RenderLock here: to take it again would wait for ever.
  if (XoReaderBook* book = XoReaderBook::current()) {
    book->showLinesBetween(0, 0);
    if (remember_) writeMemory(*book, memory_);
  }
  Activity::onExit();
}

// `from`: the selection before a switch, so the words go on where the eye is.
void XoPanelActivity::start(const Kind kind, const Box* from) {
  kind_ = kind;
  selected_ = 0;
  underValid_ = false;
  if (kind == Kind::Notes) {
    selected_ = xoSelect::firstNote(links_.size(), memory_.lastNote, [this](size_t i) { return idOf(i); });
    return;
  }
  if (from == nullptr) {
    // In the middle of the page: on average the shortest way.
    const int middle = renderer.getScreenHeight() / 2;
    while (selected_ + 1 < words_.words.size() && words_.words[selected_].baselineY < middle) ++selected_;
    return;
  }
  int best = INT32_MAX;
  const int x = from->x + from->width / 2, y = from->y + from->height / 2;
  for (size_t i = 0; i < words_.words.size(); ++i) {
    const auto& w = words_.words[i];
    const int dx = std::max({w.x - x, x - (w.x + w.width), 0}), dy = std::max({w.top() - y, y - (w.top() + w.tall()), 0});
    if (dx + 4 * dy < best) best = dx + 4 * dy, selected_ = i;  // a word of the same line first
  }
}

void XoPanelActivity::switchKind() {
  if (started_) return;  // first the end of the clipping, or Back
  const Kind kind = xoSelect::next(kind_, !words_.words.empty(), !links_.empty());
  if (kind == kind_) return;
  const Box from = boxOf(selected_);
  start(kind, &from);
  if (kind != Kind::Clip && memory_.kind != kind) {
    memory_.kind = kind;
    remember_ = true;
  }
  ready_ = false;
  keeps_ = Keeps::All;
  requestUpdate();
}

// In an open note: the one before or after it on this page.
void XoPanelActivity::nextNote(const int direction) {
  if (direction > 0 ? selected_ + 1 >= links_.size() : selected_ == 0) {
    if (links_.size() > 1) showMessage(direction > 0 ? StrId::STR_LAST_NOTE : StrId::STR_FIRST_NOTE);
    return;
  }
  selected_ += direction;
  openLink_ = true;
  byMove_ = true;
  again_ = false;
}

XoPanelActivity::Box XoPanelActivity::boxOf(const size_t index) const {
  int x, y, w, h;
  if (kind_ == Kind::Notes) {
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
  // A list marker has no place in the text.
  auto& words = words_.words;
  // A note number is no word either: Notes has it.
  const auto isNote = [this](const XoReaderBook::Word& w) {
    if (page_ != linksPage_ || !xoSelect::isNoteMark(words_.text.c_str() + w.textAt)) return false;
    const int x = w.x + w.width / 2, y = w.top() + w.tall() / 2;
    return std::any_of(links_.begin(), links_.end(), [&](const XoReaderBook::Link& l) {
      return x >= l.x && x <= l.x + l.width && y >= l.y - 2 && y <= l.y + l.height + 2;
    });
  };
  words.erase(std::remove_if(words.begin(), words.end(), [&](const auto& w) { return w.from == w.to || isNote(w); }), words.end());
}

// Clip: the first or the last word of the next page in `direction`.
bool XoPanelActivity::turnPage(const int direction) {
  XoReaderBook* book = XoReaderBook::current();
  if (kind_ != Kind::Clip || !started_ || book == nullptr) return false;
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
  if (book == nullptr) return;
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
  resume_ = view_ == View::Panel ? View::Panel : View::Select;
  view_ = View::Message;
  requestUpdate();
}

void XoPanelActivity::confirm() {
  if (kind_ == Kind::Notes) {
    openLink_ = true;
    byMove_ = false;
    again_ = false;
    view_ = View::Panel;
    requestUpdate();
  } else if (kind_ == Kind::Clip) {
    if (started_) {
      finishClip();
      return;
    }
    const auto& word = words_.words[selected_];
    started_ = true;
    keeps_ = Keeps::Moves;
    start_ = {word.from, word.to};
    startPage_ = page_;
    startWord_ = selected_;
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
  const bool held = SETTINGS.holdActions != 0 && mappedInput.wasLongPressed(Button::Confirm, SETTINGS.holdMs());
  const bool okPressed = !held && (mappedInput.wasReleased(Button::Confirm) || mappedInput.wasPowerSingleClick());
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
    ready_ = false;
    keeps_ = Keeps::Moves;
    messageShown_ = false;
    view_ = resume_;
    underValid_ = false;
    requestUpdate();
    return;
  }
  const bool open = then_ == Then::Nothing;  // a press after "open this word" is too late
  if (open && (backPressed || okPressed || held) && (ready_ || keeps_ == Keeps::All)) {
    then_ = backPressed ? Then::Back : held ? Then::Switch : Then::Open;
  }
  else if (open && (ready_ || keeps_ != Keeps::Nothing) && step != 0 && moveCount_ < kMaxMoves) moves_[moveCount_++] = static_cast<int8_t>(step);
  if (!ready_) return;
  keeps_ = Keeps::Nothing;
  const bool back = then_ == Then::Back, ok = then_ == Then::Open, change = then_ == Then::Switch;
  then_ = Then::Nothing;
  if (back) moveCount_ = 0;
  if (ok || change) {
    applyMoves();  // without a drawing: the next view shows the word
    if (view_ == View::Message) return;
    if (openLink_) {  // the moves went to the next note: it shows first
      ready_ = false;
      requestUpdate();
      return;
    }
  }

  if (view_ == View::Panel) {
    if (back) {
      ready_ = false;
      keeps_ = Keeps::Moves;
      view_ = View::Select;
      requestUpdate();
    } else if (ok) {  // go on, then close
      if (panelPage_ + 1 >= panelPages_) {
        close();
        return;
      }
      ++panelPage_;
      ready_ = false;
      keeps_ = Keeps::All;
      requestUpdate();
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
      if (page_ != startPage_) {
        page_ = startPage_;
        RenderLock lock;
        readWords();
      }
      selected_ = std::min(startWord_, count() - 1);
      underValid_ = false;
      requestUpdate();
      return;
    }
    close();
    return;
  }
  if (change) {
    switchKind();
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
    if (direction > 0 ? panelPage_ + 1 < panelPages_ : panelPage_ > 0) {
      panelPage_ += direction;
    } else if (kind_ == Kind::Notes) {
      nextNote(direction);
    }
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
  // After "the next note", its pages are not known yet: the other moves are for a screen not yet shown.
  for (size_t i = 0; i < moveCount_ && !openLink_ && view_ != View::Message; ++i) move(moves_[i]);
  LOG_DBG("XO", "[PANEL] %u moves: item %u to %u", static_cast<unsigned>(moveCount_), static_cast<unsigned>(before),
          static_cast<unsigned>(selected_));
  moveCount_ = 0;
  return selected_ != before || page_ != pageBefore || panelPage_ != panelBefore;
}

// All waiting moves, then one drawing.
void XoPanelActivity::makeMoves() {
  if (!applyMoves() || view_ == View::Message) return;
  keeps_ = openLink_ ? Keeps::Nothing : Keeps::All;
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

int XoPanelActivity::bottomOfPage() const {
  return renderer.getScreenHeight() - (hintsFit() ? UITheme::getInstance().getMetrics().buttonHintsHeight : 0);
}

int XoPanelActivity::stripHeight() const { return renderer.getLineHeight(UI_10_FONT_ID) + 14; }

bool XoPanelActivity::placeStrip() {
  const Box b = boxOf(selected_);
  const bool before = stripAtTop_;
  if (stripAtTop_ ? b.y < stripHeight() : b.y + b.height > bottomOfPage() - stripHeight()) stripAtTop_ = !stripAtTop_;
  return stripAtTop_ != before;
}

void XoPanelActivity::drawStrip() {
  constexpr int kLine = 2, kPad = 16;
  const int width = renderer.getScreenWidth(), height = stripHeight();
  const int top = stripAtTop_ ? 0 : bottomOfPage() - height;
  renderer.fillRect(0, top, width, height, false);
  renderer.fillRect(0, stripAtTop_ ? height - kLine : top, width, kLine, true);
  const int textY = top + (stripAtTop_ ? 0 : kLine) + (height - kLine - renderer.getLineHeight(UI_10_FONT_ID)) / 2;
  int x = 0;
  for (const Kind kind : {Kind::Words, Kind::Notes, Kind::Clip}) {
    char label[48];
    if (kind == Kind::Notes) {
      snprintf(label, sizeof(label), "%s %u", tr(STR_SELECT_NOTES), static_cast<unsigned>(links_.size()));
    } else {
      snprintf(label, sizeof(label), "%s", kind == Kind::Words ? tr(STR_SELECT_WORDS) : tr(STR_CLIP));
    }
    const int w = renderer.getTextWidth(UI_10_FONT_ID, label, EpdFontFamily::BOLD) + 2 * kPad;
    if (kind == kind_) renderer.fillRect(x, top, w, height, true);
    renderer.drawText(UI_10_FONT_ID, x + kPad, textY, label, kind != kind_, EpdFontFamily::BOLD);
    x += w;
  }
  char hint[64] = "";
  if (kind_ == Kind::Clip) {
    snprintf(hint, sizeof(hint), "%s", started_ ? tr(STR_CLIP_TO) : tr(STR_CLIP_FROM));
  } else if (SETTINGS.holdActions != 0) {
    // The number of the button that is Confirm: the reader can exchange them.
    const auto at = mappedInput.mapLabels("", "x", "", "");
    const int number = at.btn1[0] != 0 ? 1 : at.btn2[0] != 0 ? 2 : at.btn3[0] != 0 ? 3 : 4;
    snprintf(hint, sizeof(hint), tr(STR_HOLD_SWITCHES), number);
  }
  const int hintWidth = renderer.getTextWidth(SMALL_FONT_ID, hint);
  if (hint[0] != 0 && x + hintWidth + 2 * kPad <= width) {
    const int y = textY + renderer.getFontAscenderSize(UI_10_FONT_ID) - renderer.getFontAscenderSize(SMALL_FONT_ID);
    renderer.drawText(SMALL_FONT_ID, width - hintWidth - kPad, y, hint);
  }
}

void XoPanelActivity::drawHints() {
  if (!hintsFit()) return;
  if (view_ == View::Panel) {
    const bool notes = kind_ == Kind::Notes && links_.size() > 1, more = panelPages_ > 1;
    const char* ok = panelPage_ + 1 < panelPages_ ? tr(STR_NOTE_NEXT_PART) : tr(STR_CLOSE_NOTE);
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), ok, notes || more ? tr(STR_PREVIOUS) : "",
                                              notes || more ? tr(STR_NEXT) : "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    return;
  }
  const char* ok = kind_ != Kind::Clip ? tr(STR_OPEN) : started_ ? tr(STR_CLIP_SAVE) : tr(STR_CLIP_START);
  // On a Hebrew page the next word is on the left: "Right" would be wrong.
  const XoReaderBook* book = XoReaderBook::current();
  const bool byName = kind_ == Kind::Notes || (book != nullptr && book->drawnToLeft());
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), ok, byName ? tr(STR_PREVIOUS) : tr(STR_DIR_LEFT),
                                            byName ? tr(STR_NEXT) : tr(STR_DIR_RIGHT));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void XoPanelActivity::renderSelect() {
  if (placeStrip()) underValid_ = false;
  if (underValid_) {
    renderer.writeFramebufferRegion(underBox_.x, underBox_.y, underBox_.width, underBox_.height, under_.get());
    drawMark();
  } else {
    if (XoReaderBook* book = XoReaderBook::current()) {
      const int strip = stripHeight(), bottom = bottomOfPage();
      book->showLinesBetween(static_cast<int16_t>(stripAtTop_ ? strip : 0),
                             static_cast<int16_t>(stripAtTop_ ? bottom : bottom - strip));
    }
    drawPage();
    drawMark();
    drawStrip();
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
  int rounds = 0;
  while (openLink_ || openText_) {
    const bool link = openLink_;
    panelPage_ = 0;
    panelPages_ = 0;
    book->placePanel(boxOf(selected_), bottomOfPage());
    if (openLink_) {
      openLink_ = false;
      const auto& l = links_[selected_];
      const std::string& file = l.file;
      // A place in the book, or a note that cannot be read alone: go there. With
      // Next, only select it.
      const auto noNote = [this] {
        if (!byMove_) {
          jump_ = true;
          return;
        }
        view_ = View::Select;
        underValid_ = false;
        renderSelect();
      };
      if (l.id.empty()) {
        noNote();
        return;
      }
      // One pass over a note file, the first time one of its notes opens.
      if (!book->noteFileReady(file)) GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
      const auto result = book->openNote(renderer, chapter_, file, l.id);
      if (result == xo::Reader::NoteResult::Opened) {
        panelPages_ = book->reader().panelPages();
        const uint32_t id = idOf(selected_);
        remember_ = remember_ || memory_.lastNote != id;
        memory_.lastNote = id;
      } else {
        noNote();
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
  char count[32] = "";
  if (kind_ == Kind::Notes && links_.size() > 1) {
    snprintf(count, sizeof(count), tr(STR_N_OF_M), static_cast<unsigned>(selected_ + 1),
             static_cast<unsigned>(links_.size()));
  }
  if (!book->drawPanel(renderer, chapter_, page_, panelPage_, count)) {
    cancel_ = true;
    return;
  }
  if (book->lettersMissing() && kind_ == Kind::Notes && !again_) {  // as the reader does it for a page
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
