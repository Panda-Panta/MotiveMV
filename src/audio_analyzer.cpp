#include "audio_analyzer.h"
#include "audio_metadata.h"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstring>
#include <thread>
#include <vector>

namespace motive {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kSampleRate = 44100;
// 4096 samples @ 44.1kHz -> 10.766 Hz/bin!
// Across AE's exact 20Hz..1100Hz linear sweep with 100 bands, each band maps to ~1 unique FFT bin,
// so EVERY musical note & harmonic overtone (f, 2f, 3f, 4f...) forms its own razor-sharp isolated needle spike!
constexpr int kFftSize = 4096;

struct Complex {
    float re;
    float im;
};

void fftInPlace(Complex* data, int n) {
    // Bit-reversal permutation
    int j = 0;
    for (int i = 1; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(data[i], data[j]);
    }
    // Iterative Cooley-Tukey butterflies
    for (int len = 2; len <= n; len <<= 1) {
        float ang = static_cast<float>(-2.0 * kPi / len);
        float wlenRe = std::cos(ang);
        float wlenIm = std::sin(ang);
        int half = len >> 1;
        for (int i = 0; i < n; i += len) {
            float wRe = 1.0f;
            float wIm = 0.0f;
            for (int k = 0; k < half; ++k) {
                Complex u = data[i + k];
                Complex v = data[i + k + half];
                float tRe = v.re * wRe - v.im * wIm;
                float tIm = v.re * wIm + v.im * wRe;
                data[i + k] = {u.re + tRe, u.im + tIm};
                data[i + k + half] = {u.re - tRe, u.im - tIm};
                float nextWRe = wRe * wlenRe - wIm * wlenIm;
                float nextWIm = wRe * wlenIm + wIm * wlenRe;
                wRe = nextWRe;
                wIm = nextWIm;
            }
        }
    }
}

std::wstring quoteArgLocal(const std::wstring& arg) {
    std::wstring out = L"\"";
    for (wchar_t c : arg) {
        if (c == L'"') out += L"\\\"";
        else out += c;
    }
    out += L"\"";
    return out;
}

bool decodeAudioToMonoFloat(const std::wstring& audioPath, std::vector<float>& outSamples, std::wstring& outError) {
    outSamples.clear();
    std::wstring ffmpeg = findToolExecutable(L"ffmpeg.exe");
    std::wstring cmd = quoteArgLocal(ffmpeg) +
        L" -v error -i " + quoteArgLocal(audioPath) +
        L" -vn -ac 1 -ar 44100 -f f32le -";

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hRead = nullptr;
    HANDLE hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 4 << 20)) {
        outError = L"创建音频解码管道失败。";
        return false;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = (hNul != INVALID_HANDLE_VALUE) ? hNul : nullptr;

    PROCESS_INFORMATION pi{};
    std::wstring cmdMut = cmd;
    BOOL ok = CreateProcessW(nullptr, cmdMut.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);

    if (!ok) {
        CloseHandle(hRead);
        outError = L"启动 FFmpeg 解码音频失败。";
        return false;
    }

    // Reserve roughly 5 minutes of mono audio to reduce reallocations
    std::vector<uint8_t> raw;
    raw.reserve(kSampleRate * 180 * sizeof(float));
    uint8_t buf[65536];
    DWORD bytesRead = 0;
    while (ReadFile(hRead, buf, sizeof(buf), &bytesRead, nullptr) && bytesRead > 0) {
        raw.insert(raw.end(), buf, buf + bytesRead);
    }
    CloseHandle(hRead);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (exitCode != 0 || raw.size() < sizeof(float) * 64) {
        outError = L"FFmpeg 音频解码失败或音频数据为空。";
        return false;
    }

    size_t sampleCount = raw.size() / sizeof(float);
    outSamples.resize(sampleCount);
    std::memcpy(outSamples.data(), raw.data(), sampleCount * sizeof(float));
    return true;
}

} // namespace

