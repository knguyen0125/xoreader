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
      words_ = book->pageWords(renderer, chapter_, page_);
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
    x = word.x - 2, y = word.baselineY - word.sizePx * 7 / 8, w = word.width + 4, h = word.sizePx * 7 / 8 + word.sizePx / 3;
  }
  // Inside the screen.
  const int right = std::min(x + w, renderer.getScreenWidth()), end = std::min(y + h, renderer.getScreenHeight());
  x = std::max(x, 0);
  y = std::max(y, 0);
  return {static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<int16_t>(right - x), static_cast<int16_t>(end - y)};
}

// The nearest item on the next line in `direction`.
void XoPanelActivity::moveLine(const int direction) {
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
    view_ = View::Panel;
    requestUpdate();
  } else {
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
  if (view_ == View::Message) {
    if (messageShown_ && millis() - messageTime_ >= kMessageMs) {
      if (mode_ == Mode::Notes && links_.size() == 1) {
        close();
        return;
      }
      view_ = View::Select;
      requestUpdate();
    }
    return;
  }
  // A press during a drawing is dropped: it is for a screen not yet shown.
  using Button = MappedInputManager::Button;
  const bool back = mappedInput.wasReleased(Button::Back);
  const bool ok = mappedInput.wasReleased(Button::Confirm) || mappedInput.wasPowerSingleClick();
  const bool left = mappedInput.wasPressed(Button::Left);
  const bool right = mappedInput.wasPressed(Button::Right);
  const bool up = mappedInput.wasPressed(Button::Up);
  const bool down = mappedInput.wasPressed(Button::Down);
  if (!ready_ || !(back || ok || left || right || up || down)) return;

  if (view_ == View::Panel) {
    if (back) {
      if (count() == 1) {
        close();
        return;
      }
      ready_ = false;
      view_ = View::Select;
      requestUpdate();
    } else if (ok) {
      if (mode_ == Mode::Notes) jump_ = true;
    } else {
      const bool next = right || down;
      if (next ? panelPage_ + 1 < panelPages_ : panelPage_ > 0) {
        ready_ = false;
        panelPage_ += next ? 1 : -1;
        requestUpdate();
      }
    }
    return;
  }

  if (back) {
    close();
    return;
  }
  if (ok) {
    ready_ = false;
    confirm();
    return;
  }
  const size_t before = selected_;
  if (right && selected_ + 1 < count()) ++selected_;
  if (left && selected_ > 0) --selected_;
  if (up) moveLine(-1);
  if (down) moveLine(1);
  if (selected_ != before) {
    ready_ = false;
    requestUpdate();
  }
}

bool XoPanelActivity::drawPage() {
  XoReaderBook* book = XoReaderBook::current();
  underValid_ = false;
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

void XoPanelActivity::drawHints() {
  if (view_ == View::Panel) {
    const bool more = panelPages_ > 1;
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), mode_ == Mode::Notes ? tr(STR_OPEN) : "",
                                              more ? tr(STR_DIR_LEFT) : "", more ? tr(STR_DIR_RIGHT) : "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    return;
  }
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_OPEN), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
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
  const int bottom = renderer.getScreenHeight() - UITheme::getInstance().getMetrics().buttonHintsHeight;
  if (openLink_ || openText_) {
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
      std::string().swap(definition_);
      if (panelPages_ == 0) {
        drawPage();
        GUI.drawPopup(renderer, tr(STR_DICT_ERROR));
        message_ = StrId::STR_DICT_ERROR;
        messageShown_ = true;
        messageTime_ = millis();
        view_ = View::Message;
        return;
      }
    }
  }
  underValid_ = false;
  if (!book->drawPanel(renderer, chapter_, page_, panelPage_)) {
    cancel_ = true;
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
      GUI.drawPopup(renderer, I18N.get(message_));
      underValid_ = false;  // the popup is on the page
      messageTime_ = millis();
      messageShown_ = message_ != StrId::STR_DICT_INDEXING;
      break;
  }
  ready_ = true;
}

#endif  // XO_ENGINE
