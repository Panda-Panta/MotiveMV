#include "lyrics.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <sstream>

namespace motive {

static std::wstring trimWs(const std::wstring& s) {
    size_t b = 0;
    while (b < s.size() && (std::iswspace(s[b]) || s[b] == L'\uFEFF')) ++b;
    size_t e = s.size();
    while (e > b && (std::iswspace(s[e - 1]) || s[e - 1] == L'\uFEFF')) --e;
    return s.substr(b, e - b);
}

static bool parseTimestampTag(const std::wstring& tag, double& outSeconds) {
    // Expected inside []: mm:ss or mm:ss.xx or mm:ss.xxx or mm:ss:xx
    size_t colon = tag.find(L':');
    if (colon == std::wstring::npos || colon == 0 || colon + 1 >= tag.size()) return false;

    for (size_t i = 0; i < colon; ++i) {
        if (!std::iswdigit(tag[i])) return false;
    }
    int mins = std::stoi(tag.substr(0, colon));
    std::wstring rest = tag.substr(colon + 1);
    // Allow optional second colon as fraction separator (e.g. [01:23:45])
    size_t dot = rest.find(L'.');
    if (dot == std::wstring::npos) dot = rest.find(L':');

    double secs = 0.0;
    if (dot == std::wstring::npos) {
        for (wchar_t c : rest) if (!std::iswdigit(c)) return false;
        secs = std::stod(rest);
    } else {
        std::wstring secPart = rest.substr(0, dot);
        std::wstring fracPart = rest.substr(dot + 1);
        if (secPart.empty()) return false;
        for (wchar_t c : secPart) if (!std::iswdigit(c)) return false;
        for (wchar_t c : fracPart) if (!std::iswdigit(c)) return false;
        secs = std::stod(secPart);
        if (!fracPart.empty()) {
            double denom = std::pow(10.0, static_cast<double>(fracPart.size()));
            secs += std::stod(fracPart) / denom;
        }
    }
    outSeconds = mins * 60.0 + secs;
    return true;
}

void LyricsTimeline::parse(const std::wstring& rawText, double totalDurationSec) {
    lines_.clear();
    isSynced_ = false;
    if (rawText.empty()) return;

    struct RawEntry {
        double time;
        std::wstring text;
    };
    std::vector<RawEntry> synced;
    std::vector<std::wstring> plain;
    double offsetSec = 0.0;

    std::wstringstream ss(rawText);
    std::wstring line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        std::wstring trimmed = trimWs(line);
        if (trimmed.empty()) continue;

        // Parse leading [tags]
        std::vector<double> stamps;
        size_t pos = 0;
        bool isMetaTag = false;
        while (pos < trimmed.size() && trimmed[pos] == L'[') {
            size_t close = trimmed.find(L']', pos + 1);
            if (close == std::wstring::npos) break;
            std::wstring inside = trimmed.substr(pos + 1, close - pos - 1);
            double ts = 0.0;
            if (parseTimestampTag(inside, ts)) {
                stamps.push_back(ts);
                pos = close + 1;
            } else {
                // Check [offset:...] or metadata tag like [ti:...], [ar:...], [al:...], [by:...]
                size_t col = inside.find(L':');
                if (col != std::wstring::npos) {
                    std::wstring k = inside.substr(0, col);
                    if (k == L"offset" || k == L"OFFSET") {
                        try { offsetSec = std::stod(inside.substr(col + 1)) / 1000.0; } catch (...) {}
                    }
                    isMetaTag = true;
                    pos = close + 1;
                } else {
                    break;
                }
            }
        }

        std::wstring content = trimWs(trimmed.substr(pos));
        if (!stamps.empty()) {
            for (double ts : stamps) {
                synced.push_back({std::max(0.0, ts - offsetSec), content});
            }
        } else if (!isMetaTag && !content.empty()) {
            plain.push_back(content);
        }
    }