bool analyzeAudioForVideo(
    const std::wstring& audioPath,
    double durationSec,
    const AudioAnalyzeOptions& opts,
    AudioAnalysis& outAnalysis,
    std::wstring& outError,
    const std::function<void(float progress)>& onProgress) {

    std::vector<float> pcm;
    if (!decodeAudioToMonoFloat(audioPath, pcm, outError)) {
        return false;
    }
    if (onProgress) onProgress(0.25f);

    double actualDur = static_cast<double>(pcm.size()) / static_cast<double>(kSampleRate);
    if (durationSec <= 0.05) durationSec = actualDur;

    const int fps = std::clamp(opts.fps, 15, 120);
    const int kBins = std::clamp(opts.numBins, 16, AudioAnalysis::kMaxBins);
    const double minFreq = std::clamp<double>(opts.startFreqHz, 16.0, 1000.0);
    const double maxFreq = std::clamp<double>(opts.endFreqHz, minFreq + 200.0, 18000.0);
    const float smoothParam = std::clamp(opts.smoothing, 0.0f, 1.0f);

    int totalFrames = std::max(1, static_cast<int>(std::ceil(durationSec * fps)));
    outAnalysis.fps = fps;
    outAnalysis.numBins = kBins;
    outAnalysis.totalFrames = totalFrames;
    outAnalysis.durationSec = durationSec;
    outAnalysis.startFreqHz = static_cast<float>(minFreq);
    outAnalysis.endFreqHz = static_cast<float>(maxFreq);
    outAnalysis.smoothing = smoothParam;
    outAnalysis.logScale = opts.logScale;
    outAnalysis.spectrum.assign(static_cast<size_t>(totalFrames) * AudioAnalysis::kMaxBins, 0.0f);
    outAnalysis.bassEnergy.assign(totalFrames, 0.0f);
    outAnalysis.rmsEnergy.assign(totalFrames, 0.0f);

    // Precompute Hann window
    std::vector<float> window(kFftSize);
    for (int i = 0; i < kFftSize; ++i) {
        window[i] = 0.5f * (1.0f - std::cos(static_cast<float>(2.0 * kPi * i / (kFftSize - 1))));
    }

    // Frequency band mapping:
    // - Pure Bars templates (logScale=true): perceptual logarithmic spacing (bass left -> mids -> highs right)
    // - AE Circular/Linear Spikes (logScale=false): TRUE AE LINEAR frequency sweep (Start Freq -> End Freq)!
    //   Why this matters: linear 20..1100 Hz across 100 bands puts ~10.8 Hz = 1 unique FFT bin per bar,
    //   avoiding duplicate sub-bass bins and turning every harmonic overtone around 360 deg into a crisp needle spike!
    std::vector<float> bandFreqLo(kBins);
    std::vector<float> bandFreqHi(kBins);
    const double ratio = maxFreq / minFreq;
    for (int b = 0; b < kBins; ++b) {
        double t0 = static_cast<double>(b) / kBins;
        double t1 = static_cast<double>(b + 1) / kBins;
        if (opts.logScale) {
            bandFreqLo[b] = static_cast<float>(minFreq * std::pow(ratio, t0));
            bandFreqHi[b] = static_cast<float>(minFreq * std::pow(ratio, t1));
        } else {
            bandFreqLo[b] = static_cast<float>(minFreq + (maxFreq - minFreq) * t0);
            bandFreqHi[b] = static_cast<float>(minFreq + (maxFreq - minFreq) * t1);
        }
    }

    const int halfFft = kFftSize / 2;
    const float hzPerBin = static_cast<float>(kSampleRate) / static_cast<float>(kFftSize);

    unsigned int numThreads = std::thread::hardware_concurrency();
    if (numThreads == 0) numThreads = 4;
    numThreads = std::min<unsigned int>(numThreads, 16);

    std::atomic<int> nextFrame{0};
    std::vector<std::thread> workers;
    workers.reserve(numThreads);

    auto workerFn = [&]() {
        std::vector<Complex> fftBuf(kFftSize);
        std::vector<float> mag(halfFft);

        while (true) {
            int startF = nextFrame.fetch_add(64);
            if (startF >= totalFrames) break;
            int endF = std::min(totalFrames, startF + 64);

            for (int f = startF; f < endF; ++f) {
                int64_t center = static_cast<int64_t>(std::llround((static_cast<double>(f) / fps) * kSampleRate));
                int64_t startSample = center - kFftSize / 2;

                double rmsAccum = 0.0;
                for (int i = 0; i < kFftSize; ++i) {
                    int64_t idx = startSample + i;
                    float s = (idx >= 0 && idx < static_cast<int64_t>(pcm.size())) ? pcm[idx] : 0.0f;
                    rmsAccum += static_cast<double>(s) * s;
                    fftBuf[i] = {s * window[i], 0.0f};
                }

                fftInPlace(fftBuf.data(), kFftSize);

                const float invScale = 2.0f / static_cast<float>(kFftSize);
                for (int k = 0; k < halfFft; ++k) {
                    float re = fftBuf[k].re * invScale;
                    float im = fftBuf[k].im * invScale;
                    mag[k] = std::sqrt(re * re + im * im);
                }

                // Compute bass energy (30 - 150 Hz)
                int bLo = std::max(1, static_cast<int>(std::floor(30.0f / hzPerBin)));
                int bHi = std::min(halfFft - 1, static_cast<int>(std::ceil(150.0f / hzPerBin)));
                float bassSum = 0.0f;
                for (int k = bLo; k <= bHi; ++k) bassSum += mag[k];
                float bassAvg = bassSum / std::max(1, bHi - bLo + 1);
                outAnalysis.bassEnergy[f] = std::clamp(std::pow(bassAvg * 7.5f, 0.72f), 0.0f, 1.35f);
                outAnalysis.rmsEnergy[f] = std::clamp(static_cast<float>(std::sqrt(rmsAccum / kFftSize)) * 2.8f, 0.0f, 1.25f);

                // Compute kBins crisp frequency bands (matching AE Audio Spectrum's exact linear FFT responsiveness!)
                float* dst = outAnalysis.spectrum.data() + static_cast<size_t>(f) * AudioAnalysis::kMaxBins;
                for (int b = 0; b < kBins; ++b) {
                    float fLo = bandFreqLo[b] / hzPerBin;
                    float fHi = bandFreqHi[b] / hzPerBin;
                    float v = 0.0f;
                    if (!opts.logScale && (fHi - fLo) <= 1.6f) {
                        // Exact center-bin interpolation when band width ~ 1 FFT bin (preserves every single harmonic needle!)
                        float fMid = 0.5f * (fLo + fHi);
                        int k0 = std::clamp(static_cast<int>(std::floor(fMid)), 1, halfFft - 2);
                        float frac = fMid - k0;
                        v = mag[k0] * (1.0f - frac) + mag[k0 + 1] * frac;
                    } else {
                        int i0 = std::max(1, static_cast<int>(std::floor(fLo)));
                        int i1 = std::min(halfFft - 1, static_cast<int>(std::ceil(fHi)));
                        float peak = 0.0f;
                        float sum = 0.0f;
                        int cnt = 0;
                        for (int k = i0; k <= i1; ++k) {
                            peak = std::max(peak, mag[k]);
                            sum += mag[k];
                            ++cnt;
                        }
                        float avg = (cnt > 0) ? (sum / cnt) : 0.0f;
                        v = opts.logScale ? (peak * 0.62f + avg * 0.38f) : (peak * 0.88f + avg * 0.12f);
                    }

                    float freqNorm = static_cast<float>(b) / static_cast<float>(std::max(1, kBins - 1));
                    if (opts.logScale) {
                        float tilt = 0.72f + 2.15f * freqNorm;
                        float scaled = std::log1p(v * tilt * 26.0f) / std::log1p(26.0f);
                        dst[b] = std::pow(std::clamp(scaled * 1.35f, 0.0f, 1.75f), 1.25f);
                    } else {
                        // AE Audio Spectrum curve: balanced pink-slope compensation + linear/sub-linear magnitude
                        // Keeps bass kick as the heroic spear while every mid/high harmonic stays crisp & jagged around 360 deg!
                        float pinkComp = 0.85f + 1.38f * std::pow(freqNorm, 0.88f);
                        float linVal = v * pinkComp * 11.2f;
                        // Soft knee compression only on extreme peaks so huge kicks form epic spears while small peaks stay jagged!
                        float compressed = linVal / (1.0f + linVal * 0.34f);
                        dst[b] = std::clamp(std::pow(compressed, 0.98f), 0.0f, 2.2f);
                    }
                }
            }
        }
    };

    for (unsigned int t = 0; t < numThreads; ++t) workers.emplace_back(workerFn);
    for (auto& w : workers) w.join();
    if (onProgress) onProgress(0.85f);

    // Dynamic auto-gain normalization (97th percentile target ~1.12 so kicks shoot long spears & full ring stays lively!)
    std::vector<float> samplePeaks;
    samplePeaks.reserve(totalFrames);
    for (int f = 0; f < totalFrames; f += std::max(1, totalFrames / 1200)) {
        const float* row = outAnalysis.frameBins(f);
        float m = 0.0f;
        for (int b = 0; b < kBins; ++b) m = std::max(m, row[b]);
        samplePeaks.push_back(m);
    }
    float gain = 1.0f;
    if (!samplePeaks.empty()) {
        std::sort(samplePeaks.begin(), samplePeaks.end());
        float p97 = samplePeaks[static_cast<size_t>(samplePeaks.size() * 0.97)];
        if (p97 > 0.04f) {
            gain = std::clamp(1.18f / p97, 0.50f, 3.2f);
        }
    }

    // Crisp AE-like temporal response (snappy attack, agile release so spikes stay needle-sharp!)
    float dt = 1.0f / static_cast<float>(std::max(1, fps));
    float attackTau = 0.004f + smoothParam * 0.032f;   // 4ms..36ms
    float releaseTau = 0.018f + smoothParam * 0.145f;  // 18ms..163ms
    float attackAlpha = 1.0f - std::exp(-dt / attackTau);
    float releaseAlpha = 1.0f - std::exp(-dt / releaseTau);
    float bassAttack = 1.0f - std::exp(-dt / 0.020f);
    float bassRelease = 1.0f - std::exp(-dt / (0.08f + smoothParam * 0.09f));

    std::vector<float> prevBins(kBins, 0.0f);
    float prevBass = 0.0f;
    float prevRms = 0.0f;

    for (int f = 0; f < totalFrames; ++f) {
        float* row = outAnalysis.spectrum.data() + static_cast<size_t>(f) * AudioAnalysis::kMaxBins;
        for (int b = 0; b < kBins; ++b) {
            float target = std::clamp(row[b] * gain, 0.0f, 2.0f);
            float a = (target > prevBins[b]) ? attackAlpha : releaseAlpha;
            prevBins[b] += (target - prevBins[b]) * a;
            row[b] = prevBins[b];
        }
        float bTarget = std::clamp(outAnalysis.bassEnergy[f] * std::sqrt(gain), 0.0f, 1.2f);
        float ba = (bTarget > prevBass) ? bassAttack : bassRelease;
        prevBass += (bTarget - prevBass) * ba;
        outAnalysis.bassEnergy[f] = prevBass;

        float rTarget = std::clamp(outAnalysis.rmsEnergy[f] * std::sqrt(gain), 0.0f, 1.2f);
        float ra = (rTarget > prevRms) ? bassAttack : bassRelease;
        prevRms += (rTarget - prevRms) * ra;
        outAnalysis.rmsEnergy[f] = prevRms;
    }

    if (onProgress) onProgress(1.0f);
    return true;
}

} // namespace motive
