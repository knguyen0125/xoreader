#if XO_ENGINE
#include "XoEditDetailsActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>

#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "activities/util/IntervalSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"

namespace fui = freeink::ui;
using xolib::DetailsText;

XoEditDetailsActivity::XoEditDetailsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string path, const xolib::BookEntry& entry,
                                             const xolib::ListSettings& settings)
    : UiListActivity("XoEditDetails", renderer, mappedInput),
      path_(std::move(path)),
      size_(entry.size),
      settings_(settings),
      inBook_(xolib::textOf(entry.inBook)),
      before_(xolib::textOf(entry.shown)),
      now_(before_) {}

void XoEditDetailsActivity::onEnter() { UiListActivity::onEnter(); }

const char* XoEditDetailsActivity::headerTitle() const { return failed_ ? tr(STR_DETAILS_FAILED) : tr(STR_EDIT_DETAILS); }

void XoEditDetailsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight + metrics.verticalSpacing), 0});
  const std::string* texts[] = {&now_.title, &now_.author, &now_.series, &now_.number};
  const StrId names[] = {StrId::STR_DETAILS_TITLE, StrId::STR_DETAILS_AUTHOR, StrId::STR_DETAILS_SERIES, StrId::STR_DETAILS_NUMBER};
  fui::ListItem items[kRows];
  for (int i = 0; i < 4; ++i) {
    shown_[i] = texts[i]->empty() ? std::string(tr(STR_DETAILS_NONE)) : *texts[i];
    items[i].label = I18N.get(names[i]);
    items[i].subtitle = shown_[i].c_str();
    items[i].actionValue = static_cast<int16_t>(i);
  }
  items[4].label = tr(STR_DETAILS_RESET);
  items[4].actionValue = 4;
  fui::ListProps props;
  props.items = items;
  props.count = kRows;
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  syncListViewport(screen, props);
  screen.list(props);
}

void XoEditDetailsActivity::set(std::string DetailsText::*field, const std::string& text) {
  RenderLock lock(*this);
  now_.*field = xolib::tidyText(text);
  if (now_.title.empty()) now_.title = inBook_.title;  // a book needs a title
  if (now_.series.empty()) now_.number.clear();
  now_.number = xolib::seriesNumberText(xolib::seriesNumber(now_.number));
  requestUpdate();
}

void XoEditDetailsActivity::type(const StrId title, std::string DetailsText::*field) {
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, I18N.get(title), now_.*field, xolib::kMaxText, InputType::Text);
  if (!keyboard) return;
  startActivityForResult(std::move(keyboard), [this, field](const ActivityResult& result) {
    if (!result.isCancelled) set(field, std::get<KeyboardResult>(result.data).text);
    requestUpdate();
  });
}

void XoEditDetailsActivity::pick(const xolib::List list, const StrId title, std::string DetailsText::*field) {
  auto names = makeUniqueNoThrow<XoPickNameActivity>(renderer, mappedInput, title, list, settings_, now_.*field);
  if (!names) return;
  startActivityForResult(std::move(names), [this, field](const ActivityResult& result) {
    if (!result.isCancelled) set(field, std::get<KeyboardResult>(result.data).text);
    requestUpdate();
  });
}

void XoEditDetailsActivity::pickNumber() {
  const int32_t number = xolib::seriesNumber(now_.number);
  // 7.1 and numbers below 0 are rare: the keyboard has them.
  if (number != xolib::kNoNumber && (number % 100 != 0 || number < 0)) return type(StrId::STR_DETAILS_NUMBER, &DetailsText::number);
  auto steps = makeUniqueNoThrow<IntervalSelectionActivity>(renderer, mappedInput, "SeriesNumber", StrId::STR_DETAILS_NUMBER,
                                                            number == xolib::kNoNumber ? 1 : std::min<int>(number / 100, 999), 0, 999, 1, 10);
  if (!steps) return;
  startActivityForResult(std::move(steps), [this](const ActivityResult& result) {
    if (!result.isCancelled) set(&DetailsText::number, std::to_string(std::get<IntervalResult>(result.data).value));
    requestUpdate();
  });
}

void XoEditDetailsActivity::activateIndex(const int row) {
  app.clearTapFlash();
  switch (row) {
    case 0: return type(StrId::STR_DETAILS_TITLE, &DetailsText::title);
    case 1: return pick(xolib::List::Authors, StrId::STR_DETAILS_AUTHOR, &DetailsText::author);
    case 2: return pick(xolib::List::Series, StrId::STR_DETAILS_SERIES, &DetailsText::series);
    case 3:
      if (!now_.series.empty()) pickNumber();
      return;
    case 4: {
      RenderLock lock(*this);
      now_ = inBook_;
      requestUpdate();
      return;
    }
    default: return;
  }
}

