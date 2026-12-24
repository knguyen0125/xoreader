#if XO_ENGINE

#include "XoTextSettingsActivity.h"

#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "ReaderFontSizes.h"
#include "ReaderLineSpacing.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "activities/reader/EpubReaderActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace fui = freeink::ui;

namespace {
constexpr StrId kTabs[] = {StrId::STR_FONT, StrId::STR_SIZE, StrId::STR_LAYOUT, StrId::STR_STYLE};
constexpr StrId kWordSpacing[] = {StrId::STR_SPACING_50_PERCENT,  StrId::STR_SPACING_75_PERCENT,
                                  StrId::STR_SPACING_100_PERCENT, StrId::STR_SPACING_125_PERCENT,
                                  StrId::STR_SPACING_150_PERCENT, StrId::STR_SPACING_175_PERCENT,
                                  StrId::STR_SPACING_200_PERCENT};
// "-2%", "0%", "+2%": the space between letters, in % of the text size.
std::string trackingName(const int pct) {
  return (pct > 0 ? "+" : "") + std::to_string(pct) + "%";
}
// The engine aligns body text in these ways.
constexpr StrId kAlignment[] = {StrId::STR_JUSTIFY, StrId::STR_ALIGN_LEFT, StrId::STR_BOOK_S_STYLE};
constexpr uint8_t kAlignmentValue[] = {CrossPointSettings::JUSTIFIED, CrossPointSettings::LEFT_ALIGN,
                                       CrossPointSettings::BOOK_STYLE};

// Text sizes. A family has smaller and larger files too: for notes, small
// caps, headings and drop caps.
constexpr uint8_t kMinSize = 8, kMaxSize = 24;

constexpr const char* kSampleBook = "/xo/book.epub";

// Shows each setting of the Style tab: a drop cap, small caps, old-style
// numbers, and the ligatures fi, ff and ffi.
constexpr const char* kSample =
    "<p class=\"first\"><span>Once more</span> the first officer filed his report of 1876. He sat back, "
    "satisfied, and the lamp burned low.</p>"
    "<p>Rain fell on the roof. “A difficult affair,” she said, “and <i>quite</i> unfinished.”</p>"
    "<p>Nobody answered her for 25 minutes.</p>";
constexpr const char* kSampleCss =
    "p{margin:0;text-indent:1em;font-variant-numeric:oldstyle-nums}"
    ".first{text-indent:0}"
    ".first::first-letter{float:left;font-size:2.4em}"
    ".first span{font-variant:small-caps}";

uint8_t alignmentIndex() {
  const auto* at = std::find(std::begin(kAlignmentValue), std::end(kAlignmentValue), SETTINGS.paragraphAlignment);
  return static_cast<uint8_t>((at != std::end(kAlignmentValue) ? at : std::end(kAlignmentValue) - 1) - kAlignmentValue);
}
}  // namespace

const std::vector<XoTextSettingsActivity::Row>& XoTextSettingsActivity::rowsOf(const Tab tab) {
  static const std::vector<Row> layout = {Row::LineSpacing,   Row::ParagraphSpacing, Row::Indent,
                                          Row::Alignment,     Row::Hyphenation,      Row::WordSpacing,
                                          Row::LetterSpacing, Row::ScreenMargin};
  static const std::vector<Row> style = {Row::DropCaps,     Row::SmallCaps, Row::OldstyleNumbers, Row::Ligatures,
                                         Row::FocusReading, Row::BookStyle, Row::SmoothText};
  return tab == Tab::Layout ? layout : style;
}

