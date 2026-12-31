#if XO_ENGINE

#include "XoTextSettingsActivity.h"

#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <text/LetterKinds.h>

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
#include "activities/reader/XoTtfFont.h"
#include "activities/reader/EpubReaderActivity.h"
#include "activities/reader/XoFontWeights.h"
#include "activities/reader/XoScriptFonts.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace fui = freeink::ui;
namespace letterKinds = freeink::book::letterKinds;

namespace {
constexpr StrId kTabs[] = {StrId::STR_FONT, StrId::STR_LAYOUT, StrId::STR_STYLE};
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

// The names of scripts are the same in most languages.
constexpr const char* kScriptNames[] = {"Devanagari", "Bengali", "Gurmukhi", "Gujarati", "Odia",    "Tamil",  "Telugu",  "Kannada",  "Malayalam", "Sinhala",
                                        "Thai",       "Lao",     "Khmer",    "Myanmar",  "Hebrew",  "Arabic", "Chinese", "Japanese", "Korean"};

// A text of one line, when no book is open: the engine needs a book for the sample.
constexpr const char* kSampleBook = "/.crosspoint/xo/sample.txt";

// Shows each setting of the Style tab: a drop cap, small caps, old-style
// numbers, and the ligatures fi, ff and ffi.
constexpr const char* kSample =
    "<p class=\"first\"><span>Once more</span> the first officer filed his report of 1876. He sat back, "
    "satisfied, and the lamp burned low.</p>"
    "<p>Rain fell on the roof. “A difficult affair,” she said, “and <i>quite</i> unfinished.”</p>"
    "<p>Nobody answered her for 25 minutes.</p>";
constexpr const char* kSampleCss =
    "p{margin:0;text-indent:1em;font-variant-numeric:oldstyle-nums;orphans:1;widows:1}"  // no empty lines below
    ".first,.script{text-indent:0}"
    ".first::first-letter{float:left;font-size:2.4em}"
    ".first span{font-variant:small-caps}";

// The first words of the Universal Declaration of Human Rights, to see a font.
struct ScriptSample {
  const char *language, *text;
};
constexpr ScriptSample kScriptSamples[] = {
    {"hi", "सभी मनुष्यों को गौरव और अधिकारों के मामले में जन्मजात स्वतन्त्रता और समानता प्राप्त है।"},
    {"bn", "সমস্ত মানুষ স্বাধীনভাবে সমান মর্যাদা এবং অধিকার নিয়ে জন্মগ্রহণ করে।"},
    {"pa", "ਸਾਰਾ ਮਨੁੱਖੀ ਪਰਿਵਾਰ ਆਪਣੀ ਮਹਿਮਾ, ਸ਼ਾਨ ਅਤੇ ਹੱਕਾਂ ਦੇ ਪੱਖੋਂ ਜਨਮ ਤੋਂ ਹੀ ਆਜ਼ਾਦ ਹੈ।"},
    {"gu", "પ્રતિષ્ઠા અને અધિકારોની દૃષ્ટિએ સર્વ માનવો જન્મથી સ્વતંત્ર અને સમાન હોય છે."},
    {"or", "ସମସ୍ତ ମନୁଷ୍ୟ ଜନ୍ମକାଳରୁ ସ୍ୱାଧୀନ ଏବଂ ମର୍ଯ୍ୟାଦା ଓ ଅଧିକାରରେ ସମାନ ଅଟନ୍ତି।"},
    {"ta", "மனிதப் பிறிவியினர் சகலரும் சுதந்திரமாகவே பிறக்கின்றனர்."},
    {"te", "ప్రతిపత్తిస్వత్వముల విషయమున మానవులెల్లరును జన్మతః స్వతంత్రులును సమానులును నగుదురు."},
    {"kn", "ಎಲ್ಲಾ ಮಾನವರೂ ಸ್ವತಂತ್ರರಾಗಿಯೇ ಜನಿಸಿದ್ದಾರೆ. ಹಾಗೂ ಘನತೆ ಮತ್ತು ಹಕ್ಕುಗಳಲ್ಲಿ ಸಮಾನರಾಗಿದ್ದಾರೆ."},
    {"ml", "മനുഷ്യരെല്ലാവരും തുല്യാവകാശങ്ങളോടും അന്തസ്സോടും സ്വാതന്ത്ര്യത്തോടുംകൂടി ജനിച്ചിട്ടുള്ളവരാണ്."},
    {"si", "සියලු මනුෂ්‍යයෝ නිදහස්ව උපත ලබා ඇත. ගරුත්වයෙන් හා අයිතිවාසිකම්වලින් සමාන වෙති."},
    {"th", "มนุษย์ทั้งหลายเกิดมามีอิสระและเสมอภาคกันในเกียรติศักดิ์และสิทธิ"},
    {"lo", "ມະນຸດທຸກຄົນເກີດມາມີອິດສະລະ ແລະ ສະເໝີໜ້າກັນໃນທາງກຽດສັກສີ ແລະ ສິດທິ"},
    {"km", "មនុស្សទាំងអស់ កើតមកមានសេរីភាព និងសមភាព ក្នុងផ្នែកសេចក្ដីថ្លៃថ្នូរនិងសិទ្ធិ។"},
    {"my", "လူတိုင်းသည် တူညီ လွတ်လပ်သော ဂုဏ်သိက္ခာဖြင့် လည်းကောင်း၊ မွေးဖွားလာသူများ ဖြစ်သည်။"},
    {"he", "כל בני האדם נולדו בני חורין ושווים בערכם ובזכויותיהם."},
    {"ar", "يولد جميع الناس أحرارًا متساوين في الكرامة والحقوق."},
    {"zh-Hant", "人人生而自由，在尊嚴和權利上一律平等。他們賦有理性和良心。"},
    {"ja", "すべての人間は、生まれながらにして自由であり、かつ、尊厳と権利とについて平等である。"},
    {"ko", "모든 인간은 태어날 때부터 자유로우며 그 존엄과 권리에 있어 동등하다."},
    {"el", "Όλοι οι άνθρωποι γεννιούνται ελεύθεροι. Все люди рождаются свободными. ☞ ♪ ⅔"},
    {"en", ""}};  // the last font has no row
static_assert(std::size(kScriptSamples) == letterKinds::kKinds, "one text for each kind");

// A font for one script only (Khmer...) is not a reading font. One with the
// letters of English, Greek and Russian is, and one without any script.
bool readingFont(const uint32_t kinds) {
  constexpr uint32_t kOther = 1u << letterKinds::kOther;
  return (kinds & kOther) != 0 || (kinds & (kOther - 1)) == 0;
}

uint8_t alignmentIndex() {
  const auto* at = std::find(std::begin(kAlignmentValue), std::end(kAlignmentValue), SETTINGS.paragraphAlignment);
  return static_cast<uint8_t>((at != std::end(kAlignmentValue) ? at : std::end(kAlignmentValue) - 1) - kAlignmentValue);
}
}  // namespace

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
    case Row::Size:
      return StrId::STR_SIZE;
    case Row::Font:
      return StrId::STR_FONT;
    case Row::OtherLanguages:
      return StrId::STR_OTHER_LANGUAGES;
    case Row::GetMoreFonts:
      return StrId::STR_GET_MORE_FONTS;
    case Row::RegularWeight:
      return StrId::STR_FONT_WEIGHT;
    case Row::BoldWeight:
      return StrId::STR_BOLD_WEIGHT;
    case Row::ScreenMargin:
      return StrId::STR_SCREEN_MARGIN;
    case Row::Vertical:
      return StrId::STR_VERTICAL_TEXT;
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
    default:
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
    bookKinds_ = book->kinds();
  } else {
    samplePath_ = kSampleBook;
    if (!Storage.exists(kSampleBook)) {
      Storage.ensureDirectoryExists("/.crosspoint/xo");
      HalFile f = Storage.open(kSampleBook, O_WRONLY | O_CREAT | O_TRUNC);
      if (!f || f.write("Sample\n", 7) != 7) samplePath_.clear();
    }
  }
  {
    RenderLock lock;  // it reads each new font on the card
    sdFontSystem.refreshIfDirty();
    readFamilies();
    readSizes();
    rebuildRows();
  }
  for (auto& n : tabNavs) n.selected = 1;
}

