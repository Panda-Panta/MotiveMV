#pragma once

#include "types.h"
#include <atomic>
#include <functional>
#include <string>

namespace motive {

struct ExportProgress {
    std::wstring stage;       // e.g. L"分析音频频谱...", L"GPU 渲染与硬件编码中..."
    int currentFrame = 0;
    int totalFrames = 0;
    double progress01 = 0.0;  // 0..1
    double currentFps = 0.0;
    double elapsedSec = 0.0;
    double etaSec = 0.0;
    std::wstring encoderUsed;
    std::wstring gpuUsed;
};

struct ExportResult {
    bool success = false;
    bool cancelled = false;
    std::wstring errorMessage;
    std::wstring outputPath;
    std::wstring encoderUsed;
    std::wstring gpuUsed;
    int totalFrames = 0;
    double elapsedSec = 0.0;
    double averageFps = 0.0;
    double realtimeSpeedup = 0.0;
};

// Probe which fast H.264 encoder is available on this machine.
std::wstring detectBestVideoEncoder(EncoderPreference pref);

// Execute full end-to-end GPU-rendered + hardware-encoded MP4 generation.
// If precomputedAnalysis is provided and matches cfg.fps, it is reused to skip re-running FFT.
ExportResult exportMusicVideo(
    const TrackMetadata& meta,
    const RenderConfig& cfg,
    const AudioAnalysis* precomputedAnalysis,
    std::atomic<bool>& cancelFlag,
    const std::function<void(const ExportProgress&)>& onProgress);

} // namespace motive