StrId XoTextSettingsActivity::nameOf(const Row row) {
  switch (row) {
    case Row::LineSpacing:
      return StrId::STR_LINE_SPACING;
    case Row::ParagraphSpacing:
      return StrId::STR_EXTRA_SPACING;
    case Row::Indent:
      return StrId::STR_PARAGRAPH_INDENTATION;
    case Row::Alignment:
      return StrId::STR_ALIGNMENT;
    case Row::Hyphenation:
      return StrId::STR_HYPHENATION;
    case Row::WordSpacing:
      return StrId::STR_WORD_SPACING;
    case Row::LetterSpacing:
      return StrId::STR_CHARACTER_SPACING;
    case Row::ScreenMargin:
      return StrId::STR_SCREEN_MARGIN;
    case Row::DropCaps:
      return StrId::STR_DROP_CAPS;
    case Row::SmallCaps:
      return StrId::STR_SMALL_CAPS;
    case Row::OldstyleNumbers:
      return StrId::STR_OLDSTYLE_NUMBERS;
    case Row::Ligatures:
      return StrId::STR_LIGATURES;
    case Row::FocusReading:
      return StrId::STR_FOCUS_READING;
    case Row::BookStyle:
      return StrId::STR_EMBEDDED_STYLE;
    case Row::SmoothText:
      break;
  }
  return StrId::STR_TEXT_AA_NO_PREVIEW;
}

uint8_t CrossPointSettings::* XoTextSettingsActivity::toggleOf(const Row row) {
  switch (row) {
    case Row::ParagraphSpacing:
      return &CrossPointSettings::extraParagraphSpacing;
    case Row::Hyphenation:
      return &CrossPointSettings::hyphenationEnabled;
    case Row::DropCaps:
      return &CrossPointSettings::dropCaps;
    case Row::SmallCaps:
      return &CrossPointSettings::smallCaps;
    case Row::OldstyleNumbers:
      return &CrossPointSettings::oldstyleFigures;
    case Row::Ligatures:
      return &CrossPointSettings::ligatures;
    case Row::FocusReading:
      return &CrossPointSettings::focusReadingEnabled;
    case Row::BookStyle:
      return &CrossPointSettings::embeddedStyle;
    case Row::SmoothText:
      return &CrossPointSettings::smoothText;
    default:
      return nullptr;
  }
}

void XoTextSettingsActivity::onEnter() {
  UiTabListActivity::onEnter();
  metrics_ = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  sampleTop_ = safe.y + metrics_.topPadding + metrics_.headerHeight + metrics_.verticalSpacing;
  // The Layout tab has the most rows: they fit below the sample.
  sampleHeight_ = (safe.y + safe.height - sampleTop_) * 38 / 100;

  if (const XoReaderBook* book = XoReaderBook::current()) {
    overReader_ = true;
    samplePath_ = book->path();
  } else if (Storage.exists(kSampleBook)) {
    samplePath_ = kSampleBook;
  } else {
    for (const RecentBook& recent : RECENT_BOOKS.getBooks()) {
      if (!FsHelpers::hasEpubExtension(recent.path) || RecentBooksStore::isMissing(recent)) continue;
      samplePath_ = recent.path;
      break;
    }
  }

  readFamilies();
  readSizes();
  for (auto& n : tabNavs) n.selected = 1;
  tabNavs[0].selected = selectedFamily() + 1;
  tabNavs[static_cast<int>(tab_)].selected = 0;  // the tab bar
  rebuildRows();
}

void XoTextSettingsActivity::onExit() {
  UiTabListActivity::onExit();
  if (!overReader_) XoReaderBook::close();
}

void XoTextSettingsActivity::readFamilies() {
  families_.assign(1, "");  // the font of the firmware
  for (const auto& family : sdFontSystem.registry().getFamilies()) {
    if (!family.vector) families_.push_back(family.name);
  }
}

int XoTextSettingsActivity::selectedFamily() const {
  const auto family = std::find(families_.begin(), families_.end(), SETTINGS.sdFontFamilyName);
  return family != families_.end() ? static_cast<int>(family - families_.begin()) : 0;
}

void XoTextSettingsActivity::readSizes() {
  sizes_.clear();
  for (const uint8_t pt : readerFontPointSizes(&sdFontSystem.registry(), SETTINGS.sdFontFamilyName)) {
    if (pt >= kMinSize && pt <= kMaxSize) sizes_.push_back(pt);
  }
  const auto size = std::find(sizes_.begin(), sizes_.end(), SETTINGS.fontPointSize);
  tabNavs[static_cast<int>(Tab::Size)].selected =
      size != sizes_.end() ? static_cast<int>(size - sizes_.begin()) + 1 : 1;
}