void XoTextSettingsActivity::onExit() {
  UiTabListActivity::onExit();
  if (adjusting_) SETTINGS.saveToFile();
  if (view_ == View::Choice) valuesOf(static_cast<Row>(kind_)).set(before_);  // nobody confirmed the value
  if (!overReader_) XoReaderBook::close();
}

std::string XoTextSettingsActivity::mainDir() const {
  const auto* family = sdFontSystem.registry().findFamily(SETTINGS.sdFontFamilyName);
  return family != nullptr ? std::string(family->root) + "/" + family->name : std::string();
}

// The reading fonts. A .cpfont family is only in the list while it is in use.
void XoTextSettingsActivity::readFamilies() {
  families_.assign(1, "");
  for (const auto& family : sdFontSystem.registry().getFamilies()) {
    const bool selected = family.name == SETTINGS.sdFontFamilyName;
    if (selected || (family.vector && readingFont(xoScripts::kindsOf(family.name)))) families_.push_back(family.name);
  }
}

void XoTextSettingsActivity::readSizes() {
  sizes_.clear();
  for (const uint8_t pt : readerFontPointSizes(&sdFontSystem.registry(), SETTINGS.sdFontFamilyName)) {
    if (pt >= kMinSize && pt <= kMaxSize) sizes_.push_back(pt);
  }
}

const char* XoTextSettingsActivity::tabLabel(const int index) const { return I18N.get(kTabs[index]); }

