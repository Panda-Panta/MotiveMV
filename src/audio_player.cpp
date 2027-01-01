#include "audio_player.h"
#include "audio_metadata.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace motive {

namespace {

std::wstring quoteArgAp(const std::wstring& arg) {
    std::wstring out = L"\"";
    for (wchar_t c : arg) {
        if (c == L'"') out += L"\\\"";
        else out += c;
    }
    out += L"\"";
    return out;
}

} // namespace

AudioPlayer::AudioPlayer() = default;

AudioPlayer::~AudioPlayer() {
    clear();
}

bool AudioPlayer::decodeStereoPcm(const std::wstring& audioPath, std::vector<int16_t>& outPcm, std::wstring& outError) {
    outPcm.clear();
    std::wstring ffmpeg = findToolExecutable(L"ffmpeg.exe");
    std::wstring cmd = quoteArgAp(ffmpeg) +
        L" -hide_banner -v error -i " + quoteArgAp(audioPath) +
        L" -vn -ac 2 -ar 44100 -f s16le pipe:1";

    std::string raw;
    uint32_t exitCode = 1;
    if (!runProcessCaptureStdout(cmd, raw, &exitCode) || exitCode != 0 || raw.size() < 4) {
        outError = L"预览音频解码失败。";
        return false;
    }
    size_t sampleCount = (raw.size() / 4) * 2; // ensure complete stereo frames
    outPcm.resize(sampleCount);
    std::memcpy(outPcm.data(), raw.data(), sampleCount * sizeof(int16_t));
    return true;
}

void AudioPlayer::setPcmData(std::vector<int16_t>&& pcm, double durationSec) {
    bool wasPlaying = playing_.load();
    stopDeviceAndThread();

    {
        std::lock_guard<std::mutex> lk(dataMutex_);
        pcm_ = std::move(pcm);
        size_t frames = pcm_.size() / kChannels;
        totalFrames_.store(frames);
        durationSec_ = (durationSec > 0.05) ? durationSec : (static_cast<double>(frames) / kSampleRate);
    }
    cursorFrame_.store(0);
    playedFrame_.store(0);

    if (totalFrames_.load() > 0) {
        playing_.store(wasPlaying);
        startDeviceAndThread();
    }
}

void AudioPlayer::clear() {
    playing_.store(false);
    stopDeviceAndThread();
    std::lock_guard<std::mutex> lk(dataMutex_);
    pcm_.clear();
    totalFrames_.store(0);
    durationSec_ = 0.0;
    cursorFrame_.store(0);
    playedFrame_.store(0);
}

void AudioPlayer::play() {
    if (totalFrames_.load() == 0) return;
    playing_.store(true);
    if (!feederThread_.joinable()) {
        startDeviceAndThread();
    }
    if (hEvent_) SetEvent(static_cast<HANDLE>(hEvent_));
}

void AudioPlayer::pause() {
    playing_.store(false);
    if (hEvent_) SetEvent(static_cast<HANDLE>(hEvent_));
}

void AudioPlayer::seek(double timeSec) {
    size_t total = totalFrames_.load();
    if (total == 0) return;
    double clamped = std::clamp(timeSec, 0.0, std::max(0.0, durationSec_));
    size_t targetFrame = static_cast<size_t>(clamped * kSampleRate);
    if (targetFrame >= total) targetFrame = total - 1;
    cursorFrame_.store(targetFrame);
    playedFrame_.store(targetFrame);
    seekRequested_.store(true);
    if (hEvent_) SetEvent(static_cast<HANDLE>(hEvent_));
}

void AudioPlayer::setVolume(float vol01) {
    volume_.store(std::clamp(vol01, 0.0f, 1.0f));
}

void AudioPlayer::setMuted(bool muted) {
    muted_.store(muted);
}

double AudioPlayer::currentTimeSec() const {
    size_t total = totalFrames_.load();
    if (total == 0) return 0.0;
    size_t f = playedFrame_.load();
    return static_cast<double>(std::min(f, total)) / static_cast<double>(kSampleRate);
}

void AudioPlayer::startDeviceAndThread() {
    if (feederThread_.joinable()) return;

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = kChannels;
    wfx.nSamplesPerSec = kSampleRate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = wfx.nChannels * (wfx.wBitsPerSample / 8);
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

    HANDLE ev = CreateEventW(nullptr, FALSE, TRUE, nullptr);
    if (!ev) return;

    HWAVEOUT hwo = nullptr;
    MMRESULT mr = waveOutOpen(&hwo, WAVE_MAPPER, &wfx,
                              reinterpret_cast<DWORD_PTR>(ev), 0, CALLBACK_EVENT);
    if (mr != MMSYSERR_NOERROR || !hwo) {
        CloseHandle(ev);
        return;
    }

    hEvent_ = ev;
    hWaveOut_ = hwo;
    quit_.store(false);
    feederThread_ = std::thread(&AudioPlayer::feederLoop, this);
}

