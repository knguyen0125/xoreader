#pragma once

// Rewrites a file that lies in many pieces on the card into one piece.
//
// Font files that were copied into the gaps of deleted files are slow: SdFat
// walks along the chain of blocks for each seek. The work has two parts:
//
//   copy()     While a book is open and nothing else is to do. It makes a copy
//              in one piece and compares each byte. It stops at any moment and
//              goes on later, also after a restart.
//   atStart()  At the next start, before any file is open: the entry of the
//              file in its folder gets the blocks of the copy. This is one
//              write of one sector, so the file is always complete, also when
//              the power goes away in the middle. Then the old blocks go.
//
// Only for FAT32. The class is a template, so that test/xo_sdfat runs it on an
// image of a card. A record of 512 bytes for each file says how far the work is.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>

template <typename Disk>
class XoOnePiece {
 public:
  using File = typename Disk::File;
  enum class Result { Stopped, Done, CannotDo };

  static constexpr int kFiles = 4;  // waiting for a restart at the same time
  static constexpr uint32_t kSaveEach = 2 * 1024 * 1024;

  explicit XoOnePiece(Disk& disk) : disk_(disk) {}

  // Done: the copy waits for the next start. CannotDo: do not ask again for
  // this file (no space in one piece, or the card gives wrong bytes).
  Result copy(const std::string& path, uint8_t* buffer, uint32_t bufferSize, const std::function<bool()>& stop) {
    Record r;
    int slot = -1, empty = -1;
    for (int k = kFiles - 1; k >= 0; --k) {
      Record other;
      if (!load(k, &other)) empty = k;
      else if (path == other.path) slot = k, r = other;
    }
    File from = disk_.open(path.c_str(), O_RDONLY);
    if (!from) return Result::CannotDo;
    const uint32_t size = static_cast<uint32_t>(from.fileSize());
    bufferSize = bufferSize >= 32768 ? 32768 : bufferSize / 1024 * 1024;
    // The exchange at the start did not end (an error of the card): the next start does it.
    if (bufferSize == 0 || (slot >= 0 && (r.phase == kDeleting || (r.phase == kReady && r.oldFirst != from.firstCluster() &&
                                                                   r.newFirst == from.firstCluster())))) {
      return Result::CannotDo;
    }
    if (slot >= 0 && (r.size != size || r.time != from.modificationTime() || r.oldFirst != from.firstCluster())) {
      forget(slot, r, false);  // another file has this name now
      empty = slot;
      slot = -1;
    }
    if (slot >= 0 && r.phase == kReady) return Result::Done;
    if (slot >= 0 && r.phase == kCannot) return Result::CannotDo;
    if (slot < 0) {
      if (empty < 0 || size == 0 || path.size() >= sizeof(r.path) || from.firstCluster() == 0) return Result::CannotDo;
      slot = empty;
      r = Record();
      memcpy(r.path, path.c_str(), path.size());
      r.size = size;
      r.time = from.modificationTime();
      r.oldFirst = from.firstCluster();
      // A copy without a record: a deletion that did not end.
      if (!removeCopy(slot, true) || !save(slot, r)) return Result::CannotDo;
      File to = disk_.open(copyName(slot).c_str(), O_RDWR | O_CREAT);
      if (!to || !to.preAllocate(size) || to.firstCluster() == 0) {
        if (to) to.close();
        return cannot(slot, r);
      }
      r.newFirst = to.firstCluster();
      to.close();
      if (!save(slot, r)) return cannot(slot, r);
    }

    File to = disk_.open(copyName(slot).c_str(), O_RDWR);
    if (!to || static_cast<uint32_t>(to.fileSize()) != size || to.firstCluster() != r.newFirst) {
      if (to) to.close();
      forget(slot, r, false);  // the copy is not ours any more: start again, next time
      return Result::Stopped;
    }
    to.markContiguous();
    uint32_t saved = r.done;
    if (!from.seekSet(r.done) || !to.seekSet(r.done)) return cannot(slot, r);
    while (r.phase == kCopying) {
      if (r.done == size) {
        to.flush();
        r.phase = kComparing;
        r.done = saved = 0;
        if (!save(slot, r) || !from.seekSet(0) || !to.seekSet(0)) return cannot(slot, r);
        break;
      }
      if (stop()) return pause(slot, r, to, saved);
      const uint32_t n = size - r.done < bufferSize ? size - r.done : bufferSize;
      if (!read(from, buffer, n) || to.write(buffer, n) != n) return cannot(slot, r);
      r.done += n;
      if (r.done - saved >= kSaveEach) {
        to.flush();
        if (!save(slot, r)) return cannot(slot, r);
        saved = r.done;
      }
    }
    const uint32_t half = bufferSize / 2;
    while (r.done < size) {
      if (stop()) return pause(slot, r, to, saved);
      const uint32_t n = size - r.done < half ? size - r.done : half;
      if (!read(from, buffer, n) || !read(to, buffer + half, n) || memcmp(buffer, buffer + half, n) != 0) {
        to.close();
        return cannot(slot, r);
      }
      r.done += n;
    }
    to.close();
    r.phase = kReady;
    return save(slot, r) ? Result::Done : cannot(slot, r);
  }