void XoTextSettingsActivity::rebuildRows() {
  static constexpr Row kLayout[] = {Row::LineSpacing, Row::ParagraphSpacing, Row::Indent,        Row::Alignment,
                                    Row::Hyphenation, Row::WordSpacing,      Row::LetterSpacing, Row::ScreenMargin};
  static constexpr Row kStyle[] = {Row::DropCaps,     Row::SmallCaps, Row::OldstyleNumbers, Row::Ligatures,
                                   Row::FocusReading, Row::BookStyle, Row::SmoothText};
  constexpr uint32_t kScripts = (1u << letterKinds::kOther) - 1;  // without "all other letters"
  lines_.clear();
  switch (view_) {
    case View::Main:
      if (tab_ == Tab::Layout) {
        for (const Row row : kLayout) lines_.push_back({row});
      } else if (tab_ == Tab::Style) {
        // Only for a book with Chinese or Japanese text.
        constexpr uint32_t kHan = 1u << letterKinds::kChinese | 1u << letterKinds::kJapanese;
        if (!overReader_ || (bookKinds_ & kHan) != 0) lines_.push_back({Row::Vertical});
        for (const Row row : kStyle) lines_.push_back({row});
      } else {
        lines_.push_back({Row::Font});
        lines_.push_back({Row::Size});
        if (hasWeights_) {
          lines_.push_back({Row::RegularWeight});
          lines_.push_back({Row::BoldWeight});
        }
        for (int k = 0; k < letterKinds::kOther; ++k) {
          if ((bookKinds_ >> k & 1) != 0) lines_.push_back({Row::Language, k});
        }
        lines_.push_back({Row::OtherLanguages});
      }
      break;
    case View::Fonts:
      for (size_t k = 0; k < families_.size(); ++k) lines_.push_back({Row::Family, static_cast<int>(k)});
      lines_.push_back({Row::GetMoreFonts});
      break;
    case View::Languages: {
      const uint32_t have = xoScripts::kindsOnCard();
      for (int k = 0; k < letterKinds::kOther; ++k) {
        if (((have & kScripts & ~bookKinds_) >> k & 1) != 0) lines_.push_back({Row::Language, k});
      }
      std::sort(lines_.begin(), lines_.end(), [](const Line& a, const Line& b) { return strcmp(kScriptNames[a.arg], kScriptNames[b.arg]) < 0; });
      if (xoScripts::familiesFor(letterKinds::kOther).size() > 0) lines_.push_back({Row::Language, letterKinds::kOther});
      if (lines_.empty()) lines_.push_back({Row::Note});
      lines_.push_back({Row::GetMoreFonts});
      break;
    }
    case View::Pick:
      lines_.push_back({Row::KindFont, -1});
      for (size_t k = 0; k < kindFonts_.size(); ++k) lines_.push_back({Row::KindFont, static_cast<int>(k)});
      break;
    case View::NoFont:
      lines_ = {{Row::Note}, {Row::GetMoreFonts}};
      break;
    case View::MoreFonts:
      lines_ = {{Row::Note}};
      break;
    case View::Choice: {
      const Values v = valuesOf(static_cast<Row>(kind_));
      lines_.push_back({Row::Choice, v.special});
      for (int i = 0; i < v.count; ++i) {
        if (i != v.special) lines_.push_back({Row::Choice, i});
      }
      break;
    }
  }
  labels_.assign(lines_.size(), std::string());
  values_.assign(lines_.size(), std::string());
  items_.assign(lines_.size(), fui::ListItem{});
  for (size_t i = 0; i < lines_.size(); ++i) {
    labels_[i] = labelOf(lines_[i]);
    items_[i].label = labels_[i].c_str();
    items_[i].actionValue = static_cast<int16_t>(i);
    items_[i].enabled = lines_[i].row != Row::Note;
  }
  if (view_ == View::Main && tab_ == Tab::Font) {  // the fonts for other scripts are a section of their own
    const auto first = std::find_if(lines_.begin(), lines_.end(), [](const Line& l) { return l.row == Row::Language || l.row == Row::OtherLanguages; });
    if (first != lines_.end()) items_[static_cast<size_t>(first - lines_.begin())].sectionHeading = tr(STR_FALLBACK_FONTS);
  }
}

std::string XoTextSettingsActivity::labelOf(const Line& line) const {
  switch (line.row) {
    case Row::Language:
      return line.arg == letterKinds::kOther ? tr(STR_OTHER_LETTERS) : kScriptNames[line.arg];
    case Row::Family:
      return families_[line.arg].empty() ? tr(STR_NOTO_SANS) : families_[line.arg];
    case Row::KindFont:
      return line.arg < 0 ? tr(STR_AUTOMATIC) : kindFonts_[line.arg];
    case Row::Choice:
      return const_cast<XoTextSettingsActivity*>(this)->valuesOf(static_cast<Row>(kind_)).name(line.arg);
    case Row::Note:
      if (view_ == View::NoFont) return std::string(kScriptNames[kind_]) + ": " + tr(STR_LANGUAGE_HAS_NO_FONT);
      return view_ == View::Languages ? tr(STR_NO_LANGUAGE_FONTS) : tr(STR_HOW_TO_ADD_FONTS);
    default:
      return I18N.get(nameOf(line.row));
  }
}

