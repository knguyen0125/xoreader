// SdFat on a FAT32 image whose table has reserved bits (the high 4 of 32) in
// many entries, as real cards have. Files in many pieces are read, moved in,
// made longer, cut and deleted. Every byte must be right, and no block lost.
//   reserved_bits IMAGE SEED     (the image is made new)
#include <SdFat.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <vector>

class ImageDevice : public FsBlockDeviceInterface {
 public:
  ImageDevice(const char* path, uint32_t sectors) : file_(fopen(path, "w+b")), sectors_(sectors) {
    fseeko(file_, static_cast<off_t>(sectors) * 512 - 1, SEEK_SET);
    fputc(0, file_);
  }
  void end() override {}
  bool isBusy() override { return false; }
  bool readSector(uint32_t s, uint8_t* d) override { return readSectors(s, d, 1); }
  bool readSectors(uint32_t s, uint8_t* d, size_t n) override {
    return s + n <= sectors_ && fseeko(file_, static_cast<off_t>(s) * 512, SEEK_SET) == 0 && fread(d, 512, n, file_) == n;
  }
  uint32_t sectorCount() override { return sectors_; }
  bool syncDevice() override { return true; }
  bool writeSector(uint32_t s, const uint8_t* d) override { return writeSectors(s, d, 1); }
  bool writeSectors(uint32_t s, const uint8_t* d, size_t n) override {
    return s + n <= sectors_ && fseeko(file_, static_cast<off_t>(s) * 512, SEEK_SET) == 0 && fwrite(d, 512, n, file_) == n;
  }

 private:
  FILE* file_;
  uint32_t sectors_;
};

static int faults = 0;
static void fault(const char* what, const std::string& name) {
  if (++faults <= 8) printf("   %s: %s\n", what, name.c_str());
}

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  std::mt19937 random(static_cast<unsigned>(atoi(argv[2])));
  const auto below = [&](uint32_t n) { return static_cast<uint32_t>(random() % n); };
  ImageDevice device(argv[1], 4400000);  // 2.2 GB, sparse: the smallest that is formatted as FAT32
  static uint8_t buffer[512];
  FatFormatter formatter;
  FatVolume volume;
  if (!formatter.format(&device, buffer, nullptr) || !volume.begin(&device) || volume.fatType() != 32) return printf("   no FAT32 image\n"), 2;
  const uint32_t block = volume.bytesPerCluster();
  std::map<std::string, std::vector<uint8_t>> files;

  const auto add = [&](const std::string& name, uint32_t n) {
    std::vector<uint8_t>& want = files[name];
    std::vector<uint8_t> more(n);
    for (uint8_t& b : more) b = static_cast<uint8_t>(random());
    FatFile f;
    if (!f.open(&volume, name.c_str(), O_RDWR | O_CREAT | O_AT_END)) return fault("does not open for writing", name);
    if (f.write(more.data(), n) != n || !f.close()) fault("cannot be made longer", name);
    want.insert(want.end(), more.begin(), more.end());
  };
  const auto bits = [&] {  // in both copies of the table
    volume.cacheClear();
    const uint32_t start = volume.fatStartSector(), size = volume.sectorsPerFat();
    for (uint32_t s = 0; s < 40 && s < size; ++s) {
      device.readSector(start + s, buffer);
      for (int k = s == 0 ? 3 : 0; k < 128; ++k) {
        if (below(4) == 0) buffer[k * 4 + 3] = static_cast<uint8_t>((buffer[k * 4 + 3] & 0x0F) | below(16) << 4);
      }
      for (uint32_t copy = 0; copy < volume.fatCount(); ++copy) device.writeSector(start + copy * size + s, buffer);
    }
  };
  const auto check = [&] {
    volume.cacheClear();
    for (const auto& [name, want] : files) {
      FatFile f;
      if (!f.open(&volume, name.c_str(), O_RDONLY)) {
        fault("does not open", name);
        continue;
      }
      if (f.fileSize() != want.size()) fault("has another size", name);
      if (below(2) == 0) f.contiguousRange(nullptr, nullptr);  // as the reader does for fonts
      std::vector<uint8_t> got(want.size() + 1);
      if (f.read(got.data(), got.size()) != static_cast<int>(want.size()) || !std::equal(want.begin(), want.end(), got.begin())) fault("has other bytes", name);
      for (int k = 0; k < 20 && !want.empty(); ++k) {
        const uint32_t at = below(static_cast<uint32_t>(want.size()));
        if (!f.seekSet(at) || f.read() != want[at]) {
          fault("has another byte after a seek", name);
          break;
        }
      }
      f.close();
    }
  };
  const auto used = [&] {  // blocks that are not free
    volume.cacheClear();
    uint32_t n = 0;
    for (uint32_t s = 0; s < volume.sectorsPerFat(); ++s) {
      device.readSector(volume.fatStartSector() + s, buffer);
      for (int k = s == 0 ? 2 : 0; k < 128; ++k) n += (buffer[k * 4] | buffer[k * 4 + 1] | buffer[k * 4 + 2] | (buffer[k * 4 + 3] & 0x0F)) != 0;
    }
    return n;
  };

  for (int k = 0; k < 24; ++k) files["file" + std::to_string(k) + ".bin"];
  const auto anyFile = [&] { return std::next(files.begin(), below(static_cast<uint32_t>(files.size())))->first; };
  for (int k = 0; k < 160; ++k) add(anyFile(), 1 + below(block * 6));  // in turn: the files get many pieces
  check();
  if (faults > 0) return printf("   the test itself is wrong\n"), 2;
  for (int round = 0; round < 6; ++round) {
    bits();
    check();
    for (int k = 0; k < 30; ++k) {
      const std::string name = anyFile();
      const uint32_t kind = below(5);
      if (kind == 0) {
        FatFile f;
        if (!f.open(&volume, name.c_str(), O_RDWR) || !f.remove()) fault("cannot be deleted", name);
        files.erase(name);
        add(name, 1 + below(block * 9));
      } else if (kind == 1 && !files[name].empty()) {
        const uint32_t n = below(static_cast<uint32_t>(files[name].size()));
        FatFile f;
        if (!f.open(&volume, name.c_str(), O_RDWR) || !f.truncate(n) || !f.close()) fault("cannot be cut", name);
        files[name].resize(n);
      } else {
        add(name, 1 + below(block * 5));
      }
    }
    check();
    uint32_t want = 1;  // the root folder
    for (const auto& [name, bytes] : files) want += (static_cast<uint32_t>(bytes.size()) + block - 1) / block;
    if (const uint32_t n = used(); n != want) fault("blocks lost or used two times", std::to_string(n) + " in use, " + std::to_string(want) + " needed");
    if (faults > 0) break;
  }
  printf("   seed %s: %zu files, %d faults\n", argv[2], files.size(), faults);
  return faults > 0;
}
