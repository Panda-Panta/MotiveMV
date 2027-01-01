#include "video_exporter.h"
#include "audio_analyzer.h"
#include "audio_metadata.h"
#include "gpu_renderer.h"
#include "lyrics.h"

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace motive {

namespace {

std::wstring quoteArgExp(const std::wstring& arg) {
    std::wstring out = L"\"";
    for (wchar_t c : arg) {
        if (c == L'"') out += L"\\\"";
        else out += c;
    }
    out += L"\"";
    return out;
}

bool probeEncoderWorks(const std::wstring& ffmpeg, const std::wstring& encoderName) {
    std::wstring cmd = quoteArgExp(ffmpeg) +
        L" -hide_banner -v error -f lavfi -i color=c=black:s=256x256:d=0.04 -frames:v 1 -pix_fmt nv12 -c:v " +
        encoderName + L" -f null -";
    std::string out;
    uint32_t exitCode = 1;
    return runProcessCaptureStdout(cmd, out, &exitCode) && exitCode == 0;
}

std::wstring buildEncoderFlags(const std::wstring& enc, float bitrateMbps) {
    float clamped = std::clamp(bitrateMbps, 1.0f, 500.0f);
    int kbps = std::clamp(static_cast<int>(std::lround(clamped * 1000.0f)), 1000, 500000);
    int maxKbps = std::clamp(static_cast<int>(std::lround(clamped * 1500.0f)), 1500, 750000);
    std::wstring br = std::to_wstring(kbps) + L"k";
    std::wstring maxBr = std::to_wstring(maxKbps) + L"k";
    if (enc == L"hevc_nvenc") {
        // Matches D:\Videos library (H.265 HEVC NVENC + MKV + lossless FLAC!)
        return L"-c:v hevc_nvenc -preset p4 -tune hq -rc vbr -cq 20 -b:v " + br +
               L" -maxrate " + maxBr + L" -bufsize " + maxBr + L" -pix_fmt yuv420p";
    }
    if (enc == L"h264_nvenc") {
        // p4 + high profile + VBR CQ gives blazing NVENC throughput and sharp neon gradients
        return L"-c:v h264_nvenc -preset p4 -tune hq -rc vbr -cq 19 -b:v " + br +
               L" -maxrate " + maxBr + L" -bufsize " + maxBr + L" -profile:v high -pix_fmt yuv420p";
    }
    if (enc == L"h264_qsv") {
        return L"-c:v h264_qsv -preset fast -global_quality 20 -b:v " + br + L" -pix_fmt yuv420p";
    }
    if (enc == L"h264_amf") {
        return L"-c:v h264_amf -quality speed -rc vbr_latency -b:v " + br + L" -pix_fmt yuv420p";
    }
    return L"-c:v libx264 -preset veryfast -crf 18 -b:v " + br + L" -maxrate " + maxBr +
           L" -bufsize " + maxBr + L" -pix_fmt yuv420p";
}

} // namespace

std::wstring detectBestVideoEncoder(EncoderPreference pref) {
    std::wstring ffmpeg = findToolExecutable(L"ffmpeg.exe");
    if (pref == EncoderPreference::CpuX264) return L"libx264";
    if (pref == EncoderPreference::NvencHevc) return probeEncoderWorks(ffmpeg, L"hevc_nvenc") ? L"hevc_nvenc" : L"libx264";
    if (pref == EncoderPreference::NvencH264) return probeEncoderWorks(ffmpeg, L"h264_nvenc") ? L"h264_nvenc" : L"libx264";
    if (pref == EncoderPreference::Qsv) return probeEncoderWorks(ffmpeg, L"h264_qsv") ? L"h264_qsv" : L"libx264";
    if (pref == EncoderPreference::Amf) return probeEncoderWorks(ffmpeg, L"h264_amf") ? L"h264_amf" : L"libx264";

    // AutoGpu: NVENC H.264 -> QSV -> AMF -> libx264
    if (probeEncoderWorks(ffmpeg, L"h264_nvenc")) return L"h264_nvenc";
    if (probeEncoderWorks(ffmpeg, L"h264_qsv")) return L"h264_qsv";
    if (probeEncoderWorks(ffmpeg, L"h264_amf")) return L"h264_amf";
    return L"libx264";
}

ExportResult exportMusicVideo(
    const TrackMetadata& meta,
    const RenderConfig& cfg,
    const AudioAnalysis* precomputedAnalysis,
    std::atomic<bool>& cancelFlag,
    const std::function<void(const ExportProgress&)>& onProgress) {

    ExportResult res;
    res.outputPath = cfg.outputPath;
    auto tStart = std::chrono::steady_clock::now();

    if (meta.audioPath.empty() || !fs::exists(fs::path(meta.audioPath))) {
        res.errorMessage = L"请先选择有效的音频文件。";
        return res;
    }
    if (cfg.outputPath.empty()) {
        res.errorMessage = L"输出视频路径不能为空。";
        return res;
    }

    // Ensure output parent directory exists
    {
        std::error_code ec;
        fs::path outDir = fs::path(cfg.outputPath).parent_path();
        if (!outDir.empty()) fs::create_directories(outDir, ec);
    }

    // Ensure COM is initialized on worker thread (needed by WIC)
    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool comOwned = SUCCEEDED(comHr);
    struct ComGuard {
        bool owned;
        ~ComGuard() { if (owned) CoUninitialize(); }
    } comGuard{comOwned};

    auto report = [&](const ExportProgress& p) {
        if (onProgress) onProgress(p);
    };

    // Step 1: Detect fastest hardware encoder
    ExportProgress prog{};
    prog.stage = L"探测 GPU 硬件编码器...";
    report(prog);
    std::wstring encoder = detectBestVideoEncoder(cfg.encoder);
    res.encoderUsed = encoder;
    prog.encoderUsed = encoder;

    if (cancelFlag.load()) {
        res.cancelled = true;
        return res;
    }

    // Step 2: Audio FFT Analysis (reuse precomputed only if every FFT parameter matches!)
    const int safeFps = std::clamp(cfg.fps, 1, 240);
    bool wantLogScale = (cfg.templateId == VisualTemplateId::CoverLyricsBars ||
                         cfg.templateId == VisualTemplateId::CircularPureBars);
    AudioAnalysis localAnalysis;
    const AudioAnalysis* analysis = precomputedAnalysis;
    bool cacheMatches = analysis &&
        analysis->totalFrames > 0 &&
        analysis->fps == safeFps &&
        analysis->numBins == std::clamp(cfg.barCount, 16, AudioAnalysis::kMaxBins) &&
        std::abs(analysis->startFreqHz - cfg.startFreqHz) < 1.0f &&
        std::abs(analysis->endFreqHz - cfg.endFreqHz) < 5.0f &&
        std::abs(analysis->smoothing - cfg.smoothing) < 0.03f &&
        analysis->logScale == wantLogScale;

    if (!cacheMatches) {
        prog.stage = L"多线程分析音频频谱与节拍...";
        report(prog);
        AudioAnalyzeOptions aOpts;
        aOpts.fps = safeFps;
        aOpts.numBins = cfg.barCount;
        aOpts.startFreqHz = cfg.startFreqHz;
        aOpts.endFreqHz = cfg.endFreqHz;
        aOpts.smoothing = cfg.smoothing;
        aOpts.logScale = wantLogScale;
        std::wstring err;
        if (!analyzeAudioForVideo(meta.audioPath, meta.durationSec, aOpts, localAnalysis, err,
                                  [&](float p) {
                                      prog.progress01 = p * 0.10;
                                      report(prog);
                                  })) {
            res.errorMessage = err;
            return res;
        }
        analysis = &localAnalysis;
    }

    if (cancelFlag.load()) {
        res.cancelled = true;
        return res;
    }

    // Step 3: Parse lyrics timeline
    LyricsTimeline lyrics;
    lyrics.parse(meta.lyricsText, analysis->durationSec);

    // Step 4: Initialize headless D3D11 + Direct2D GPU Renderer
    prog.stage = L"初始化 Direct3D 11 GPU 渲染管线...";
    prog.progress01 = 0.12;
    report(prog);

    GpuRenderer renderer;
    std::wstring gpuErr;
    if (!renderer.init(cfg.width, cfg.height, nullptr, gpuErr)) {
        res.errorMessage = gpuErr;
        return res;
    }
    res.gpuUsed = renderer.adapterName();
    prog.gpuUsed = res.gpuUsed;

    ColorPreset initialTheme = getColorPreset(cfg.preset, {0.22f, 0.72f, 1.0f}, cfg.customColor);
    renderer.setCoverImage(meta.coverPath);
    renderer.setBackgroundImage(meta.backgroundPath, initialTheme);
    if (cfg.preset == ColorPresetId::AutoCover) {
        renderer.rebuildBackground(getColorPreset(cfg.preset, renderer.autoCoverAccent(), cfg.customColor), cfg.bgBlurStrength);
    } else if (std::abs(cfg.bgBlurStrength - 1.0f) > 0.02f) {
        renderer.rebuildBackground(initialTheme, cfg.bgBlurStrength);
    }

    const int totalFrames = analysis->totalFrames;
    res.totalFrames = totalFrames;
    prog.totalFrames = totalFrames;

    // Step 5: Launch FFmpeg encoder subprocess reading raw NV12 frames from stdin
    // Determine output container: .mkv natively preserves lossless FLAC/WAV/OPUS/MP3 via -c:a copy!
    std::wstring ext = fs::path(cfg.outputPath).extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
    bool isMkv = (ext == L".mkv") || (ext.empty() && cfg.container == OutputContainer::MkvLossless);

    std::wstring audioFlags;
    std::wstring containerFlags;
    if (isMkv) {
        // Matroska: lossless zero-reencode stream copy (FLAC stays bit-for-bit lossless FLAC!)
        audioFlags = L"-c:a copy";
        containerFlags = L"-f matroska";
    } else {
        // MP4: stream copy if already MP4-native (mp3/aac/alac), else high-bitrate AAC 320k
        std::wstring ac = meta.audioCodecName;
        if (ac == L"aac" || ac == L"mp3" || ac == L"alac") {
            audioFlags = L"-c:a copy";
        } else {
            audioFlags = L"-c:a aac -b:a 320k";
        }
        containerFlags = L"-movflags +faststart";
    }

    std::wstring ffmpeg = findToolExecutable(L"ffmpeg.exe");
    std::wstring sizeStr = std::to_wstring(renderer.width()) + L"x" + std::to_wstring(renderer.height());
    std::wstring fpsStr = std::to_wstring(safeFps);
    std::wstring encFlags = buildEncoderFlags(encoder, cfg.bitrateMbps);

    std::wstring ffCmd = quoteArgExp(ffmpeg) +
        L" -y -hide_banner -v error"
        L" -f rawvideo -pix_fmt nv12 -s " + sizeStr +
        L" -r " + fpsStr +
        L" -colorspace bt709 -color_trc bt709 -color_primaries bt709 -color_range tv"
        L" -i pipe:0"
        L" -i " + quoteArgExp(meta.audioPath) +
        L" -map 0:v:0 -map 1:a:0 " + encFlags +
        L" -color_primaries bt709 -color_trc bt709 -colorspace bt709 -color_range tv " +
        audioFlags + L" " + containerFlags + L" -shortest " +
        quoteArgExp(cfg.outputPath);

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hStdinRead = nullptr, hStdinWrite = nullptr;
    HANDLE hStderrRead = nullptr, hStderrWrite = nullptr;
    // 16 MB stdin pipe buffer keeps GPU & NVENC decoupled at high FPS
    if (!CreatePipe(&hStdinRead, &hStdinWrite, &sa, 16 << 20)) {
        res.errorMessage = L"创建 FFmpeg 视频输入管道失败。";
        return res;
    }
    SetHandleInformation(hStdinWrite, HANDLE_FLAG_INHERIT, 0);

    if (!CreatePipe(&hStderrRead, &hStderrWrite, &sa, 1 << 16)) {
        CloseHandle(hStdinRead);
        CloseHandle(hStdinWrite);
        res.errorMessage = L"创建 FFmpeg 日志管道失败。";
        return res;
    }
    SetHandleInformation(hStderrRead, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNulOut = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = hStdinRead;
    si.hStdOutput = (hNulOut != INVALID_HANDLE_VALUE) ? hNulOut : nullptr;
    si.hStdError = hStderrWrite;

    PROCESS_INFORMATION pi{};
    std::wstring cmdMut = ffCmd;
    BOOL procOk = CreateProcessW(nullptr, cmdMut.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hStdinRead);
    CloseHandle(hStderrWrite);
    if (hNulOut != INVALID_HANDLE_VALUE) CloseHandle(hNulOut);

    if (!procOk) {
        CloseHandle(hStdinWrite);
        CloseHandle(hStderrRead);
        res.errorMessage = L"启动 FFmpeg 编码进程失败，请确认 ffmpeg.exe 可用。";
        return res;
    }

    // Async stderr collector thread so FFmpeg never blocks on stderr
    std::string ffmpegStderr;
    std::thread stderrThread([&]() {
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(hStderrRead, buf, sizeof(buf), &n, nullptr) && n > 0) {
            ffmpegStderr.append(buf, n);
        }
        CloseHandle(hStderrRead);
    });

    // Bounded buffer pool + async pipe writer thread (zero stalls between GPU readback and pipe write)
    const size_t nv12FrameBytes = static_cast<size_t>(renderer.width()) * renderer.height() * 3 / 2;
    constexpr int kQueueBuffers = 6;
    std::mutex qMutex;
    std::condition_variable cvFree;
    std::condition_variable cvReady;
    std::deque<std::vector<uint8_t>> freePool;
    std::deque<std::vector<uint8_t>> readyQueue;
    for (int i = 0; i < kQueueBuffers; ++i) {
        freePool.emplace_back(nv12FrameBytes);
    }
    bool writerDone = false;
    std::atomic<bool> pipeWriteFailed{false};

    std::thread writerThread([&]() {
        while (true) {
            std::vector<uint8_t> frameBuf;
            {
                std::unique_lock<std::mutex> lk(qMutex);
                cvReady.wait(lk, [&]() { return !readyQueue.empty() || writerDone; });
                if (readyQueue.empty() && writerDone) break;
                frameBuf = std::move(readyQueue.front());
                readyQueue.pop_front();
            }

            if (!pipeWriteFailed.load() && !cancelFlag.load()) {
                const uint8_t* ptr = frameBuf.data();
                size_t remaining = frameBuf.size();
                while (remaining > 0) {
                    DWORD toWrite = static_cast<DWORD>(std::min<size_t>(remaining, 1 << 20));
                    DWORD written = 0;
                    if (!WriteFile(hStdinWrite, ptr, toWrite, &written, nullptr) || written == 0) {
                        pipeWriteFailed.store(true);
                        break;
                    }
                    ptr += written;
                    remaining -= written;
                }
            }

            {
                std::lock_guard<std::mutex> lk(qMutex);
                freePool.push_back(std::move(frameBuf));
            }
            cvFree.notify_one();
        }
        CloseHandle(hStdinWrite);
    });

    auto pushReadbackSlot = [&](int slot) -> bool {
        std::vector<uint8_t> buf;
        {
            std::unique_lock<std::mutex> lk(qMutex);
            cvFree.wait(lk, [&]() { return !freePool.empty() || pipeWriteFailed.load() || cancelFlag.load(); });
            if (pipeWriteFailed.load() || cancelFlag.load()) return false;
            buf = std::move(freePool.front());
            freePool.pop_front();
        }
        if (!renderer.readNv12Slot(slot, buf)) {
            std::lock_guard<std::mutex> lk(qMutex);
            freePool.push_back(std::move(buf));
            cvFree.notify_one();
            return false;
        }
        {
            std::lock_guard<std::mutex> lk(qMutex);
            readyQueue.push_back(std::move(buf));
        }
        cvReady.notify_one();
        return true;
    };

    // Step 6: Main GPU Render + 3-Slot Async Staging Pipeline Loop
    prog.stage = L"GPU 极速渲染与编码中 (" + encoder + L")...";
    auto tRenderStart = std::chrono::steady_clock::now();
    auto tLastReport = tRenderStart;

    constexpr int kLag = GpuRenderer::kRingSlots - 1; // 2 frames async latency -> zero GPU stall
    int submittedFrames = 0;
    int completedFrames = 0;

    for (int f = 0; f < totalFrames; ++f) {
        if (cancelFlag.load() || pipeWriteFailed.load()) break;

        FrameParams fp{};
        fp.timeSec = static_cast<double>(f) / static_cast<double>(safeFps);
        fp.durationSec = analysis->durationSec;
        fp.bins = analysis->frameBins(f);
        fp.numBins = analysis->numBins;
        fp.bass = analysis->frameBass(f);
        fp.rms = analysis->frameRms(f);
        if (cfg.lyricsPos != LyricsPosition::Hidden && !lyrics.empty()) {
            fp.lyric = lyrics.evaluate(fp.timeSec, cfg.lyricsTransitionEnabled, cfg.lyricsTransitionStyle);
            fp.scrollLyrics = lyrics.evaluateScroll(fp.timeSec);
        }

        renderer.renderFrame(meta, cfg, fp, false);
        renderer.enqueueNv12Readback(f % GpuRenderer::kRingSlots);
        ++submittedFrames;

        if (submittedFrames > kLag) {
            int readSlot = (f - kLag) % GpuRenderer::kRingSlots;
            if (!pushReadbackSlot(readSlot)) break;
            ++completedFrames;
        }

        auto now = std::chrono::steady_clock::now();
        if (completedFrames == 1 || (f % 15 == 0) ||
            std::chrono::duration<double>(now - tLastReport).count() >= 0.12) {
            tLastReport = now;
            double renderElapsed = std::max(0.001, std::chrono::duration<double>(now - tRenderStart).count());
            double curFps = static_cast<double>(std::max(1, completedFrames)) / renderElapsed;
            prog.currentFrame = completedFrames;
            prog.progress01 = 0.12 + 0.86 * (static_cast<double>(completedFrames) / std::max(1, totalFrames));
            prog.currentFps = curFps;
            prog.elapsedSec = std::chrono::duration<double>(now - tStart).count();
            prog.etaSec = (totalFrames - completedFrames) / std::max(1.0, curFps);
            report(prog);
        }
    }

    // Drain remaining frames in staging ring buffer
    if (!cancelFlag.load() && !pipeWriteFailed.load()) {
        int remainingStart = std::max(0, submittedFrames - kLag);
        for (int rf = remainingStart; rf < submittedFrames; ++rf) {
            if (!pushReadbackSlot(rf % GpuRenderer::kRingSlots)) break;
            ++completedFrames;
        }
    }

    // Signal writer thread to finish and close FFmpeg stdin
    {
        std::lock_guard<std::mutex> lk(qMutex);
        writerDone = true;
    }
    cvReady.notify_all();
    cvFree.notify_all();
    writerThread.join();

    if (cancelFlag.load()) {
        TerminateProcess(pi.hProcess, 1);
    }

    prog.stage = isMkv ? L"封装 MKV 无损音视频流..." : L"封装 MP4 音视频流...";
    prog.currentFrame = completedFrames;
    prog.progress01 = 0.99;
    report(prog);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD ffExitCode = 0;
    GetExitCodeProcess(pi.hProcess, &ffExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    stderrThread.join();

    auto tEnd = std::chrono::steady_clock::now();
    res.elapsedSec = std::chrono::duration<double>(tEnd - tStart).count();
    res.averageFps = (res.elapsedSec > 1e-4) ? (static_cast<double>(completedFrames) / res.elapsedSec) : 0.0;
    res.realtimeSpeedup = (res.elapsedSec > 1e-4) ? (analysis->durationSec / res.elapsedSec) : 0.0;

    if (cancelFlag.load()) {
        res.cancelled = true;
        std::error_code ec;
        fs::remove(fs::path(cfg.outputPath), ec);
        return res;
    }

    if (pipeWriteFailed.load() || ffExitCode != 0) {
        res.errorMessage = L"FFmpeg 编码失败 (exit=" + std::to_wstring(ffExitCode) + L"): " + utf8ToWide(ffmpegStderr);
        return res;
    }

    res.success = true;
    prog.stage = L"生成完成！";
    prog.currentFrame = totalFrames;
    prog.progress01 = 1.0;
    prog.elapsedSec = res.elapsedSec;
    prog.currentFps = res.averageFps;
    prog.etaSec = 0.0;
    report(prog);
    return res;
}

} // namespace motive
