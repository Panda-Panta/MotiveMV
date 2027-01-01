#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace motive {

// Lightweight native Windows preview audio player (FFmpeg decode -> WinMM waveOut streaming)
// - Supports all FFmpeg audio formats (FLAC, WAV, MP3, M4A, OPUS, OGG, etc.)
// - Real-time low-latency (~23ms) volume & mute control without touching OS mixer
// - Instant frame-accurate seeking and audio-locked clock for preview A/V sync
class AudioPlayer {
public:
    AudioPlayer();
    ~AudioPlayer();

    AudioPlayer(const AudioPlayer&) = delete;
    AudioPlayer& operator=(const AudioPlayer&) = delete;

    // Decode stereo 44.1kHz PCM16 from audioPath (safe to call from background thread, then install)
    static bool decodeStereoPcm(const std::wstring& audioPath, std::vector<int16_t>& outPcm, std::wstring& outError);

    // Install decoded stereo 44.1kHz interleaved PCM16 samples
    void setPcmData(std::vector<int16_t>&& pcm, double durationSec);
    void clear();

    void play();
    void pause();
    void seek(double timeSec);

    void setVolume(float vol01);   // 0.0 .. 1.0
    float volume() const { return volume_.load(); }
    void setMuted(bool muted);
    bool isMuted() const { return muted_.load(); }

    bool hasAudio() const { return totalFrames_.load() > 0; }
    bool isPlaying() const { return playing_.load(); }
    double currentTimeSec() const;

private:
    void startDeviceAndThread();
    void stopDeviceAndThread();
    void feederLoop();

    static constexpr int kSampleRate = 44100;
    static constexpr int kChannels = 2;
    static constexpr int kNumBuffers = 4;
    static constexpr int kFramesPerBuf = 1024; // ~23.2 ms per buffer

    mutable std::mutex dataMutex_;
    std::vector<int16_t> pcm_;
    std::atomic<size_t> totalFrames_{0};
    double durationSec_ = 0.0;

    std::atomic<size_t> cursorFrame_{0};
    std::atomic<size_t> playedFrame_{0};
    std::atomic<bool> playing_{false};
    std::atomic<bool> quit_{false};
    std::atomic<bool> seekRequested_{false};
    std::atomic<float> volume_{0.80f};
    std::atomic<bool> muted_{false};

    void* hWaveOut_ = nullptr; // HWAVEOUT
    void* hEvent_ = nullptr;   // HANDLE
    std::thread feederThread_;
};

} // namespace motive
