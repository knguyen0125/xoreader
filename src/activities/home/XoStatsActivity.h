#pragma once

// XOReader: how long the reader read (lib/XoLibrary/XoStats.h).

#include <string>
#include <vector>

#include "activities/library/XoMarks.h"
#include "activities/Activity.h"

class XoStatsActivity final : public Activity {
 public:
  XoStatsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string book, int percent)
      : Activity("XoStats", renderer, mappedInput), book_(std::move(book)), percent_(percent) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  const std::string book_;
  const int percent_;
  xoReading::Times times_;
};
