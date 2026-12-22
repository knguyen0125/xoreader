// se-probe: lays out se-probe.epub with the simulator core and checks the
// page records (run position, size, style flags) against what Standard
// Ebooks' CSS asks for. The baseline (FreeInk as it is) is expected to fail
// several checks; the results table is the baseline record.
//
//   se-probe [--dump] [--strict] [--out DIR] se-probe.epub
//     --dump    print every text run
//     --strict  exit status = number of failed checks (default 0)

#include <sys/stat.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../../sim/core/reader.h"
#include "../../engine/FreeInkBook/include/text/SmallCapsBlock.h"

namespace {

using freeink::font::StyleBold;

// Replaces small-caps block codepoints (U+E800 + i) with kLetters[i].
std::string decodeSmallCaps(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    const auto* u = reinterpret_cast<const unsigned char*>(s.data() + i);
    if (u[0] >= 0xE0 && u[0] < 0xF0 && i + 2 < s.size()) {
      const uint32_t cp = (u[0] & 0x0Fu) << 12 | (u[1] & 0x3Fu) << 6 | (u[2] & 0x3Fu);
      if (cp >= 0xEB00 && cp <= 0xEB29) {  // figure block (FigureBlock.h): back to the digit
        out += static_cast<char>('0' + (cp & 0xF));
        i += 2;
        continue;
      }
      if (smallCapsBlock::isReserved(cp)) {
        const uint32_t letter = smallCapsBlock::kLetters[cp - smallCapsBlock::PUA_BASE];
        if (letter < 0x80) {
          out += static_cast<char>(letter);
        } else {
          out += static_cast<char>(0xC0 | (letter >> 6));
          out += static_cast<char>(0x80 | (letter & 0x3F));
        }
        i += 2;
        continue;
      }
    }
    out += s[i];
  }
  return out;
}
using freeink::font::StyleItalic;

struct Run {
  size_t chapter;
  uint32_t page;
  std::string text;  // small-cap glyphs decoded back to their letters, for matching
  std::string raw;   // as laid out
  int x;
  int baseline;
  int size;
  uint8_t flags;
};

struct Check {
  std::string id;
  std::string seRule;
  std::string expected;
  std::string measured;
  bool pass;
};

// The run that holds `word`, also when hyphenation split it across two
// lines ("Nest-" + "edword"): then the run with the first part.
const Run* find(const std::vector<Run>& runs, const char* word) {
  for (const auto& r : runs) {
    if (r.text.find(word) != std::string::npos) return &r;
  }
  const std::string w = word;
  for (size_t i = 0; i < runs.size(); ++i) {
    const std::string& s = runs[i].text;
    if (s.size() < 2 || s.back() != '-') continue;
    const size_t start = s.find_last_of(' ', s.size() - 2);
    const std::string head = s.substr(start == std::string::npos ? 0 : start + 1, s.size() - 1 - (start == std::string::npos ? 0 : start + 1));
    if (head.size() < 2 || w.compare(0, head.size(), head) != 0) continue;
    for (size_t j = i + 1; j < runs.size(); ++j) {
      if (runs[j].baseline > runs[i].baseline || runs[j].page != runs[i].page) {
        if (runs[j].text.compare(0, w.size() - head.size(), w, head.size(), std::string::npos) == 0) return &runs[i];
        break;
      }
    }
  }
  return nullptr;
}

// Leftmost x of the line that holds `r`.
int lineLeft(const std::vector<Run>& runs, const Run& r) {
  int left = r.x;
  for (const auto& o : runs) {
    if (o.chapter == r.chapter && o.page == r.page && o.baseline == r.baseline && o.x < left) left = o.x;
  }
  return left;
}

// Space left and right of the line that holds `r`, in pixels.
std::pair<int, int> lineGaps(xo::Reader& reader, const std::vector<Run>& runs, const Run& r) {
  const Run* first = &r;
  const Run* last = &r;
  for (const auto& o : runs) {
    if (o.chapter != r.chapter || o.page != r.page || o.baseline != r.baseline) continue;
    if (o.x < first->x) first = &o;
    if (o.x > last->x) last = &o;
  }
  const auto& p = reader.params();
  const int right = last->x + reader.measure(last->raw, static_cast<uint16_t>(last->size), last->flags);
  return {first->x - p.marginLeft, p.pageWidth - p.marginRight - right};
}