    if (!synced.empty()) {
        isSynced_ = true;
        std::stable_sort(synced.begin(), synced.end(), [](const RawEntry& a, const RawEntry& b) {
            return a.time < b.time;
        });

        // Merge bilingual/translation lines sharing the same timestamp (within 0.06s)
        for (const auto& entry : synced) {
            if (!lines_.empty() && std::abs(entry.time - lines_.back().startTime) < 0.06) {
                if (!entry.text.empty()) {
                    if (lines_.back().primary.empty()) {
                        lines_.back().primary = entry.text;
                    } else if (lines_.back().secondary.empty()) {
                        lines_.back().secondary = entry.text;
                    }
                }
            } else {
                LyricLine l;
                l.startTime = entry.time;
                l.primary = entry.text;
                lines_.push_back(std::move(l));
            }
        }

        // Assign end times
        for (size_t i = 0; i < lines_.size(); ++i) {
            if (i + 1 < lines_.size()) {
                lines_[i].endTime = lines_[i + 1].startTime;
            } else {
                lines_[i].endTime = std::max(lines_[i].startTime + 6.0, totalDurationSec);
            }
        }

        // Remove purely empty pause markers after assigning end times
        lines_.erase(
            std::remove_if(lines_.begin(), lines_.end(), [](const LyricLine& l) {
                return l.primary.empty() && l.secondary.empty();
            }),
            lines_.end());
    } else if (!plain.empty()) {
        isSynced_ = false;
        double dur = std::max(1.0, totalDurationSec);
        double margin = std::min(2.0, dur * 0.04);
        double usable = std::max(0.5, dur - margin * 2.0);
        double step = usable / static_cast<double>(plain.size());
        for (size_t i = 0; i < plain.size(); ++i) {
            LyricLine l;
            l.startTime = margin + i * step;
            l.endTime = margin + (i + 1) * step;
            l.primary = plain[i];
            lines_.push_back(std::move(l));
        }
    }
}

ActiveLyricState LyricsTimeline::evaluate(double timeSec) const {
    ActiveLyricState state;
    if (lines_.empty()) return state;

    // Binary search for last line with startTime <= timeSec
    auto it = std::upper_bound(lines_.begin(), lines_.end(), timeSec,
        [](double t, const LyricLine& l) { return t < l.startTime; });

    if (it == lines_.begin()) {
        // Before first lyric: subtle preview if within 0.35s
        const auto& first = lines_.front();
        if (first.startTime - timeSec < 0.35 && first.startTime - timeSec >= 0.0) {
            float p = static_cast<float>(1.0 - (first.startTime - timeSec) / 0.35);
            state.primary = first.primary;
            state.secondary = first.secondary;
            state.opacity = p * p * 0.65f;
            state.slideOffset = (1.0f - p) * 0.45f;
        }
        return state;
    }

    size_t idx = static_cast<size_t>((it - lines_.begin()) - 1);
    const auto& cur = lines_[idx];
    if (timeSec > cur.endTime + 0.1) {
        return state;
    }

    state.primary = cur.primary;
    state.secondary = cur.secondary;
    if (idx + 1 < lines_.size()) {
        state.nextLine = lines_[idx + 1].primary;
    }

    double sinceStart = timeSec - cur.startTime;
    double untilEnd = cur.endTime - timeSec;
    double lineDur = std::max(0.25, cur.endTime - cur.startTime);
    double fadeIn = std::min(0.28, lineDur * 0.25);
    double fadeOut = std::min(0.25, lineDur * 0.22);

    float alpha = 1.0f;
    float slide = 0.0f;
    if (sinceStart < fadeIn) {
        float t = static_cast<float>(sinceStart / fadeIn);
        // Smoothstep ease-out
        float ease = 1.0f - (1.0f - t) * (1.0f - t);
        alpha = ease;
        slide = (1.0f - ease) * 0.35f;
    } else if (untilEnd < fadeOut) {
        float t = static_cast<float>(std::max(0.0, untilEnd) / fadeOut);
        alpha = t * t;
        slide = -(1.0f - t) * 0.20f;
    }

    state.opacity = std::clamp(alpha, 0.0f, 1.0f);
    state.slideOffset = slide;
    return state;
}

ScrollLyricsState LyricsTimeline::evaluateScroll(double timeSec) const {
    ScrollLyricsState st;
    st.allLines = &lines_;
    if (lines_.empty()) return st;

    auto it = std::upper_bound(lines_.begin(), lines_.end(), timeSec,
        [](double t, const LyricLine& l) { return t < l.startTime; });

    if (it == lines_.begin()) {
        st.activeIndex = 0;
        st.smoothScrollIdx = 0.0;
        st.activeHighlight = 0.5f;
        return st;
    }

    int idx = static_cast<int>((it - lines_.begin()) - 1);
    st.activeIndex = idx;

    // Silky ease-out spring scroll transition over 0.42s when entering each new lyric line
    const auto& cur = lines_[idx];
    double since = timeSec - cur.startTime;
    constexpr double kTransSec = 0.42;
    if (idx > 0 && since < kTransSec) {
        double u = std::clamp(since / kTransSec, 0.0, 1.0);
        // Cubic ease-out: fast start, smooth velvet settle
        double ease = 1.0 - std::pow(1.0 - u, 3.0);
        st.smoothScrollIdx = static_cast<double>(idx - 1) + ease;
        st.activeHighlight = static_cast<float>(0.35 + 0.65 * ease);
    } else {
        st.smoothScrollIdx = static_cast<double>(idx);
        st.activeHighlight = 1.0f;
    }
    return st;
}

} // namespace motive