XoTextSettingsActivity::Values XoTextSettingsActivity::valuesOf(const Row row) {
  Values v;
  switch (row) {
    case Row::Size: {
      v.count = static_cast<int>(sizes_.size());
      for (int i = 0; i < v.count; ++i) {
        if (std::abs(sizes_[i] - SETTINGS.fontPointSize) < std::abs(sizes_[v.now] - SETTINGS.fontPointSize)) v.now = i;
      }
      v.name = [this](int i) { return std::to_string(sizes_[i]) + " pt"; };
      v.set = [this](int i) { SETTINGS.fontPointSize = sizes_[i]; };
      break;
    }
    case Row::RegularWeight:
    case Row::BoldWeight: {
      const bool bold = row == Row::BoldWeight;
      const std::string family = isBuiltIn() ? std::string() : std::string(SETTINGS.sdFontFamilyName);
      const xoWeights::Weights now = xoWeights::of(family);
      const int min = bold ? CrossPointSettings::BOLD_WEIGHT_MIN : CrossPointSettings::FONT_WEIGHT_MIN;
      const int max = bold ? CrossPointSettings::BOLD_WEIGHT_MAX : CrossPointSettings::FONT_WEIGHT_MAX;
      constexpr int kStep = CrossPointSettings::FONT_WEIGHT_STEP;
      v.count = (max - min) / kStep + 1;
      v.now = std::clamp(((bold ? now.bold : now.text) - min) / kStep, 0, v.count - 1);
      v.name = [min](int i) { return std::to_string((min + i * kStep) * 10); };
      v.set = [family, bold, min](int i) {
        xoWeights::Weights w = xoWeights::of(family);
        (bold ? w.bold : w.text) = static_cast<uint8_t>(min + i * kStep);
        xoWeights::set(family, w);
      };
      break;
    }
    case Row::LineSpacing:
      v.count = static_cast<int>(std::size(LINE_SPACING_IDS));
      v.now = SETTINGS.lineSpacing < v.count ? SETTINGS.lineSpacing : static_cast<int>(CrossPointSettings::LINE_SPACING_120);
      v.name = [](int i) { return std::string(I18N.get(LINE_SPACING_IDS[i])); };
      v.set = [](int i) { SETTINGS.lineSpacing = static_cast<uint8_t>(i); };
      v.special = CrossPointSettings::LINE_SPACING_BOOK;
      break;
    case Row::Indent:
      v.count = CrossPointSettings::PARAGRAPH_INDENT_BOOK + 1;
      v.now = std::min<int>(SETTINGS.paragraphIndentSpaces, v.count - 1);
      v.name = [](int i) {
        return i == 0 ? std::string(tr(STR_STATE_OFF)) : i == CrossPointSettings::PARAGRAPH_INDENT_BOOK ? std::string(tr(STR_BOOK_S_STYLE)) : std::to_string(i);
      };
      v.set = [](int i) { SETTINGS.paragraphIndentSpaces = static_cast<uint8_t>(i); };
      v.special = CrossPointSettings::PARAGRAPH_INDENT_BOOK;
      break;
    case Row::Alignment:
      v.count = static_cast<int>(std::size(kAlignment));
      v.now = alignmentIndex();
      v.name = [](int i) { return std::string(I18N.get(kAlignment[i])); };
      v.set = [](int i) { SETTINGS.paragraphAlignment = kAlignmentValue[i]; };
      v.special = v.count - 1;
      break;
    case Row::WordSpacing: {
      constexpr int kMin = CrossPointSettings::WORD_SPACING_MIN, kStep = CrossPointSettings::WORD_SPACING_STEP;
      v.count = static_cast<int>(std::size(kWordSpacing));
      v.now = std::clamp<int>((SETTINGS.wordSpacing - kMin) / kStep, 0, v.count - 1);
      v.name = [](int i) { return std::string(I18N.get(kWordSpacing[i])); };
      v.set = [](int i) { SETTINGS.wordSpacing = static_cast<uint8_t>(kMin + i * kStep); };
      break;
    }
    case Row::LetterSpacing: {
      constexpr int kLimit = CrossPointSettings::TRACKING_LIMIT;
      v.count = 2 * kLimit + 1;
      v.now = std::clamp<int>(SETTINGS.getTrackingPct() + kLimit, 0, v.count - 1);
      v.name = [](int i) { return trackingName(i - kLimit); };
      v.set = [](int i) { SETTINGS.tracking = static_cast<uint8_t>(CrossPointSettings::TRACKING_NONE - kLimit + i); };
      break;
    }
    case Row::Vertical:
      v.count = 3;
      v.now = std::min<int>(SETTINGS.verticalText, 2);
      v.name = [](int i) { return std::string(i == 0 ? tr(STR_AUTOMATIC) : i == 1 ? tr(STR_STATE_ON) : tr(STR_STATE_OFF)); };
      v.set = [](int i) { SETTINGS.verticalText = static_cast<uint8_t>(i); };
      v.special = 0;
      break;
    case Row::ScreenMargin: {
      constexpr int kMin = CrossPointSettings::SCREEN_MARGIN_MIN, kStep = CrossPointSettings::SCREEN_MARGIN_STEP;
      v.count = (CrossPointSettings::SCREEN_MARGIN_MAX - kMin) / kStep + 1;
      v.now = std::clamp<int>((SETTINGS.screenMargin - kMin) / kStep, 0, v.count - 1);
      v.name = [](int i) { return std::to_string(kMin + i * kStep); };
      v.set = [](int i) { SETTINGS.screenMargin = static_cast<uint8_t>(kMin + i * kStep); };
      break;
    }
    default:
      break;
  }
  return v;
}

