#pragma once

#include "types.h"
#include <functional>
#include <string>

namespace motive {

struct AudioAnalyzeOptions {
    int fps = 60;
    int numBins = 100;
    float startFreqHz = 24.0f;
    float endFreqHz = 1800.0f;
    float smoothing = 0.45f; // 0..1
    bool logScale = false;   // True for logarithmic bar templates, false for AE spike curve
};

// Decode audio via FFmpeg to mono float32 PCM and compute full per-frame FFT spectrum + beat envelopes.
bool analyzeAudioForVideo(
    const std::wstring& audioPath,
    double durationSec,
    const AudioAnalyzeOptions& opts,
    AudioAnalysis& outAnalysis,
    std::wstring& outError,
    const std::function<void(float progress)>& onProgress = nullptr);

} // namespace motive