void AudioPlayer::stopDeviceAndThread() {
    quit_.store(true);
    if (hEvent_) SetEvent(static_cast<HANDLE>(hEvent_));
    if (feederThread_.joinable()) {
        feederThread_.join();
    }
    if (hWaveOut_) {
        waveOutReset(static_cast<HWAVEOUT>(hWaveOut_));
        waveOutClose(static_cast<HWAVEOUT>(hWaveOut_));
        hWaveOut_ = nullptr;
    }
    if (hEvent_) {
        CloseHandle(static_cast<HANDLE>(hEvent_));
        hEvent_ = nullptr;
    }
}

void AudioPlayer::feederLoop() {
    HWAVEOUT hwo = static_cast<HWAVEOUT>(hWaveOut_);
    HANDLE ev = static_cast<HANDLE>(hEvent_);

    struct BufSlot {
        WAVEHDR hdr{};
        std::vector<int16_t> samples;
        size_t startFrame = 0;
        bool inFlight = false;
    };
    BufSlot slots[kNumBuffers];
    for (int i = 0; i < kNumBuffers; ++i) {
        slots[i].samples.assign(kFramesPerBuf * kChannels, 0);
        slots[i].hdr.lpData = reinterpret_cast<LPSTR>(slots[i].samples.data());
        slots[i].hdr.dwBufferLength = static_cast<DWORD>(slots[i].samples.size() * sizeof(int16_t));
        waveOutPrepareHeader(hwo, &slots[i].hdr, sizeof(WAVEHDR));
    }

    bool wasResetPaused = true;

    while (!quit_.load()) {
        bool wantPlay = playing_.load();

        if (!wantPlay) {
            if (!wasResetPaused) {
                waveOutReset(hwo);
                for (int i = 0; i < kNumBuffers; ++i) slots[i].inFlight = false;
                // Sync cursor back to playedFrame so resume continues smoothly right where paused
                cursorFrame_.store(playedFrame_.load());
                wasResetPaused = true;
            }
            WaitForSingleObject(ev, 25);
            continue;
        }

        if (seekRequested_.exchange(false)) {
            waveOutReset(hwo);
            for (int i = 0; i < kNumBuffers; ++i) slots[i].inFlight = false;
        }
        wasResetPaused = false;

        // Reclaim finished buffers and update playedFrame clock
        int freeIdx = -1;
        for (int i = 0; i < kNumBuffers; ++i) {
            if (slots[i].inFlight && (slots[i].hdr.dwFlags & WHDR_DONE)) {
                slots[i].inFlight = false;
                size_t total = totalFrames_.load();
                if (total > 0) {
                    playedFrame_.store((slots[i].startFrame + kFramesPerBuf) % total);
                }
            }
            if (!slots[i].inFlight && freeIdx < 0) {
                freeIdx = i;
            }
        }

        if (freeIdx >= 0) {
            // Fill every available free buffer so audio never underruns
            for (int i = 0; i < kNumBuffers; ++i) {
                if (slots[i].inFlight) continue;
                size_t total = totalFrames_.load();
                if (total == 0) break;

                size_t cur = cursorFrame_.load();
                if (cur >= total) cur = 0;
                slots[i].startFrame = cur;

                // Perceptual loudness curve: smooth quiet end + full max loudness
                float v = muted_.load() ? 0.0f : volume_.load();
                float gain = v * v;

                {
                    std::lock_guard<std::mutex> lk(dataMutex_);
                    if (pcm_.size() < total * kChannels) break;
                    int16_t* dst = slots[i].samples.data();
                    for (int f = 0; f < kFramesPerBuf; ++f) {
                        size_t idx = (cur + f) % total;
                        float l = pcm_[idx * 2 + 0] * gain;
                        float r = pcm_[idx * 2 + 1] * gain;
                        dst[f * 2 + 0] = static_cast<int16_t>(std::clamp(l, -32768.0f, 32767.0f));
                        dst[f * 2 + 1] = static_cast<int16_t>(std::clamp(r, -32768.0f, 32767.0f));
                    }
                }

                cursorFrame_.store((cur + kFramesPerBuf) % total);
                slots[i].hdr.dwFlags &= ~WHDR_DONE;
                slots[i].inFlight = true;
                waveOutWrite(hwo, &slots[i].hdr, sizeof(WAVEHDR));
            }
        } else {
            WaitForSingleObject(ev, 18);
        }
    }

    waveOutReset(hwo);
    for (int i = 0; i < kNumBuffers; ++i) {
        waveOutUnprepareHeader(hwo, &slots[i].hdr, sizeof(WAVEHDR));
    }
}

} // namespace motive