std::string XoTextSettingsActivity::valueOf(const Line& line) {
  constexpr const char* kOpens = " \u203A";
  switch (line.row) {
    case Row::Font:
      return std::string(SETTINGS.sdFontFamilyName[0] == '\0' ? tr(STR_NOTO_SANS) : SETTINGS.sdFontFamilyName) + kOpens;
    case Row::Language: {
      const std::string choice = xoScripts::choice(line.arg);
      const auto font = xoScripts::fontFor(line.arg, mainDir());
      if (!choice.empty() && font.name == choice) return choice + kOpens;
      if (!font.name.empty()) return std::string(tr(STR_AUTOMATIC_SHORT)) + " (" + font.name + ")" + kOpens;
      // The reading font can have these letters itself.
      const bool own = (xoScripts::kindsOf(SETTINGS.sdFontFamilyName) >> line.arg & 1) != 0;
      return own ? std::string(SETTINGS.sdFontFamilyName) + kOpens : std::string(tr(STR_NO_FONT)) + kOpens;
    }
    case Row::OtherLanguages:
    case Row::GetMoreFonts:
      return "\u203A";
    case Row::Family:
      if (families_[line.arg] == SETTINGS.sdFontFamilyName) return tr(STR_SELECTED);
      return families_[line.arg].empty() ? tr(STR_BUILT_IN) : "";
    case Row::KindFont:
      return xoScripts::choice(kind_) == (line.arg < 0 ? std::string() : kindFonts_[line.arg]) ? tr(STR_SELECTED) : "";
    case Row::Choice:
      return line.arg == before_ ? tr(STR_SELECTED) : "";
    default: {
      const Values v = valuesOf(line.row);
      return v.count > 0 ? v.name(v.now) + (v.special >= 0 ? kOpens : "") : "";
    }
  }
}

void XoTextSettingsActivity::buildScreen(UiScreen& screen) {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(sampleTop_ + sampleHeight_),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height)), static_cast<int16_t>(safe.x)});
  if (view_ == View::Main) buildTabBar(screen);

  for (size_t i = 0; i < items_.size(); ++i) {
    if (const auto setting = toggleOf(lines_[i].row)) {
      GUI.setCheckboxRow(items_[i], SETTINGS.*setting != 0);
      continue;
    }
    if (lines_[i].row == Row::Note) continue;
    values_[i] = valueOf(lines_[i]);
    if (adjusting_ && static_cast<int>(i) == ringPos() - 1) values_[i] = "\u2039  " + values_[i] + "  \u203A";
    items_[i].value = values_[i].empty() ? nullptr : values_[i].c_str();
  }

  fui::ListProps props;
  props.items = items_.data();
  props.count = static_cast<uint16_t>(items_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  props.valueInset = 8;
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = !lines_.empty() && lines_[0].row == Row::Note ? 6 : 2;
  if (adjusting_) {  // the row in work is black
    props.rowStyles.selected.background = fui::Paint::solid(fui::Color::Black);
    props.rowStyles.selected.foreground = fui::Paint::solid(fui::Color::White);
    props.rowStyles.focused = props.rowStyles.selected;
    props.rowStyles.explicitlySet = true;
  }
  syncTabListViewport(screen, props);
  screen.list(props);
}

void XoTextSettingsActivity::setTab(const Tab tab, const bool onTabBar) {
  if (adjusting_) endAdjust(true);
  tab_ = tab;
  view_ = View::Main;
  trail_.clear();
  {
    RenderLock lock;
    rebuildRows();
  }
  auto& n = activeNav();
  if (onTabBar) n.selected = 0;
  if (n.selected > listCount()) n.selected = 1;
  n.followOnBuild = true;
  select(ringPos() - 1);
}

void XoTextSettingsActivity::stepTab(const int direction) {
  if (view_ != View::Main || adjusting_) return;
  setTab(static_cast<Tab>((static_cast<int>(tab_) + direction + tabCount()) % tabCount()), ringPos() == 0);
}

