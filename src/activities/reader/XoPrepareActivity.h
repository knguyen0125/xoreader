#pragma once

// XOReader: lays out all chapters of a book (or of the recent books) before
// the reader needs them, with a progress screen. Every chapter then opens as
// a page turn. Built only in env:xoreader.

#if XO_ENGINE

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "XoReaderBook.h"
#include "activities/Activity.h"

class Epub;

// The work runs in the render task, one chapter for each render; the main
// loop asks for the next one. Back stops it in a moment: finished chapters
// stay on the SD card, and the next time goes on from there.
class XoPrepareActivity final : public Activity {
 public:
  // The book that is open in the reader below.
  XoPrepareActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::shared_ptr<Epub> book);
  // The recent books, the newest first; leaves to the home screen.
  static std::unique_ptr<XoPrepareActivity> forRecentBooks(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return !finished_.load(); }
  bool acceptsRemoteInput() const override { return true; }

 private:
  XoPrepareActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::vector<std::string> paths);
  bool openNextBook();
  void closeBook();
  void step();
  void draw();

  static constexpr uint32_t kDrawEveryMs = 4000;
  // A chapter this large takes several seconds: draw its number before it.
  static constexpr size_t kLargeChapter = 128 * 1024;

  const bool overReader_;
  std::vector<std::string> paths_;  // empty over the reader
  std::shared_ptr<Epub> epub_;
  XoReaderBook* book_ = nullptr;
  size_t bookIndex_ = 0;  // of the open book
  size_t opened_ = 0;     // books opened or tried
  size_t failed_ = 0;
  int chapter_ = 0;
  uint32_t drawnMs_ = 0;
  bool drawn_ = false;
  std::atomic<bool> stop_{false};
  std::atomic<bool> finished_{false};
};

#endif  // XO_ENGINE
