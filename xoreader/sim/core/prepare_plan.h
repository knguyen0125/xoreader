// Which chapters are prepared while the reader reads, and in which sequence:
// the current one, the next, the one before, then the others ahead. A reader at
// the first pages of a chapter can go back at once (after a jump), and the next
// chapter is far away: then the one before comes first.
//
// Books start with short files (title, dedication, half title), and a reader
// who turns quickly to the first real chapter must not wait there. So a file of
// at most 3 pages does not count as a chapter. But some books have hundreds of
// short files in a row: 20 pages of them count as one.
//
//   PreparePlan plan(chapters, current, 2, 1);
//   for (size_t i; (i = plan.next()) != plan.kNone;) { ...lay out i...; plan.done(i, pages); }
#pragma once

#include <cstddef>
#include <cstdint>

namespace xo {

class PreparePlan {
 public:
  static constexpr size_t kNone = SIZE_MAX;
  static constexpr unsigned kWholeBook = UINT32_MAX;
  static constexpr uint32_t kShortPages = 3;
  static constexpr uint32_t kShortPagesOfOne = 20;

  // `ahead`, `behind`: chapters that count. kWholeBook (ahead): every chapter.
  // `atStart`: the reader is at the first pages of the current chapter.
  PreparePlan(size_t chapters, size_t current, unsigned ahead, unsigned behind, bool atStart = false)
      : chapters_(chapters), current_(current), ahead_{ahead, 0, 0}, behind_{ahead == kWholeBook ? kWholeBook : behind, 0, 0},
        next_(current + 1), before_(current), atStart_(atStart) {}

  size_t next() const {
    if (current_ >= chapters_) return kNone;
    if (!currentDone_) return current_;
    const bool more = next_ < chapters_ && ahead_.found < ahead_.want;
    const bool back = before_ > 0 && behind_.found < behind_.want;
    if (backFirst_ && back && behind_.found == 0) return before_ - 1;
    if (more && ahead_.found == 0) return next_;
    // One before, then all that are ahead, then the rest before (whole book).
    if (back && (behind_.want != kWholeBook || behind_.found == 0 || !more)) return before_ - 1;
    return more ? next_ : kNone;
  }

  void done(size_t chapter, uint32_t pages) {
    if (chapter == current_) {
      currentDone_ = true;
      backFirst_ = atStart_ && pages > kShortPages;
    } else if (chapter == next_) {
      ++next_;
      ahead_.count(pages);
    } else if (chapter + 1 == before_) {
      --before_;
      behind_.count(pages);
    }
  }

 private:
  struct Side {
    unsigned want, found;
    uint32_t shortPages;
    void count(uint32_t pages) {
      if (pages <= kShortPages) {
        shortPages += pages > 0 ? pages : 1;
        if (shortPages < kShortPagesOfOne) return;
      }
      shortPages = 0;
      ++found;
    }
  };
  size_t chapters_, current_;
  Side ahead_, behind_;
  size_t next_, before_;
  bool atStart_, backFirst_ = false;
  bool currentDone_ = false;
};

}  // namespace xo
