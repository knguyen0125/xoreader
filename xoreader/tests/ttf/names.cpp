// The names of font files (engine/ttf/TtfNames.h).
#include "TtfNames.h"

#include <cstdio>

int main() {
  struct {
    const char *file, *family;
    int style, weight;
  } cases[] = {{"Bitter-Regular.ttf", "Bitter", 0, 400},
               {"Bitter-Bold.ttf", "Bitter", 1, 700},
               {"Bitter-BoldItalic.TTF", "Bitter", 3, 700},
               {"Bitter-Italic[wght].ttf", "Bitter", 2, 400},
               {"Bitter[wght].ttf", "Bitter", 0, 400},
               {"Bitter-VariableFont_wght.ttf", "Bitter", 0, 400},
               {"Bitter-Italic-VariableFont_wght.ttf", "Bitter", 2, 400},
               {"NotoSerif-VariableFont_wdth,wght.ttf", "NotoSerif", 0, 400},
               {"Noto Serif Semi Bold Italic.otf", "Noto Serif", 3, 600},
               {"Literata-ExtraBold.ttf", "Literata", 1, 800},
               {"Literata-SemiBoldItalic.ttf", "Literata", 3, 600},
               {"Literata-Light.ttf", "Literata", 0, 300},
               {"Literata-Medium.ttf", "Literata", 0, 500},
               {"Literata-ExtraLight.ttf", "Literata", 0, 200},
               {"Literata_Black.ttf", "Literata", 1, 900},
               {"LXGWWenKai-Regular.ttf", "LXGWWenKai", 0, 400},
               {"NotoSansCJKtc-Regular.otf", "NotoSansCJKtc", 0, 400},
               {"DejaVuSans-BoldOblique.ttf", "DejaVuSans", 3, 700},
               {"GeorgiaBold.ttf", "Georgia", 1, 700},
               {"Bookerly.ttf", "Bookerly", 0, 400},
               {"Bold.ttf", "Bold", 1, 700},
               {"Italic.ttf", "Italic", 2, 400},
               {"Regular.ttf", "Regular", 0, 400},
               {"Wasteland.ttf", "Wasteland", 0, 400},
               {"Moonlight.ttf", "Moonlight", 0, 400},
               {"Macbook.ttf", "Macbook", 0, 400},
               {"CenturySchoolBook.ttf", "CenturySchool", 0, 400},
               {"SourceSerif4-It.otf", "SourceSerif4", 2, 400},
               {"SourceSerif4-BoldIt.otf", "SourceSerif4", 3, 700},
               {"SourceSerif4-SemiboldIt.otf", "SourceSerif4", 3, 600},
               {"Bandit.otf", "Bandit", 0, 400},
               {"-.ttf", "-", 0, 400},
               {"NotoSerif-Regular-Fallback.ttf", "NotoSerif", 0, 400}};
  int bad = 0;
  for (const auto& c : cases) {
    xo::TtfName n;
    const bool ok = xo::ttfName(c.file, &n) && n.family == c.family && n.style == c.style && n.weight == c.weight;
    if (!ok) ++bad, printf("   %s: family %s, style %d, weight %d\n", c.file, n.family.c_str(), n.style, n.weight);
  }
  xo::TtfName n;
  for (const char* file : {"._Bitter.ttf", ".ttf", "Bitter.woff2", "Bitter", "", "_x.ttf"}) {
    if (xo::ttfName(file, &n)) ++bad, printf("   %s is no font\n", file);
  }
  printf("   names of font files: %d cases, %d wrong\n", static_cast<int>(sizeof(cases) / sizeof(cases[0])) + 6, bad);
  return bad != 0;
}
