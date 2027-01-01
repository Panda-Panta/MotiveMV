#pragma once

#include "types.h"
#include <vector>

namespace motive {

class LyricsTimeline {
public:
    void parse(const std::wstring& rawText, double totalDurationSec);
    ActiveLyricState evaluate(
        double timeSec,
        bool transitionEnabled = true,
        LyricsTransitionStyle style = LyricsTransitionStyle::Fade) const;
    ScrollLyricsState evaluateScroll(double timeSec) const;

    bool empty() const { return lines_.empty(); }
    bool isSynced() const { return isSynced_; }
    size_t lineCount() const { return lines_.size(); }
    const std::vector<LyricLine>& lines() const { return lines_; }

private:
    std::vector<LyricLine> lines_;
    bool isSynced_ = false;
};

} // namespace motive