// The first baseline below `r` on the same page, or -1.
int nextBaseline(const std::vector<Run>& runs, const Run& r) {
  int best = -1;
  for (const auto& o : runs) {
    if (o.chapter == r.chapter && o.page == r.page && o.baseline > r.baseline && (best < 0 || o.baseline < best)) {
      best = o.baseline;
    }
  }
  return best;
}

int leftAtBaseline(const std::vector<Run>& runs, const Run& r, int baseline) {
  int left = 1 << 30;
  for (const auto& o : runs) {
    if (o.chapter == r.chapter && o.page == r.page && o.baseline == baseline && o.x < left) left = o.x;
  }
  return left;
}

std::string fmt(const char* f, double a, double b = 0) {
  char buf[128];
  snprintf(buf, sizeof(buf), f, a, b);
  return buf;
}

}  // namespace

int main(int argc, char** argv) {
  bool dump = false, strict = false;
  std::string outDir = "out/se-probe";
  const char* bookPath = nullptr;
  xo::Options options;
  for (int a = 1; a < argc; ++a) {
    const std::string arg = argv[a];
    if (arg == "--dump") dump = true;
    else if (arg == "--strict") strict = true;
    else if (arg == "--out" && a + 1 < argc) outDir = argv[++a];
    else if (arg == "--fonts" && a + 1 < argc) options.fontDir = argv[++a];
    else if (arg == "--cpfont" && a + 1 < argc) options.cpfontDir = argv[++a];
    else if (arg == "--no-hyphenate") options.hyphenate = false;
    else if (arg == "--hyphenate") options.hyphenate = true;
    else if (arg == "--no-repeat-thead") options.repeatTableHeader = false;
    else if (arg == "--size" && a + 1 < argc) options.sizePt = static_cast<uint16_t>(strtoul(argv[++a], nullptr, 10));
    else if (arg == "--align" && a + 1 < argc) options.align = argv[++a];
    else if (arg == "--indent" && a + 1 < argc) options.indent = argv[++a];
    else if (arg == "--para-space" && a + 1 < argc) options.paraSpace = argv[++a];
    else if (arg[0] != '-') bookPath = argv[a];
  }
  if (bookPath == nullptr) {
    fprintf(stderr, "usage: se-probe [--dump] [--strict] se-probe.epub\n");
    return 2;
  }
  options.cacheDir = outDir + "/cache";

  xo::Reader reader;
  std::string error;
  if (!reader.open(bookPath, options, &error)) {
    fprintf(stderr, "%s\n", error.c_str());
    return 2;
  }
  std::vector<Run> runs;
  std::map<std::pair<size_t, uint32_t>, int> verticalLines;
  for (size_t c = 0; c < reader.chapterCount(); ++c) {
    reader.forEachPage(c, [&](const xo::Page& page) {
      // Vertical table lines: rule images taller than wide.
      for (uint16_t i = 0; i < page.imageCount; ++i) {
        const auto& im = page.images[i];
        if (im.href != nullptr && strncmp(im.href, "#xo:rule", 8) == 0 && im.height > 2 * im.width) {
          ++verticalLines[{c, page.pageIndex}];
        }
      }
      for (uint16_t i = 0; i < page.runCount; ++i) {
        const auto& r = page.runs[i];
        const std::string raw(r.text, r.len);
        runs.push_back({c, page.pageIndex, decodeSmallCaps(raw), raw, r.x, r.baselineY, r.sizePx, r.styleFlags});
      }
      return true;
    });
  }
  if (dump) {
    for (const auto& r : runs) {
      printf("ch%zu p%u x=%4d y=%4d size=%3d flags=%02x  %s\n", r.chapter, r.page, r.x, r.baseline, r.size, r.flags,
             r.text.c_str());
    }
  }

  const int margin = reader.params().marginLeft;
  const int base = reader.params().baseSizePx;
  std::vector<Check> checks;
  const auto add = [&](const char* id, const char* rule, const std::string& expected, const Run* r,
                       const std::function<std::pair<bool, std::string>(const Run&)>& test) {
    if (r == nullptr) {
      checks.push_back({id, rule, expected, "text not found", false});
      return;
    }
    const auto [ok, measured] = test(*r);
    checks.push_back({id, rule, expected, measured, ok});
  };

  // Small caps: the run carries small-cap glyphs from the font's block
  // (U+E800 + index, UTF-8 EE A0..A7 xx), or at least the small-caps flag.
  const auto smallCaps = [&](const Run& r) {
    const bool glyphs = r.raw.find("\xEE\xA0") != std::string::npos || r.raw.find("\xEE\xA1") != std::string::npos ||
                        r.raw.find("\xEE\xA2") != std::string::npos || r.raw.find("\xEE\xA3") != std::string::npos ||
                        r.raw.find("\xEE\xA4") != std::string::npos || r.raw.find("\xEE\xA5") != std::string::npos ||
                        r.raw.find("\xEE\xA6") != std::string::npos || r.raw.find("\xEE\xA7") != std::string::npos ||
                        r.raw.find("\xEE\xA8") != std::string::npos;  // U+E800..U+EA3F: small-cap glyphs
    const bool flag = (r.flags & 0x20) != 0;
    return std::make_pair(glyphs, std::string(glyphs ? "small-cap glyphs" : (flag ? "requested, but the font has no small-cap glyphs" : "not requested")));
  };
  const Run* alpha = find(runs, "Alphaword");
  const Run* bravo = find(runs, "Bravoword");
  int lineStep = 0;
  if (alpha != nullptr) {
    const int next = nextBaseline(runs, *alpha);
    if (next > 0) lineStep = next - alpha->baseline;
  }

  add("body-justified", "reader setting: justify (SE sets no alignment on p)", "justified (several runs on a full line)",
      alpha, [&](const Run& r) {
        int n = 0;
        for (const auto& o : runs) n += (o.chapter == r.chapter && o.page == r.page && o.baseline == r.baseline) ? 1 : 0;
        return std::make_pair(n > 1, fmt("%.0f run(s) on the first line", n));
      });
  add("body-size", "p (body text keeps its size)", fmt("%.0f px", base), bravo, [&](const Run& r) {
    return std::make_pair(std::abs(r.size - base) <= 1, fmt("%.0f px", r.size));
  });
  add("indent-after-heading", "hgroup + p { text-indent: 0 }", fmt("x = %.0f (no indent)", margin), alpha,
      [&](const Run& r) { return std::make_pair(r.x <= margin + 1, fmt("x = %.0f", r.x)); });
  add("indent-body", "p { text-indent: 1em }", fmt("x >= %.0f (indent)", margin + 0.8 * base), bravo,
      [&](const Run& r) { return std::make_pair(r.x >= margin + 0.8 * base, fmt("x = %.0f", r.x)); });
  add("indent-after-hr", "hr + p { text-indent: 0 }", fmt("x = %.0f (no indent)", margin), find(runs, "Deltaword"),
      [&](const Run& r) { return std::make_pair(r.x <= margin + 1, fmt("x = %.0f", r.x)); });

  const Run* heading = nullptr;
  for (const auto& r : runs) {
    if (r.chapter == 1 && r.text == "I") heading = &r;
  }
  const auto centered = [&](const Run& r) {
    const auto g = lineGaps(reader, runs, r);
    return std::make_pair(g.first > 8 && std::abs(g.first - g.second) <= 6, fmt("space left %.0f, right %.0f px", g.first, g.second));
  };
  add("heading-centered", "h2 { text-align: center }", "centered", heading, centered);
  add("heading-bold", "h2 (bold by default)", "bold", heading,
      [&](const Run& r) { return std::make_pair((r.flags & StyleBold) != 0, (r.flags & StyleBold) ? "bold" : "regular"); });

  const Run* subtitle = find(runs, "Quietsubtitle");
  add("subtitle-centered", "h2, hgroup { text-align: center }", "centered", subtitle, centered);
  add("subtitle-size", "hgroup > h2 + p { font-size: 1.17em }", fmt("about %.0f px (1.17 em)", base * 1.17), subtitle,
      [&](const Run& r) { return std::make_pair(r.size >= base * 1.1, fmt("%.0f px", r.size)); });
  add("subtitle-small-caps", "hgroup { font-variant: small-caps }", "small caps", find(runs, "Evening") != nullptr ? find(runs, "Evening") : subtitle, smallCaps);
  add("b-regular-weight", "b { font-weight: normal }", "regular weight", find(runs, "Char"),
      [&](const Run& r) { return std::make_pair((r.flags & StyleBold) == 0, (r.flags & StyleBold) ? "bold" : "regular"); });
  add("b-small-caps", "b { font-variant: small-caps }", "small caps", find(runs, "Smith"), smallCaps);
  add("i-italic", "<i> (italic by default)", "italic", find(runs, "Italic"), [&](const Run& r) {
    return std::make_pair((r.flags & StyleItalic) != 0, (r.flags & StyleItalic) ? "italic" : "upright");
  });
  add("body-oldstyle-figures", "body { font-variant-numeric: oldstyle-nums }", "old-style figures", find(runs, "1814"),
      [&](const Run& r) {
        // Old-style figures are U+EB00 + digit (FigureBlock.h), UTF-8 EE AC 80..89.
        const bool osf = r.raw.find("\xEE\xAC\x80") != std::string::npos ||
                         r.raw.find("\xEE\xAC\x81") != std::string::npos;
        return std::make_pair(osf, std::string(osf ? "old-style figures" : "lining figures"));
      });
  add("list-marker", "ol { list-style-type: decimal }", "numbered items", find(runs, "Mikeword"), [&](const Run& r) {
    const bool numbered = r.text.compare(0, 2, "2.") == 0;
    return std::make_pair(numbered, std::string(numbered ? "\"2.\" before the item" : "no number: " + r.text.substr(0, 12)));
  });
  add("table-columns", "<td> cells side by side", "one row", find(runs, "Oscarword"), [&](const Run& r) {
    const Run* left = find(runs, "Novemberword");
    const bool ok = left != nullptr && left->baseline == r.baseline && left->x < r.x;
    return std::make_pair(ok, std::string(ok ? "second cell beside the first" : "cells stack"));
  });
  add("table-borders", "table.grid td { border: 1px solid }", "column lines", find(runs, "Oscarword"), [&](const Run& r) {
    const int lines = verticalLines[{r.chapter, r.page}];
    return std::make_pair(lines >= 3, fmt("%.0f vertical lines (expected 3)", lines));
  });
  {
    std::set<std::pair<size_t, uint32_t>> headerPages;
    for (const auto& r : runs) {
      if (r.text.find("Yearword") != std::string::npos) headerPages.insert({r.chapter, r.page});
    }
    const Run* first = find(runs, "Yearword");
    add("table-header-repeats", "thead rows on each page of a long table", "on every page", first, [&](const Run&) {
      const bool ok = headerPages.size() >= 2 || !reader.options().repeatTableHeader;
      return std::make_pair(ok, fmt("header on %.0f pages", static_cast<double>(headerPages.size())));
    });
  }
  add("ligature-ffi", "font ligatures (liga)", "ffi as one glyph", find(runs, "Foxtrotword"), [&](const Run&) {
    bool ffi = false, plain = false;
    for (const auto& r : runs) {
      if (r.text.find("o\xEF\xAC\x83" "ce") != std::string::npos) ffi = true;  // o + U+FB03 + ce
      if (r.text.find("office") != std::string::npos) plain = true;
    }
    return std::make_pair(ffi, std::string(ffi ? "\"office\" uses U+FB03" : (plain ? "\"office\" has no ligature" : "text not found")));
  });
  add("i-em-upright", "i > em { font-style: normal }", "upright", find(runs, "Nestedword"), [&](const Run& r) {
    return std::make_pair((r.flags & StyleItalic) == 0, (r.flags & StyleItalic) ? "italic" : "upright");
  });

  const Run* echo1 = find(runs, "Echoone");
  const Run* echo2 = find(runs, "Echotwo");
  add("verse-no-blank-line", "span + br { display: none }", "line two follows line one directly", echo1,
      [&](const Run& r) {
        if (echo2 == nullptr || lineStep == 0) return std::make_pair(false, std::string("line two not found"));
        // A page break between the lines leaves no gap to measure.
        if (echo2->page != r.page) return std::make_pair(true, std::string("page break before line two"));
        // The line just above verse line two (line one may wrap onto several lines).
        int prev = r.baseline;
        for (const auto& o : runs) {
          if (o.chapter == echo2->chapter && o.page == echo2->page && o.baseline < echo2->baseline &&
              o.baseline > prev) {
            prev = o.baseline;
          }
        }
        const int gap = echo2->baseline - prev;
        return std::make_pair(gap > 0 && gap <= lineStep * 1.3, fmt("gap %.0f px (body line %.0f px)", gap, lineStep));
      });
  add("verse-hanging-indent", "p > span { padding-left: 1em; text-indent: -1em }",
      "wrapped part indented 1 em", find(runs, "Echothree"), [&](const Run& r) {
        const int next = nextBaseline(runs, r);
        if (next < 0) return std::make_pair(false, std::string("no next line"));
        const int contX = leftAtBaseline(runs, r, next);
        return std::make_pair(contX >= r.x + 0.5 * base, fmt("line x = %.0f, continuation x = %.0f", r.x, contX));
      });

  add("verse-regular-weight", "hgroup > p.first-child { font-weight: bold } (hgroup only)", "regular weight",
      echo1, [&](const Run& r) {
        return std::make_pair((r.flags & StyleBold) == 0, (r.flags & StyleBold) ? "bold" : "regular");
      });
  add("blockquote-upright", "blockquote (no font-style in SE CSS)", "upright", echo1, [&](const Run& r) {
    return std::make_pair((r.flags & StyleItalic) == 0, (r.flags & StyleItalic) ? "italic" : "upright");
  });
  add("blockquote-indent", "blockquote { margin-left: 2.5em }", fmt("x >= %.0f", margin + 2 * base), echo1,
      [&](const Run& r) { return std::make_pair(r.x >= margin + 2 * base, fmt("x = %.0f", r.x)); });

  const Run* dear = find(runs, "Golfword");
  add("indent-after-salutation", ".z3998-salutation + p { text-indent: 0 }", "same x as the salutation",
      find(runs, "Hotelword"), [&](const Run& r) {
        if (dear == nullptr) return std::make_pair(false, std::string("salutation not found"));
        const int dx = lineLeft(runs, *dear);
        return std::make_pair(r.x <= dx + 1, fmt("x = %.0f, salutation x = %.0f", r.x, dx));
      });
  add("signature-right", "footer { text-align: right }", "right-aligned", find(runs, "Indiaword"), [&](const Run& r) {
    // The letter is a blockquote with a right margin: the signature ends
    // where the justified letter lines end ("Hotelword" starts one).
    const auto g = lineGaps(reader, runs, r);
    const Run* body = find(runs, "Hotelword");
    const int edge = body != nullptr ? lineGaps(reader, runs, *body).second : 0;
    return std::make_pair(g.first > 8 && std::abs(g.second - edge) <= 4,
                          fmt("space right %.0f px, letter lines %.0f px", g.second, edge));
  });
  {
    const Run* hidden = find(runs, "Probetitle");
    checks.push_back({"titlepage-hidden", "titlepage h1, p { position: absolute; left: -999em }", "title text hidden",
                      hidden == nullptr ? "hidden" : "shown", hidden == nullptr});
  }

  // Report.
  int failed = 0;
  for (const auto& c : checks) failed += c.pass ? 0 : 1;
  mkdir(outDir.c_str(), 0755);
  FILE* md = fopen((outDir + "/results.md").c_str(), "wb");
  printf("%-24s %-6s %s\n", "check", "result", "measured");
  if (md != nullptr) {
    fprintf(md, "| Check | SE rule | Expected | Measured | Result |\n|---|---|---|---|---|\n");
  }
  for (const auto& c : checks) {
    printf("%-24s %-6s %s\n", c.id.c_str(), c.pass ? "pass" : "FAIL", c.measured.c_str());
    if (md != nullptr) {
      fprintf(md, "| `%s` | `%s` | %s | %s | %s |\n", c.id.c_str(), c.seRule.c_str(), c.expected.c_str(),
              c.measured.c_str(), c.pass ? "pass" : "**fail**");
    }
  }
  printf("%zu checks, %d passed, %d failed\n", checks.size(), static_cast<int>(checks.size()) - failed, failed);
  if (md != nullptr) {
    fprintf(md, "\n%zu checks, %d passed, %d failed.\n", checks.size(), static_cast<int>(checks.size()) - failed,
            failed);
    fclose(md);
  }
  return strict ? failed : 0;
}