int XoTextSettingsActivity::listCount() const {
  switch (tab_) {
    case Tab::Font:
      return static_cast<int>(families_.size());
    case Tab::Size:
      return static_cast<int>(sizes_.size());
    default:
      return static_cast<int>(rowsOf(tab_).size());
  }
}

const char* XoTextSettingsActivity::tabLabel(const int index) const { return I18N.get(kTabs[index]); }

void XoTextSettingsActivity::rebuildRows() {
  const int count = listCount();
  labels_.assign(count, std::string());
  values_.assign(count, std::string());
  items_.assign(count, fui::ListItem{});
  for (int i = 0; i < count; ++i) {
    if (tab_ == Tab::Font) {
      labels_[i] = families_[i].empty() ? tr(STR_NOTO_SANS) : families_[i];
    } else if (tab_ == Tab::Size) {
      labels_[i] = std::to_string(sizes_[i]) + " pt";
    } else {
      labels_[i] = I18N.get(nameOf(rowsOf(tab_)[i]));
    }
    items_[i].label = labels_[i].c_str();
    items_[i].actionValue = static_cast<int16_t>(i);
  }
}

std::string XoTextSettingsActivity::valueOf(const Row row) const {
  switch (row) {
    case Row::LineSpacing: {
      const uint8_t v = SETTINGS.lineSpacing;
      return I18N.get(LINE_SPACING_IDS[v < std::size(LINE_SPACING_IDS) ? v : CrossPointSettings::LINE_SPACING_120]);
    }
    case Row::Indent:
      if (SETTINGS.paragraphIndentSpaces == 0) return tr(STR_STATE_OFF);
      if (SETTINGS.paragraphIndentSpaces >= CrossPointSettings::PARAGRAPH_INDENT_BOOK) return tr(STR_BOOK_S_STYLE);
      return std::to_string(SETTINGS.paragraphIndentSpaces);
    case Row::Alignment:
      return I18N.get(kAlignment[alignmentIndex()]);
    case Row::WordSpacing:
      return std::to_string(SETTINGS.wordSpacing) + "%";
    case Row::LetterSpacing:
      return trackingName(SETTINGS.getTrackingPct());
    case Row::ScreenMargin:
      return std::to_string(SETTINGS.screenMargin);
    default:
      return "";
  }
}

void XoTextSettingsActivity::buildScreen(UiScreen& screen) {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(sampleTop_ + sampleHeight_),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height)), static_cast<int16_t>(safe.x)});
  buildTabBar(screen);

  for (size_t i = 0; i < items_.size(); ++i) {
    if (tab_ == Tab::Font) {
      values_[i] = static_cast<int>(i) == selectedFamily() ? tr(STR_SELECTED) : "";
    } else if (tab_ == Tab::Size) {
      values_[i] = sizes_[i] == SETTINGS.fontPointSize ? tr(STR_SELECTED) : "";
    } else {
      const Row row = rowsOf(tab_)[i];
      if (const auto setting = toggleOf(row)) {
        GUI.setCheckboxRow(items_[i], SETTINGS.*setting != 0);
        continue;
      }
      values_[i] = valueOf(row);
    }
    items_[i].value = values_[i].empty() ? nullptr : values_[i].c_str();
  }

  fui::ListProps props;
  props.items = items_.data();
  props.count = static_cast<uint16_t>(items_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  props.valueInset = 8;
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 2;
  syncTabListViewport(screen, props);
  screen.list(props);
}

void XoTextSettingsActivity::setTab(const Tab tab, const bool onTabBar) {
  tab_ = tab;
  rebuildRows();
  auto& n = activeNav();
  if (onTabBar) n.selected = 0;
  n.followOnBuild = true;
  requestUpdate();
}

void XoTextSettingsActivity::stepTab(const int direction) {
  setTab(static_cast<Tab>((static_cast<int>(tab_) + direction + tabCount()) % tabCount()), ringPos() == 0);
}