void XoTextSettingsActivity::onTabAction(const int index) {
  if (view_ == View::Main && activeTab() != index) setTab(static_cast<Tab>(index), true);
  app.clearTapFlash();
}

void XoTextSettingsActivity::open(const View view, const int arg) {
  trail_.push_back({view_, ringPos(), kind_});
  int row = 0;
  {
    RenderLock lock;
    view_ = view;
    kind_ = arg;
    if (view == View::Pick) {
      const std::string now = xoScripts::choice(kind_);
      kindFonts_.clear();
      for (const std::string& name : xoScripts::familiesFor(kind_)) {
        const auto* family = sdFontSystem.registry().findFamily(name);
        if (name == now || (family != nullptr && family->vector)) kindFonts_.push_back(name);
      }
    }
    rebuildRows();
    while (row < listCount() && !selectable(row)) ++row;
    for (int i = 0; i < listCount(); ++i) {  // to the selected font
      if ((view == View::Fonts && lines_[i].row == Row::Family && families_[lines_[i].arg] == SETTINGS.sdFontFamilyName) ||
          (view == View::Choice && lines_[i].arg == before_) ||
          (view == View::Pick && lines_[i].arg >= 0 && kindFonts_[lines_[i].arg] == xoScripts::choice(kind_))) {
        row = i;
      }
    }
  }
  auto& n = activeNav();
  n = fui::ListNav{};
  n.followOnBuild = true;
  select(row);
}

void XoTextSettingsActivity::back() {
  if (trail_.empty()) {
    finish();
    return;
  }
  const Place place = trail_.back();
  trail_.pop_back();
  {
    RenderLock lock;
    view_ = place.view;
    kind_ = place.arg;
    rebuildRows();
  }
  activeNav().followOnBuild = true;
  select(std::min(place.ring, listCount()) - 1);
}

// The script of the sample: the one of the row, or of the list.
int XoTextSettingsActivity::sampleKindNow() const {
  if (view_ == View::Pick || view_ == View::NoFont) return kind_;
  if (view_ == View::MoreFonts) return sampleKind_;
  const int row = ringPos() - 1;
  return row >= 0 && row < listCount() && lines_[row].row == Row::Language ? lines_[row].arg : -1;
}

void XoTextSettingsActivity::select(const int index) {
  moveRingTo(index + 1);
  if (view_ == View::Choice && index >= 0 && index < listCount()) {
    const Values v = valuesOf(static_cast<Row>(kind_));
    if (v.now != lines_[index].arg) {
      v.set(lines_[index].arg);
      sampleDue_ = millis() + 250;  // several fast presses give one sample
    }
  }
  const int kind = sampleKindNow();
  if (kind == sampleKind_ && kind >= 0 && sampleDue_ != 0) sampleDue_ = millis() + 500;
  if (kind != sampleKind_) {
    sampleKind_ = kind;
    // Another font can take a second: the sample waits until the presses stop.
    if (kind >= 0) sampleDue_ = millis() + 500;
    else sampleStale_ = true;
  }
  requestUpdate();
}

bool XoTextSettingsActivity::handleCustomInput() {
  if (sampleDue_ != 0 && millis() >= sampleDue_) {
    sampleDue_ = 0;
    sampleStale_ = true;
    requestUpdate();
  }
  if (rowsStale_.exchange(false) && !adjusting_) {
    {
      RenderLock lock;
      rebuildRows();
    }
    if (ringPos() > listCount()) moveRingTo(listCount());
    requestUpdate();
  }
  return false;
}

bool XoTextSettingsActivity::handleButtons() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    adjusting_ ? endAdjust(false) : view_ == View::Choice ? endChoice(false) : back();
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (adjusting_) {
      endAdjust(true);
    } else if (view_ == View::Main && ringPos() == 0) {
      stepTab(1);
    } else {
      activateIndex(ringPos() - 1);
    }
    return true;
  }
  return false;
}

void XoTextSettingsActivity::navigateButtons() {
  if (adjusting_) {
    buttonNavigator.onNextPress([this] { step(1); });
    buttonNavigator.onPreviousPress([this] { step(-1); });
    buttonNavigator.onNextContinuous([this] { step(1); });
    buttonNavigator.onPreviousContinuous([this] { step(-1); });
    return;
  }
  if (view_ == View::Main) {
    const int before = ringPos();
    UiTabListActivity::navigateButtons();
    if (ringPos() != before) select(ringPos() - 1);
    return;
  }
  const auto move = [this](const int direction) {  // without the tabs, over the notes
    const int count = listCount();
    for (int k = 1; k <= count; ++k) {
      const int row = ((ringPos() - 1 + direction * k) % count + count) % count;
      if (!selectable(row)) continue;
      select(row);
      return;
    }
  };
  buttonNavigator.onNextPress([&] { move(1); });
  buttonNavigator.onPreviousPress([&] { move(-1); });
  buttonNavigator.onNextContinuous([&] { move(1); });
  buttonNavigator.onPreviousContinuous([&] { move(-1); });
}

