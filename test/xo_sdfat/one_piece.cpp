// XoOnePiece.h on FAT32 images: files in many pieces get one piece, and a loss
// of power at any write leaves each file complete and the table right.
//   one_piece IMAGE SEED
#include <map>
#include <string>
#include <vector>

#include "ImageDevice.h"  // before XoOnePiece.h: the names of the open modes
//
#include "../../src/activities/reader/XoOnePiece.h"

static int faults = 0;
static void fault(const char* what, uint32_t a = 0, uint32_t b = 0, const char* name = "") {
  if (++faults <= 8) printf("   %s %s (%u, %u)\n", what, name, a, b);
}

// The names of HalStorage and HalFile.
struct Card {
  struct File : FatFile {
    uint32_t modificationTime() {
      uint16_t date = 0, time = 0;
      getModifyDateTime(&date, &time);
      return static_cast<uint32_t>(date) << 16 | time;
    }
    bool markContiguous() { return contiguousRange(nullptr, nullptr); }
    explicit operator bool() const { return isOpen(); }
    bool preAllocate(uint32_t n) {
      ++asked;
      return !full && FatFile::preAllocate(n);
    }
    static inline bool full = false;  // no space in one piece
    static inline int asked = 0;
  };
  FatVolume* volume;
  File open(const char* path, int flags) {
    File f;
    f.open(volume, path, flags);
    return f;
  }
  bool exists(const char* path) { return volume->exists(path); }
  bool remove(const char* path) { return volume->remove(path); }
};
using OnePiece = XoOnePiece<Card>;

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  std::mt19937 random(static_cast<unsigned>(atoi(argv[2])) * 104729u);
  const auto below = [&](uint32_t n) { return static_cast<uint32_t>(random() % n); };
  ImageDevice device(argv[1], 4400000);
  static uint8_t sector[512], buffer[48000];
  FatFormatter formatter;
  FatVolume volume;
  if (!formatter.format(&device, sector, nullptr) || !volume.begin(&device) || volume.fatType() != 32) return printf("   no image\n"), 2;
  const uint32_t block = volume.bytesPerCluster(), table = volume.fatStartSector(), blocks = volume.clusterCount();
  Card card{&volume};
  std::map<std::string, std::vector<uint8_t>> files;
  volume.mkdir("/.crosspoint/xo", true);
  volume.mkdir("/fonts/Family", true);
  const auto grow = [&](const std::string& name, uint32_t n) {
    auto f = card.open(name.c_str(), O_RDWR | O_CREAT | O_APPEND);
    std::vector<uint8_t> part(n);
    for (uint8_t& b : part) b = static_cast<uint8_t>(random());
    if (f.write(part.data(), n) != n) fault("cannot make a file");
    f.close();
    auto& all = files[name];
    all.insert(all.end(), part.begin(), part.end());
  };
  // Files that grow in turn, so all are in many pieces.
  const std::vector<std::string> fonts = {"/fonts/Family/Family-Name_10.cpfont", "/fonts/Family/Family-Name_12.cpfont", "/fonts/Family/a.words"};
  const int rounds = 6 + below(20);
  for (int k = 0; k < rounds; ++k) {
    for (const auto& name : fonts) grow(name, k + 1 < rounds ? block * (1 + below(3)) : 1 + below(block * 3));
    grow("/other" + std::to_string(k) + ".bin", 1 + below(block * 2));
  }

  std::vector<uint32_t> fat(blocks + 2 + 127);
  // Each file has its bytes and blocks of its own; how many blocks have no file.
  const auto check = [&](const char* when, uint32_t at) {
    std::map<uint32_t, std::string> owner;
    volume.cacheClear();
    for (uint32_t s = 0; s * 128 < blocks + 2; ++s) device.readSector(table + s, reinterpret_cast<uint8_t*>(fat.data() + s * 128));
    const auto walk = [&](const std::string& name) {
      auto f = card.open(name.c_str(), O_RDONLY);
      if (!f) return;
      uint32_t left = (static_cast<uint32_t>(f.fileSize()) + block - 1) / block, c = f.firstCluster();
      for (; left > 0 && c >= 2 && c < blocks + 2; --left, c = fat[c] & 0x0FFFFFFF) {
        if (!owner.emplace(c, name).second) return fault(when, at, c, (name + " shares with " + owner[c]).c_str());
      }
      if (left != 0) fault("a chain has a wrong length", c, left, (std::string(when) + " " + name).c_str());
    };
    for (const auto& [name, want] : files) {
      auto f = card.open(name.c_str(), O_RDONLY);
      std::vector<uint8_t> got(want.size() + 1);
      if (!f || f.read(got.data(), got.size()) != static_cast<int>(want.size()) || memcmp(got.data(), want.data(), want.size()) != 0) {
        fault(when, at, static_cast<uint32_t>(want.size()), name.c_str());
      }
      f.close();
      walk(name);
    }
    // A copy whose deletion did not end has blocks of others: nobody uses it.
    walk("/.crosspoint/xo/piece.bin");
    uint32_t lost = 0;
    for (uint32_t c = 2; c < blocks + 2; ++c) lost += fat[c] != 0 && owner.count(c) == 0;
    return static_cast<void>(at), lost;
  };
  const auto pieces = [&] {
    int n = 0;
    for (const auto& name : fonts) {
      auto f = card.open(name.c_str(), O_RDONLY);
      n += !f.markContiguous();
    }
    return n;
  };
  if (pieces() != 3) fault("the files are not in pieces");
  const uint32_t folders = check("wrong before the start", 0);

  // A start of the device, then some minutes of reading.
  const auto session = [&](uint32_t patience) {
    volume.cacheClear();
    if (!volume.begin(&device)) return false;
    OnePiece work(card);
    work.atStart();
    bool all = true;
    for (const auto& name : fonts) {
      auto f = card.open(name.c_str(), O_RDONLY);
      const bool whole = f && f.markContiguous();
      f.close();
      if (whole) continue;
      auto result = OnePiece::Result::Stopped;
      for (int k = 0; k < 400 && result == OnePiece::Result::Stopped; ++k) {
        uint32_t steps = 0;
        const uint32_t limit = below(patience);
        result = work.copy(name, buffer, sizeof(buffer) - below(3) * 7000, [&] { return steps++ > limit; });
      }
      all = all && result == OnePiece::Result::Done;
    }
    return all;
  };

  // 1. Power goes away at each write in turn, and the work goes on each time.
  uint32_t cuts = 0, lost = 0, done = 0;
  for (uint32_t cut = 0; cut < 300; ++cut) {
    if (pieces() == 0) {  // new files in many pieces
      ++done;
      for (const auto& name : fonts) {
        volume.remove(name.c_str());
        files.erase(name);
      }
      for (int k = 0; k < 5; ++k) {
        for (const auto& name : fonts) grow(name, k < 4 ? block * (1 + below(2)) : 1 + below(block * 2));
      }
    }
    device.dieAfter = 1 + below(cut % 2 == 0 ? 12 : 60);
    session(20);
    const bool died = device.dieAfter == 0;
    volume.~FatVolume();  // what was only in memory is gone
    new (&volume) FatVolume();
    device.dieAfter = -1;
    if (!volume.begin(&device)) return printf("   does not mount after cut %u\n", cut), 1;
    lost = check("wrong after a loss of power", cut) - folders;
    if (below(2) == 0) grow("/early" + std::to_string(cut) + ".bin", 1 + below(block * 9));  // before the work goes on
    {
      OnePiece work(card);
      work.atStart();
      check("wrong after the next start", cut);
    }
    if (below(3) == 0) grow("/new" + std::to_string(cut) + ".bin", 1 + below(block * 4));
    if (died) ++cuts;
  }
  for (int k = 0; k < 6 && pieces() > 0; ++k) session(50);
  if (const int n = pieces(); n != 0) fault("files are still in pieces", n);
  check("wrong at the end", 0);

  // 2. A font gets a new version while its copy waits: the new one stays.
  for (int k = 0; k < 8; ++k) {
    const std::string& name = fonts[below(3)];
    volume.remove(name.c_str());
    files.erase(name);
    for (int part = 0; part < 6; ++part) grow(name, block * (1 + below(2))), grow("/gap" + std::to_string(k) + ".bin", block);
    OnePiece work(card);
    if (below(2) == 0) work.copy(name, buffer, sizeof(buffer), [n = below(8)]() mutable { return n-- == 0; });
    else work.copy(name, buffer, sizeof(buffer), [] { return false; });
    const uint32_t size = static_cast<uint32_t>(files[name].size());
    const bool inPlace = below(3) == 0;
    if (inPlace) {  // other bytes in the same blocks
      for (uint8_t& b : files[name]) b = static_cast<uint8_t>(random());
      auto f = card.open(name.c_str(), O_RDWR);
      f.write(files[name].data(), size);
      f.timestamp(T_WRITE, 2026, 1 + k, 2, 3, 4, 6);
    } else if (below(4) > 0) {
      volume.remove(name.c_str());
      files.erase(name);
      if (below(3) > 0) grow(name, below(2) == 0 ? size : size + 5);  // the same length, in the same place
      if (files.count(name)) {  // the clock of the X4 gives each file its own time
        auto f = card.open(name.c_str(), O_RDWR);
        f.timestamp(T_WRITE, 2026, 1 + k, 2, 3, 4, 6);
      }
    }
    volume.cacheClear();
    volume.begin(&device);
    work.atStart();
    check("wrong after a new version", k);
    if (!files.count(name)) grow(name, block * 3);
  }

  // 3. The card reports errors: no file changes, and nothing is shared.
  for (int k = 0; k < 40; ++k) {
    device.failEvery = 20 + below(200);
    session(30);
    volume.~FatVolume();
    new (&volume) FatVolume();
    device.failEvery = 0;
    volume.begin(&device);
    check("wrong after errors of the card", k);
  }
  for (int k = 0; k < 4; ++k) session(50), check("wrong after the errors", k);

  // 4. No space in one piece: the file stays, and nobody asks again.
  volume.remove(fonts[0].c_str());
  files.erase(fonts[0]);
  for (int k = 0; k < 4; ++k) grow(fonts[0], block), grow("/last.bin", block);
  Card::File::full = true;
  Card::File::asked = 0;
  for (int k = 0; k < 5; ++k) {
    OnePiece work(card);
    if (work.copy(fonts[0], buffer, sizeof(buffer), [] { return false; }) != OnePiece::Result::CannotDo) fault("a full card is no reason to stop");
    work.atStart();
  }
  if (Card::File::asked != 1) fault("looks for space again", Card::File::asked);
  check("wrong after a full card", 0);
  printf("   seed %s: %u losses of power, %u times three files in one piece, %u of %u blocks lost by them, %d faults\n", argv[2], cuts, done, lost, blocks, faults);
  return faults > 0;
}