  // Before a font file is open. True: a file is in one piece now.
  bool atStart() {
    bool any = false;
    if (!disk_.exists(kRecords)) return false;
    for (int k = 0; k < kFiles; ++k) {
      Record r;
      if (!load(k, &r)) continue;
      File file = disk_.open(r.path, O_RDWR);
      const uint32_t first = file ? file.firstCluster() : 0;
      const bool same = file && static_cast<uint32_t>(file.fileSize()) == r.size;
      if (r.phase == kDeleting) {
        if (file) file.close();
        forget(k, r, true);
        continue;
      }
      if (!same || (first == r.oldFirst ? file.modificationTime() != r.time : r.phase != kReady || first != r.newFirst)) {
        if (file) file.close();
        // When the file has the blocks of the copy, both names have them.
        forget(k, r, first != 0 && first == r.newFirst);
        continue;
      }
      if (r.phase != kReady) {
        file.close();
        continue;  // copy() goes on with it
      }
      File copy = disk_.open(copyName(k).c_str(), O_RDWR);
      const uint32_t copyFirst = copy ? copy.firstCluster() : 0;
      const bool fits = copy && static_cast<uint32_t>(copy.fileSize()) == r.size && (copyFirst == r.newFirst || copyFirst == r.oldFirst);
      if (!fits || (first == r.oldFirst && copyFirst != r.newFirst)) {
        if (copy) copy.close();
        file.close();
        forget(k, r, true);
        continue;
      }
      bool ok = first == r.newFirst || file.setFirstCluster(r.newFirst);
      file.close();
      ok = ok && (copyFirst == r.oldFirst || copy.setFirstCluster(r.oldFirst));
      copy.close();
      if (!ok) continue;  // the next start goes on
      any = true;
      r.phase = kDeleting;
      if (!save(k, r)) continue;
      if (disk_.remove(copyName(k).c_str())) clear(k);
    }
    return any;
  }

 private:
  enum Phase : uint32_t { kNone = 0, kCopying, kComparing, kReady, kDeleting, kCannot };
  struct Record {
    uint32_t magic = 0x31504F58;  // "XOP1"
    uint32_t phase = kCopying;
    uint32_t done = 0;
    uint32_t size = 0, time = 0;
    uint32_t oldFirst = 0, newFirst = 0;  // the first blocks of the file and of the copy
    char path[476] = {};
    uint32_t sum = 0;
    uint32_t pad = 0;
  };
  static_assert(sizeof(Record) == 512, "one sector: a record is written completely or not at all");
  static constexpr const char* kRecords = "/.crosspoint/xo/piece.bin";

  static std::string copyName(int slot) { return std::string("/.crosspoint/xo/piece") + static_cast<char>('0' + slot) + ".new"; }
  static uint32_t sumOf(const Record& r) {
    uint32_t h = 2166136261u;
    const auto* p = reinterpret_cast<const uint8_t*>(&r);
    for (size_t k = 0; k < offsetof(Record, sum); ++k) h = (h ^ p[k]) * 16777619u;
    return h;
  }
  static bool read(File& f, uint8_t* to, uint32_t n) { return f.read(to, n) == static_cast<int>(n); }

  bool load(int slot, Record* r) {
    if (!disk_.exists(kRecords)) return false;
    File f = disk_.open(kRecords, O_RDONLY);
    if (!f) return false;
    const bool ok = f.seekSet(slot * sizeof(Record)) && read(f, reinterpret_cast<uint8_t*>(r), sizeof(Record));
    f.close();
    return ok && r->magic == Record().magic && r->sum == sumOf(*r) && r->phase != kNone && r->path[sizeof(r->path) - 1] == 0;
  }
  bool save(int slot, Record& r) {
    r.sum = sumOf(r);
    File now = disk_.exists(kRecords) ? disk_.open(kRecords, O_RDONLY) : File();
    const bool complete = now && static_cast<uint32_t>(now.fileSize()) == kFiles * sizeof(Record);
    if (now) now.close();
    if (!complete) {
      File f = disk_.open(kRecords, O_RDWR | O_CREAT);  // never shorter: nothing is freed
      if (!f) return false;
      Record zero;
      zero.magic = 0;
      bool ok = true;
      for (int k = 0; k < kFiles; ++k) ok = f.write(reinterpret_cast<const uint8_t*>(&zero), sizeof(zero)) == sizeof(zero) && ok;
      ok = f.close() && ok;
      if (!ok) return false;
    }
    File f = disk_.open(kRecords, O_RDWR);
    if (!f) return false;
    const bool ok = f.seekSet(slot * sizeof(Record)) && f.write(reinterpret_cast<const uint8_t*>(&r), sizeof(r)) == sizeof(r);
    return f.close() && ok;
  }
  void clear(int slot) {
    Record r;
    r.phase = kNone;
    save(slot, r);
  }
  // Deletes the copy. SdFat frees the blocks first, then the name goes. Without
  // power between the two, the name has blocks that can belong to other files
  // later. So the record says kDeleting before a deletion, and the next start
  // gives the blocks up (`giveUp`): this loses space, but never data.
  bool removeCopy(int slot, bool giveUp) {
    const std::string name = copyName(slot);
    if (!disk_.exists(name.c_str())) return true;
    if (giveUp) {
      File f = disk_.open(name.c_str(), O_RDWR);
      const bool ok = f && (f.firstCluster() == 0 || f.setFirstCluster(0));
      if (f) f.close();
      if (!ok) return false;
    }
    return disk_.remove(name.c_str());
  }
  void forget(int slot, Record& r, bool giveUp) {
    if (r.phase == kDeleting) giveUp = true;
    r.phase = kDeleting;
    if (save(slot, r) && removeCopy(slot, giveUp)) clear(slot);
  }
  Result pause(int slot, Record& r, File& to, uint32_t saved) {
    to.flush();
    if (r.done != saved) save(slot, r);
    return Result::Stopped;
  }
  Result cannot(int slot, Record& r) {
    r.phase = kDeleting;
    if (!save(slot, r) || !removeCopy(slot, false)) return Result::CannotDo;
    r.phase = kCannot;
    save(slot, r);
    return Result::CannotDo;
  }

  Disk& disk_;
};
