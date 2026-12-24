// How SdFat looks for free space on a FAT32 card: few reads after a start,
// each free block found on a nearly full card, any hint in the FSInfo sector,
// and a card that reports errors.
//   free_space IMAGE SEED
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "ImageDevice.h"

static int faults = 0;
static void fault(const char* what, uint32_t a = 0, uint32_t b = 0) {
  if (++faults <= 8) printf("   %s (%u, %u)\n", what, a, b);
}
static uint8_t buffer[512];
static uint32_t rd(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }
static void wr(uint8_t* p, uint32_t v) {
  for (int k = 0; k < 4; ++k) p[k] = static_cast<uint8_t>(v >> 8 * k);
}

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  std::mt19937 random(static_cast<unsigned>(atoi(argv[2])) * 7919u);
  const auto below = [&](uint32_t n) { return static_cast<uint32_t>(random() % n); };
  ImageDevice device(argv[1], 4400000);
  FatFormatter formatter;
  if (!formatter.format(&device, buffer, nullptr)) return printf("   no image\n"), 2;
  FatVolume volume;
  if (!volume.begin(&device) || volume.fatType() != 32) return printf("   no FAT32 image\n"), 2;
  const uint32_t block = volume.bytesPerCluster(), blocks = volume.clusterCount(), table = volume.fatStartSector(), size = volume.sectorsPerFat();
  device.readSector(0, buffer);  // with or without a partition table
  uint32_t start = 0;
  if (rd(buffer + 82) != rd(reinterpret_cast<const uint8_t*>("FAT3"))) {
    start = rd(buffer + 446 + 8);
    device.readSector(start, buffer);
  }
  const uint32_t info = start + (buffer[48] | buffer[49] << 8);

  // Entries of the table, in both copies. Blocks "in use" belong to no file.
  const auto mark = [&](auto used) {
    volume.cacheClear();
    for (uint32_t s = 0; s < size; ++s) {
      device.readSector(table + s, buffer);
      bool changed = false;
      for (uint32_t k = 0; k < 128; ++k) {
        const uint32_t n = s * 128 + k, was = rd(buffer + k * 4) & 0x0FFFFFFF;
        if (n < 3 || n > blocks + 1 || (was != 0 && was != 0x0FFFFFF7)) continue;
        const uint32_t now = used(n) ? 0x0FFFFFF7 : 0;
        if (now != was) wr(buffer + k * 4, now), changed = true;
      }
      if (!changed) continue;
      device.writeSector(table + s, buffer);
      device.writeSector(table + size + s, buffer);
    }
  };
  const auto hint = [&](uint32_t value, bool broken = false) {
    volume.cacheClear();
    device.readSector(info, buffer);
    wr(buffer, broken ? 0x12345678 : 0x41615252);
    wr(buffer + 484, 0x61417272);
    wr(buffer + 492, value);
    wr(buffer + 508, 0xAA550000);
    device.writeSector(info, buffer);
  };
  const auto mount = [&] {
    volume.cacheClear();
    if (!volume.begin(&device)) fault("does not mount");
  };
  std::map<std::string, std::vector<uint8_t>> files;
  int number = 0;
  const auto write = [&](uint32_t n) {  // a new file; how many bytes went in
    const std::string name = "f" + std::to_string(number++) + ".bin";
    std::vector<uint8_t> data(n);
    for (uint8_t& b : data) b = static_cast<uint8_t>(random());
    FatFile f;
    if (!f.open(&volume, name.c_str(), O_RDWR | O_CREAT)) return 0u;
    uint32_t done = 0;
    while (done < n) {
      const uint32_t part = n - done < block ? n - done : block;
      if (f.write(data.data() + done, part) != part) break;
      done += part;
    }
    f.close();
    data.resize(done);
    files[name] = data;
    return done;
  };
  const auto check = [&](const char* when) {
    volume.cacheClear();
    for (const auto& [name, want] : files) {
      FatFile f;
      std::vector<uint8_t> got(want.size() + 1);
      if (!f.open(&volume, name.c_str(), O_RDONLY) || f.read(got.data(), got.size()) != static_cast<int>(want.size()) ||
          memcmp(got.data(), want.data(), want.size()) != 0) {
        fault(when, static_cast<uint32_t>(want.size()));
      }
      f.close();
    }
  };

  // 1. Three quarters of the card are in use, and there is no hint yet.
  const uint32_t full = blocks / 4 * 3;
  mark([&](uint32_t n) { return n < full; });
  hint(0xFFFFFFFF);
  mount();
  device.reads = 0;
  write(1000);
  const uint32_t first = device.reads;
  if (first > full / 128 / 8 + 40) fault("too many reads for the first new file", first, full / 128);
  write(block * 5000);  // the hint moves on
  mount();
  device.reads = 0;
  write(1000);
  const uint32_t second = device.reads;
  if (second > 60) fault("too many reads after a start", second);
  FatFile f;  // a deletion near the start of the card costs nothing later
  mark([&](uint32_t n) { return n >= 10 && n < full; });
  if (!f.open(&volume, "f0.bin", O_RDWR) || !f.remove()) fault("cannot be deleted");
  files.erase("f0.bin");
  device.reads = 0;
  write(block * 20);
  if (device.reads > 80) fault("too many reads after a deletion", device.reads);
  check("has other bytes");

  // 2. Any hint: each file is right.
  for (const uint32_t h : {0u, 1u, 2u, 3u, full, blocks, blocks + 1, blocks + 2, 0x0FFFFFFFu, 0xFFFFFFFFu, below(blocks), below(blocks)}) {
    hint(h, below(4) == 0);
    mount();
    if (write(block * 3 + 5) != block * 3 + 5) fault("does not find space with the hint", h);
  }
  check("has other bytes after a hint");

  // 3. Some hundred free blocks in random places: all must be found, also
  // those before the start of the search, and again after deletions.
  std::map<uint32_t, bool> open;
  const uint32_t left = 200 + below(200);
  while (open.size() < left) open[3 + below(blocks - 2)] = true;
  mark([&](uint32_t n) { return open.count(n) == 0; });
  const auto freeBlocks = [&] {
    volume.cacheClear();
    uint32_t n = 0;
    for (uint32_t s = 0; s < size; ++s) {
      device.readSector(table + s, buffer);
      for (uint32_t k = 0; k < 128; ++k) n += s * 128 + k >= 2 && s * 128 + k <= blocks + 1 && (rd(buffer + k * 4) & 0x0FFFFFFF) == 0;
    }
    return n;
  };
  hint(below(blocks));
  mount();
  for (int round = 0; round < 4; ++round) {
    while (write(block * (1 + below(30))) > 0) {
    }
    if (const uint32_t n = freeBlocks(); n != 0) fault("free blocks are not found on a full card", n, left);
    check("has other bytes on a full card");
    for (int k = 0; k < 12 && files.size() > 4; ++k) {
      const auto it = std::next(files.begin(), below(static_cast<uint32_t>(files.size())));
      FatFile gone;
      if (!gone.open(&volume, it->first.c_str(), O_RDWR) || !gone.remove()) fault("cannot be deleted on a full card");
      files.erase(it);
    }
  }
  check("has other bytes after deletions");

  // 4. The card reports errors. Files that were complete before stay right.
  mark([&](uint32_t n) { return n < full; });
  mount();
  const auto before = files;
  for (int round = 0; round < 40; ++round) {
    device.failEvery = 3 + below(60);
    for (int k = 0; k < 5; ++k) write(block * (1 + below(6)));
    device.failEvery = 0;
    volume.cacheClear();
    mount();
  }
  files = before;
  check("has other bytes after errors of the card");

  printf("   seed %s: %u reads for the first new file (%u sectors of the table in use), %u after a start, %d faults\n", argv[2], first, full / 128, second, faults);
  return faults > 0;
}
