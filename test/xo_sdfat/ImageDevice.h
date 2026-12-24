// An SD card in a file, for the tests of SdFat.
#pragma once

#include <SdFat.h>

#include <cstdio>
#include <random>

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
    ++reads;
    if (failsNow()) return false;
    return s + n <= sectors_ && fseeko(file_, static_cast<off_t>(s) * 512, SEEK_SET) == 0 && fread(d, 512, n, file_) == n;
  }
  uint32_t sectorCount() override { return sectors_; }
  bool syncDevice() override { return true; }
  bool writeSector(uint32_t s, const uint8_t* d) override { return writeSectors(s, d, 1); }
  bool writeSectors(uint32_t s, const uint8_t* d, size_t n) override {
    if (failsNow()) return false;
    if (dieAfter == 0) return false;
    if (dieAfter > 0 && --dieAfter == 0) n = random_() % (n + 1);  // the last write is cut at a sector
    return s + n <= sectors_ && fseeko(file_, static_cast<off_t>(s) * 512, SEEK_SET) == 0 && fwrite(d, 512, n, file_) == n;
  }

  uint32_t reads = 0;     // accesses, not sectors
  int32_t dieAfter = -1;  // a loss of power after so many writes; 0: no power
  uint32_t failEvery = 0;  // about one access in so many fails

 private:
  bool failsNow() { return failEvery > 0 && random_() % failEvery == 0; }
  std::minstd_rand random_{7};
  FILE* file_;
  uint32_t sectors_;
};
