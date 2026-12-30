#pragma once

// XOReader: the list of the font families on the card, in one small file
// (/.crosspoint/xo/fontlist.bin). A look into each folder takes 15 ms for a family
// at each start. The list is good as long as the names in the font folders are the
// same: Print makes a number of them. No storage here, so the host can test it
// (test/xo_fontlist).

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace xo {

class FontList {
 public:
  static constexpr uint32_t kMagic = 0x4C464F58;  // "XOFL"
  static constexpr uint32_t kVersion = 1;         // raise it when the rules for a family change
  static constexpr uint32_t kMostBytes = 20 * 1024;
  static constexpr uint32_t kMostFamilies = 128;
  static constexpr uint32_t kMostName = 127;

  struct Family {
    std::string name;
    uint8_t root = 0;    // 0: the hidden folder, 1: the visible one
    bool loose = false;  // files in the root, without a folder
  };

  // A number of all names in the font folders, in their sequence on the card.
  class Print {
   public:
    void root(uint8_t which) { byte(0xF0 + which); }
    void entry(const char* name, bool folder, uint32_t bytes) {
      for (; *name != 0; ++name) byte(static_cast<uint8_t>(*name));
      byte(0);
      byte(folder ? 1 : 0);
      if (!folder) number(bytes);
    }
    uint32_t value() const { return h_; }

   private:
    void byte(uint8_t b) { h_ = (h_ ^ b) * 16777619u; }
    void number(uint32_t n) {
      for (int i = 0; i < 4; ++i) byte(static_cast<uint8_t>(n >> (8 * i)));
    }
    uint32_t h_ = 2166136261u;
  };

  // Empty: too large for a list.
  static std::string write(const std::vector<Family>& families, uint32_t print) {
    if (families.size() > kMostFamilies) return {};
    std::string out(kHead, 0);
    for (const Family& f : families) {
      if (f.name.empty() || f.name.size() > kMostName || f.root > 1) return {};
      out += static_cast<char>(f.root | (f.loose ? 2 : 0));
      out += static_cast<char>(f.name.size());
      out += f.name;
    }
    if (out.size() > kMostBytes) return {};
    put(out, 0, kMagic), put(out, 4, kVersion), put(out, 8, print), put(out, 12, static_cast<uint32_t>(families.size()));
    put(out, 16, sum(out));
    return out;
  }

  // False: another set of names, or a file that is not complete.
  static bool read(const std::string& in, uint32_t print, std::vector<Family>* families) {
    families->clear();
    if (in.size() < kHead || in.size() > kMostBytes || get(in, 0) != kMagic || get(in, 4) != kVersion || get(in, 8) != print ||
        get(in, 12) > kMostFamilies || get(in, 16) != sum(in)) {
      return false;
    }
    const uint32_t count = get(in, 12);
    families->reserve(count);
    size_t at = kHead;
    for (uint32_t i = 0; i < count; ++i) {
      if (at + 2 > in.size()) break;
      const uint8_t flags = static_cast<uint8_t>(in[at]), length = static_cast<uint8_t>(in[at + 1]);
      if (flags > 3 || length == 0 || length > kMostName || at + 2 + length > in.size()) break;
      families->push_back({in.substr(at + 2, length), static_cast<uint8_t>(flags & 1), (flags & 2) != 0});
      at += 2u + length;
    }
    if (families->size() == count && at == in.size()) return true;
    families->clear();
    return false;
  }

 private:
  static constexpr uint32_t kHead = 20;
  static void put(std::string& s, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) s[at + i] = static_cast<char>(v >> (8 * i));
  }
  static uint32_t get(const std::string& s, size_t at) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(static_cast<uint8_t>(s[at + i])) << (8 * i);
    return v;
  }
  // Of everything but its own place.
  static uint32_t sum(const std::string& s) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < s.size(); ++i) {
      if (i < 16 || i >= kHead) h = (h ^ static_cast<uint8_t>(s[i])) * 16777619u;
    }
    return h;
  }
};

}  // namespace xo