void XoTextSettingsActivity::onTabAction(const int index) {
  if (popup_.isActive()) return;
  if (activeTab() != index) setTab(static_cast<Tab>(index), true);
  app.clearTapFlash();
}

bool XoTextSettingsActivity::handleCustomInput() {
  return popup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

bool XoTextSettingsActivity::handleButtons() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (ringPos() == 0) {
      stepTab(1);
    } else {
      activateIndex(ringPos() - 1);
    }
    return true;
  }
  return false;
}

// From the tab bar down into a list of fonts or sizes: to the selected one.
void XoTextSettingsActivity::navigateButtons() {
  const bool fromTabs = ringPos() == 0;
  UiTabListActivity::navigateButtons();
  if (!fromTabs || ringPos() != 1 || (tab_ != Tab::Font && tab_ != Tab::Size)) return;
  for (int i = 0; i < listCount(); ++i) {
    if (tab_ == Tab::Font ? i == selectedFamily() : sizes_[i] == SETTINGS.fontPointSize) {
      moveRingTo(i + 1);
      return;
    }
  }
}

void XoTextSettingsActivity::changed() {
  SETTINGS.saveToFile();
  sampleStale_ = true;
  requestUpdate();
}

void XoTextSettingsActivity::activateIndex(const int index) {
  if (popup_.isActive() || index < 0 || index >= listCount()) return;
  app.clearTapFlash();
  if (tab_ == Tab::Font) {
    if (families_[index] == SETTINGS.sdFontFamilyName || families_[index].size() >= sizeof(SETTINGS.sdFontFamilyName))
      return;
    {
      RenderLock lock;
      strcpy(SETTINGS.sdFontFamilyName, families_[index].c_str());
      sdFontSystem.ensureLoaded(renderer, /*retryUnavailable=*/false);  // a size that this family has
      readSizes();
    }
    changed();
  } else if (tab_ == Tab::Size) {
    if (sizes_[index] == SETTINGS.fontPointSize) return;
    SETTINGS.fontPointSize = sizes_[index];
    changed();
  } else {
    const Row row = rowsOf(tab_)[index];
    if (const auto setting = toggleOf(row)) {
      SETTINGS.*setting = SETTINGS.*setting != 0 ? 0 : 1;
      changed();
    } else {
      showValues(row);
      requestUpdate();
    }
  }
}

void XoTextSettingsActivity::showValues(const Row row) {
  std::vector<std::string> options;
  switch (row) {
    case Row::LineSpacing:
      for (const StrId id : LINE_SPACING_IDS) options.push_back(I18N.get(id));
      popup_.show(nameOf(row), std::move(options), SETTINGS.lineSpacing, [this](const int i) {
        SETTINGS.lineSpacing = static_cast<uint8_t>(i);
        changed();
      });
      break;
    case Row::Indent:
      options.push_back(tr(STR_STATE_OFF));
      for (int n = 1; n < CrossPointSettings::PARAGRAPH_INDENT_BOOK; ++n) options.push_back(std::to_string(n));
      options.push_back(tr(STR_BOOK_S_STYLE));
      popup_.show(nameOf(row), std::move(options), SETTINGS.paragraphIndentSpaces, [this](const int i) {
        SETTINGS.paragraphIndentSpaces = static_cast<uint8_t>(i);
        changed();
      });
      break;
    case Row::Alignment:
      popup_.show(nameOf(row), kAlignment, static_cast<int>(std::size(kAlignment)), alignmentIndex(),
                  [this](const int i) {
                    SETTINGS.paragraphAlignment = kAlignmentValue[i];
                    changed();
                  });
      break;
    case Row::WordSpacing: {
      constexpr int kMin = CrossPointSettings::WORD_SPACING_MIN, kStep = CrossPointSettings::WORD_SPACING_STEP;
      popup_.show(
          nameOf(row), kWordSpacing, static_cast<int>(std::size(kWordSpacing)),
          std::clamp<int>((SETTINGS.wordSpacing - kMin) / kStep, 0, static_cast<int>(std::size(kWordSpacing)) - 1),
          [this](const int i) {
            SETTINGS.wordSpacing = static_cast<uint8_t>(kMin + i * kStep);
            changed();
          });
      break;
    }
    case Row::LetterSpacing: {
      constexpr int kLimit = CrossPointSettings::TRACKING_LIMIT;
      for (int pct = -kLimit; pct <= kLimit; ++pct) options.push_back(trackingName(pct));
      popup_.show(nameOf(row), std::move(options), SETTINGS.getTrackingPct() + kLimit, [this](const int i) {
        SETTINGS.tracking = static_cast<uint8_t>(CrossPointSettings::TRACKING_NONE - kLimit + i);
        changed();
      });
      break;
    }
    case Row::ScreenMargin: {
      constexpr int kMin = CrossPointSettings::SCREEN_MARGIN_MIN, kStep = CrossPointSettings::SCREEN_MARGIN_STEP;
      for (int m = kMin; m <= CrossPointSettings::SCREEN_MARGIN_MAX; m += kStep) options.push_back(std::to_string(m));
      popup_.show(nameOf(row), std::move(options), (SETTINGS.screenMargin - kMin) / kStep, [this](const int i) {
        SETTINGS.screenMargin = static_cast<uint8_t>(kMin + i * kStep);
        changed();
      });
      break;
    }
    default:
      break;
  }
}