void XoEditDetailsActivity::onBackButton() {
  ActivityResult result;
  result.isCancelled = now_ == before_;
  if (!result.isCancelled) {
    if (!xolib::Corrections::save(path_, size_, inBook_, now_) && !failed_) {
      LOG_ERR("LIB", "the details of %s cannot be saved", path_.c_str());
      RenderLock lock(*this);
      failed_ = true;  // the title says so; a second Back leaves
      requestUpdate();
      return;
    }
    // The home screen has its own copy of the title.
    for (const auto& book : RECENT_BOOKS.getBooks()) {
      if (book.path != path_) continue;
      RECENT_BOOKS.updateBook(path_, now_.title, xolib::shownAuthors(now_.author), std::string(book.coverBmpPath));
      break;
    }
  }
  setResult(std::move(result));
  finish();
}

// --- the names of the Library ---------------------------------------------------

XoPickNameActivity::XoPickNameActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const StrId title, const xolib::List list,
                                       const xolib::ListSettings& settings, std::string present)
    : UiListActivity("XoPickName", renderer, mappedInput), title_(title), list_(list), settings_(settings), present_(std::move(present)) {}

void XoPickNameActivity::onEnter() {
  RenderLock lock(*this);
  first_ = {First::New};
  if (!present_.empty()) first_.push_back(First::Change);
  if (list_ == xolib::List::Series && !present_.empty()) first_.push_back(First::None);
  if (books_.open() && lists_.open(settings_, books_.stamp())) {
    names_ = lists_.groupCount(list_);
    xolib::Lists::Group last;  // the books without an author are no name
    if (names_ > 0 && lists_.group(list_, static_cast<uint16_t>(names_ - 1), last) && last.letter == xolib::kNoAuthor) --names_;
  }
  UiListActivity::onEnter();
}

void XoPickNameActivity::onExit() {
  lists_.close();
  books_.close();
  Activity::onExit();
}

const char* XoPickNameActivity::headerTitle() const { return I18N.get(title_); }

void XoPickNameActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight + metrics.verticalSpacing), 0});
  const int count = listCount();
  fui::ListProps props;
  props.count = static_cast<uint16_t>(count);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  syncListViewport(screen, props);
  const size_t cap = static_cast<size_t>(std::max(1, activeNav().visibleRows)) + 1;
  if (labels_.size() < cap) labels_.resize(cap);
  items_.clear();
  items_.reserve(cap);
  for (int row = props.topIndex; row < count && items_.size() < cap; ++row) {
    std::string& label = labels_[items_.size()];
    fui::ListItem item;
    if (row < static_cast<int>(first_.size())) {
      const First f = first_[static_cast<size_t>(row)];
      label = f == First::New ? tr(STR_DETAILS_NEW_NAME) : f == First::Change ? tr(STR_DETAILS_CHANGE_NAME) : tr(STR_DETAILS_NONE);
      item.bold = true;
    } else {
      xolib::Lists::Group g;
      label = lists_.group(list_, static_cast<uint16_t>(row - static_cast<int>(first_.size())), g) ? g.name : "";
    }
    item.label = label.c_str();
    item.actionValue = static_cast<int16_t>(row);
    items_.push_back(item);
  }
  props.items = items_.data();
  props.itemsWindowFirst = static_cast<uint16_t>(props.topIndex);
  props.itemsWindowCount = static_cast<uint16_t>(items_.size());
  screen.list(props);
}

void XoPickNameActivity::done(const std::string& text) {
  setResult(KeyboardResult{text});
  finish();
}

void XoPickNameActivity::onBackButton() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

void XoPickNameActivity::type(const std::string& text) {
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, I18N.get(title_), text, xolib::kMaxText, InputType::Text);
  if (!keyboard) return;
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    if (!result.isCancelled) return done(std::get<KeyboardResult>(result.data).text);
    requestUpdate();
  });
}

void XoPickNameActivity::activateIndex(const int row) {
  app.clearTapFlash();
  if (row < 0 || row >= listCount()) return;
  if (row < static_cast<int>(first_.size())) {
    switch (first_[static_cast<size_t>(row)]) {
      case First::New: return type("");
      case First::Change: return type(present_);
      case First::None: return done("");
    }
  }
  // Not the name in the list: that one can be "Durand, Alexandre". The book has the real one.
  std::string name;
  {
    RenderLock lock(*this);
    xolib::Lists::Group g;
    xolib::BookEntry entry;
    if (!lists_.group(list_, static_cast<uint16_t>(row - static_cast<int>(first_.size())), g)) return;
    for (uint16_t r = 0; r < g.count && name.empty(); ++r) {
      if (!books_.read(lists_.rowBook(list_, static_cast<uint16_t>(g.first + r)), entry)) continue;
      const xolib::BookDetails& d = entry.shown;
      if (list_ == xolib::List::Series) {
        if (xolib::articleName(d.series, d.language, static_cast<xolib::ArticleSort>(settings_.seriesSort)) == g.name) name = d.series;
      } else {
        for (const auto& p : d.authors) {
          if (xolib::authorName(p.name, p.sortName, d.language, static_cast<xolib::AuthorSort>(settings_.authorSort)) == g.name) name = p.name;
        }
      }
    }
    if (name.empty()) name = g.name;
  }
  done(name);
}
#endif