void XoTextSettingsActivity::step(const int direction) {
  const int row = ringPos() - 1;
  if (!selectable(row)) return;
  const Row what = lines_[row].row;
  const Values v = valuesOf(what);
  const int next = std::clamp(v.now + direction, 0, v.count - 1);
  if (v.count == 0 || next == v.now) return;
  v.set(next);
  // A new size or weight takes 1 to 12 s: the sample waits for the last press.
  changed(what == Row::Size || what == Row::RegularWeight || what == Row::BoldWeight);
}

void XoTextSettingsActivity::endAdjust(const bool keep) {
  const Row what = lines_[ringPos() - 1].row;
  const Values v = valuesOf(what);
  adjusting_ = false;
  if (!keep && v.count > 0 && before_ != v.now) {
    v.set(before_);
    changed();
  }
  if (sampleDue_ != 0) sampleDue_ = millis();  // no more presses to wait for
  SETTINGS.saveToFile();
  requestUpdate();
}

// The sample shows the value under the selection. Confirm keeps it, Back takes the old one.
void XoTextSettingsActivity::endChoice(const bool keep) {
  const Values v = valuesOf(static_cast<Row>(kind_));
  const int row = ringPos() - 1;
  const int now = keep && row >= 0 && row < listCount() ? lines_[row].arg : before_;
  const bool other = now != v.now;
  v.set(now);
  SETTINGS.saveToFile();
  sampleDue_ = 0;
  if (other || !keep) sampleStale_ = true;
  back();
}

void XoTextSettingsActivity::changed(const bool slow) {
  if (!adjusting_) SETTINGS.saveToFile();
  if (slow) sampleDue_ = millis() + 700;
  else sampleStale_ = true;
  requestUpdate();
}

void XoTextSettingsActivity::activateIndex(const int index) {
  if (!selectable(index)) return;
  app.clearTapFlash();
  if (adjusting_) {  // a tap on a row
    endAdjust(true);
    return;
  }
  const Line line = lines_[index];
  if (const auto setting = toggleOf(line.row)) {
    SETTINGS.*setting = SETTINGS.*setting != 0 ? 0 : 1;
    changed();
    return;
  }
  switch (line.row) {
    case Row::Font:
      open(View::Fonts);
      break;
    case Row::Language: {
      const bool own = (xoScripts::kindsOf(SETTINGS.sdFontFamilyName) >> line.arg & 1) != 0;
      open(own || !xoScripts::familiesFor(line.arg).empty() ? View::Pick : View::NoFont, line.arg);
      break;
    }
    case Row::OtherLanguages:
      open(View::Languages);
      break;
    case Row::GetMoreFonts:
      open(View::MoreFonts, kind_);
      break;
    case Row::Family: {
      const std::string& name = families_[line.arg];
      if (name == SETTINGS.sdFontFamilyName || name.size() >= sizeof(SETTINGS.sdFontFamilyName)) return;
      {
        RenderLock lock;
        familyBefore_ = SETTINGS.sdFontFamilyName;
        mayGoBack_ = true;
        strcpy(SETTINGS.sdFontFamilyName, name.c_str());
        sdFontSystem.ensureLoaded(renderer, /*retryUnavailable=*/false);  // a size that this family has
        readSizes();
      }
      changed();
      break;
    }
    case Row::KindFont:
      xoScripts::choose(kind_, line.arg < 0 ? std::string() : kindFonts_[line.arg]);
      changed();
      break;
    case Row::Choice:
      endChoice(true);
      break;
    default: {
      const Values v = valuesOf(line.row);
      if (v.count == 0) return;
      before_ = v.now;
      if (v.special >= 0) {
        open(View::Choice, static_cast<int>(line.row));
        return;
      }
      adjusting_ = true;
      requestUpdate();
      break;
    }
  }
}

XoReaderBook* XoTextSettingsActivity::sampleBook() {
  if (samplePath_.empty()) return nullptr;
  int top, right, bottom, left;
  EpubReaderActivity::pageMargins(renderer, false, &top, &right, &bottom, &left);
  const XoReaderBook::Layout wanted = EpubReaderActivity::layoutXo(top, right, bottom, left);
  // Only another font needs another book: the sample has its own settings. A TTF
  // font has only the sizes around the one that the book was opened with.
  XoReaderBook* book = XoReaderBook::current();
  if (book != nullptr && book->path() == samplePath_ && book->layout().fontDir == wanted.fontDir && book->layout().weights == wanted.weights &&
      book->layout().backups == xoScripts::print(wanted.fontDir) && (!wanted.ttf || book->layout().sizePt == wanted.sizePt)) {
    return book;
  }
  return XoReaderBook::get(samplePath_, wanted, renderer);
}

