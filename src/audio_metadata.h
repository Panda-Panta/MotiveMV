#pragma once

#include "types.h"
#include <string>

namespace motive {

// Locate ffmpeg.exe / ffprobe.exe (exe dir first, then PATH).
std::wstring findToolExecutable(const std::wstring& exeName);

// Read track metadata (title, artist, lyrics, embedded cover, locked duration) from an audio file.
bool loadTrackMetadata(const std::wstring& audioPath, TrackMetadata& outMeta, std::wstring& outError);

// Read a text/LRC file with automatic UTF-8 / UTF-16 / GBK detection.
bool readTextFileAutoEncoding(const std::wstring& filePath, std::wstring& outText);

// Clean up temporary extracted cover file if owned by TrackMetadata.
void cleanupTempCover(TrackMetadata& meta);

// Spawn a child process without console window and capture its stdout bytes.
bool runProcessCaptureStdout(const std::wstring& commandLine, std::string& outStdout, uint32_t* outExitCode = nullptr);

} // namespace motive