XoReaderBook* XoTextSettingsActivity::sampleBook() {
  if (samplePath_.empty()) return nullptr;
  int top, right, bottom, left;
  EpubReaderActivity::pageMargins(renderer, false, &top, &right, &bottom, &left);
  const XoReaderBook::Layout wanted = EpubReaderActivity::layoutXo(top, right, bottom, left);
  // Only another font needs another book: the sample has its own settings.
  XoReaderBook* book = XoReaderBook::current();
  if (book != nullptr && book->path() == samplePath_ && book->layout().fontDir == wanted.fontDir) return book;
  return XoReaderBook::get(samplePath_, wanted, renderer);
}

void XoTextSettingsActivity::layoutSample() {
  sampleReady_ = false;
  XoReaderBook* book = sampleBook();
  if (book == nullptr) return;
  int top, right, bottom, left;
  EpubReaderActivity::pageMargins(renderer, false, &top, &right, &bottom, &left);
  // In landscape the button hints are at a side: the sample stays clear of them.
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int side = std::max(safe.x, renderer.getScreenWidth() - safe.x - safe.width);
  if (side > 0) left = std::max(left, side + 8);
  sampleReady_ = book->layoutSample(renderer, EpubReaderActivity::layoutXo(top, right, bottom, left), kSample,
                                    kSampleCss, static_cast<int16_t>(sampleHeight_ - metrics_.verticalSpacing));
}

void XoTextSettingsActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;  // over the screen as it is
  // The layout uses the frame buffer as memory: before anything is drawn.
  if (sampleStale_.exchange(false)) layoutSample();
  UiListActivity::render(std::move(lock));
}

void XoTextSettingsActivity::drawChrome() {
  GUI.drawHeader(renderer, UITheme::getInstance().getHeaderRect(renderer, true, false), tr(STR_TEXT_SETTINGS));
  XoReaderBook* book = XoReaderBook::current();
  if (sampleReady_ && book != nullptr) book->drawSample(renderer, static_cast<int16_t>(sampleTop_));
}

void XoTextSettingsActivity::drawFooter() {
  const char* confirm = tr(STR_SELECT);
  if (ringPos() == 0) {
    confirm = I18N.get(kTabs[(activeTab() + 1) % tabCount()]);
  } else if (tab_ == Tab::Layout || tab_ == Tab::Style) {
    const auto& rows = rowsOf(tab_);
    const size_t row = static_cast<size_t>(ringPos() - 1);
    if (row < rows.size() && toggleOf(rows[row]) != nullptr) confirm = tr(STR_TOGGLE);
  }
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), confirm, tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

#endif  // XO_ENGINE