void XoTextSettingsActivity::layoutSample() {
  sampleReady_ = false;
  std::string text = kSample;
  const int kind = sampleKind_;
  if (kind >= 0) {
    const ScriptSample& sample = kScriptSamples[kind];
    text = std::string("<p class=\"script\" xml:lang=\"") + sample.language + "\">" + sample.text + "</p>";
  }
  for (int round = 0; round < 3; ++round) {
    XoReaderBook* book = sampleBook();
    if (book == nullptr && !mayGoBack_) return;
    // The new font cannot be used, or Back ended the wait: the one before stays.
    if (mayGoBack_ && (book == nullptr || book->fontFailed())) {
      mayGoBack_ = false;
      XoReaderBook::close();
      strlcpy(SETTINGS.sdFontFamilyName, familyBefore_.c_str(), sizeof(SETTINGS.sdFontFamilyName));
      sdFontSystem.ensureLoaded(renderer, /*retryUnavailable=*/false);
      readSizes();
      SETTINGS.saveToFile();
      rowsStale_ = true;
      continue;
    }
    mayGoBack_ = false;
    if (book->hasWeights() != hasWeights_) {
      hasWeights_ = book->hasWeights();
      rowsStale_ = true;
    }
    int top, right, bottom, left;
    EpubReaderActivity::pageMargins(renderer, false, &top, &right, &bottom, &left);
    // In landscape the button hints are at a side: the sample stays clear of them.
    const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
    const int side = std::max(safe.x, renderer.getScreenWidth() - safe.x - safe.width);
    if (side > 0) left = std::max(left, side + 8);
    sampleReady_ = book->layoutSample(renderer, EpubReaderActivity::layoutXo(top, right, bottom, left), text.c_str(),
                                      kSampleCss, static_cast<int16_t>(sampleHeight_ - metrics_.verticalSpacing));
    if (!book->wantsFonts()) return;
    // The font of the script has no index yet. That needs the memory of the book.
    XoReaderBook::close();
    sampleReady_ = false;
    drawScreen();  // "Loading" shows over it, in the place of the sample
    XoReaderBook::readyFont(kind >= 0 ? kind : letterKinds::kOther, mainDir(), renderer);
  }
}

void XoTextSettingsActivity::render(RenderLock&& lock) {
  // The layout uses the frame buffer as memory: before anything is drawn.
  if (sampleStale_.exchange(false)) {
    int top, right, bottom, left;
    EpubReaderActivity::pageMargins(renderer, false, &top, &right, &bottom, &left);
    const XoReaderBook::Layout wanted = EpubReaderActivity::layoutXo(top, right, bottom, left);
    if (wanted.ttf && !xoTtf::ready(wanted.fontDir, wanted.weights, renderer)) {  // up to 30 s
      sampleReady_ = false;
      drawScreen();
    }
    layoutSample();
  }
  UiListActivity::render(std::move(lock));
}

void XoTextSettingsActivity::drawScreen() {
  renderer.clearScreen();
  drawChrome();
  renderUi();
  drawFooter();
}

void XoTextSettingsActivity::drawChrome() {
  const char* title = tr(STR_TEXT_SETTINGS);
  std::string own;
  if (view_ == View::Fonts) title = tr(STR_FONT);
  if (view_ == View::Languages) title = tr(STR_OTHER_LANGUAGES);
  if (view_ == View::MoreFonts) title = tr(STR_GET_MORE_FONTS);
  if (view_ == View::Choice) title = I18N.get(nameOf(static_cast<Row>(kind_)));
  if (view_ == View::Pick || view_ == View::NoFont) {
    own = std::string(tr(STR_FONT)) + ": " + (kind_ == letterKinds::kOther ? tr(STR_OTHER_LETTERS) : kScriptNames[kind_]);
    title = own.c_str();
  }
  GUI.drawHeader(renderer, UITheme::getInstance().getHeaderRect(renderer, true, false), title);
  XoReaderBook* book = XoReaderBook::current();
  if (sampleReady_ && book != nullptr) book->drawSample(renderer, static_cast<int16_t>(sampleTop_));
}

void XoTextSettingsActivity::drawFooter() {
  const int row = ringPos() - 1;
  const char* confirm = tr(STR_SELECT);
  if (adjusting_) {
    confirm = tr(STR_DONE);
  } else if (row < 0) {
    confirm = I18N.get(kTabs[(activeTab() + 1) % tabCount()]);
  } else if (!selectable(row)) {
    confirm = "";
  } else if (toggleOf(lines_[row].row) != nullptr) {
    confirm = tr(STR_TOGGLE);
  } else if (lines_[row].row < Row::Font && valuesOf(lines_[row].row).special < 0) {
    confirm = tr(STR_CHANGE);
  }
  const auto labels = mappedInput.mapLabels(adjusting_ ? tr(STR_CANCEL) : tr(STR_BACK), confirm, adjusting_ ? "\u2212" : tr(STR_DIR_UP),
                                            adjusting_ ? "+" : tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

#endif  // XO_ENGINE
