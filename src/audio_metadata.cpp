#include "audio_metadata.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace motive {

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::wstring formatTimeMMSS(double seconds) {
    if (seconds < 0.0 || !std::isfinite(seconds)) seconds = 0.0;
    int total = static_cast<int>(std::floor(seconds + 1e-6));
    int mins = total / 60;
    int secs = total % 60;
    wchar_t buf[32];
    swprintf(buf, 32, L"%02d:%02d", mins, secs);
    return buf;
}

std::wstring formatTimeDetailed(double seconds) {
    if (seconds < 0.0 || !std::isfinite(seconds)) seconds = 0.0;
    int totalMs = static_cast<int>(std::round(seconds * 1000.0));
    int mins = totalMs / 60000;
    int secs = (totalMs % 60000) / 1000;
    int tenths = (totalMs % 1000) / 10;
    wchar_t buf[48];
    swprintf(buf, 48, L"%02d:%02d.%02d (%.2fs)", mins, secs, tenths, seconds);
    return buf;
}

static std::wstring quoteArg(const std::wstring& arg) {
    std::wstring out = L"\"";
    for (wchar_t c : arg) {
        if (c == L'"') out += L"\\\"";
        else out += c;
    }
    out += L"\"";
    return out;
}

std::wstring findToolExecutable(const std::wstring& exeName) {
    wchar_t selfPath[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, selfPath, MAX_PATH) > 0) {
        fs::path local = fs::path(selfPath).parent_path() / exeName;
        if (fs::exists(local)) return local.wstring();
    }
    wchar_t found[MAX_PATH] = {};
    if (SearchPathW(nullptr, exeName.c_str(), nullptr, MAX_PATH, found, nullptr) > 0) {
        return std::wstring(found);
    }
    return exeName;
}

bool runProcessCaptureStdout(const std::wstring& commandLine, std::string& outStdout, uint32_t* outExitCode) {
    outStdout.clear();
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hRead = nullptr;
    HANDLE hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 1 << 20)) {
        return false;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE); // ignored when no console
    si.hStdInput = nullptr;

    // Redirect stderr to NUL so child never blocks on stderr pipe.
    HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    if (hNul != INVALID_HANDLE_VALUE) {
        si.hStdError = hNul;
    }

    PROCESS_INFORMATION pi{};
    std::wstring cmdMutable = commandLine;
    BOOL ok = CreateProcessW(
        nullptr,
        cmdMutable.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi);

    CloseHandle(hWrite);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);

    if (!ok) {
        CloseHandle(hRead);
        return false;
    }

    char buffer[16384];
    DWORD bytesRead = 0;
    while (ReadFile(hRead, buffer, sizeof(buffer), &bytesRead, nullptr) && bytesRead > 0) {
        outStdout.append(buffer, bytesRead);
    }
    CloseHandle(hRead);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (outExitCode) *outExitCode = exitCode;
    return true;
}

static std::string unescapeFfprobeFlatValue(const std::string& raw) {
    std::string s = raw;
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        s = s.substr(1, s.size() - 2);
    }
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char next = s[++i];
            switch (next) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case '\\': out.push_back('\\'); break;
                case '"': out.push_back('"'); break;
                default: out.push_back(next); break;
            }
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

static std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool readTextFileAutoEncoding(const std::wstring& filePath, std::wstring& outText) {
    outText.clear();
    std::ifstream f(fs::path(filePath), std::ios::binary);
    if (!f) return false;
    std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (bytes.empty()) return true;

    // UTF-16 LE BOM
    if (bytes.size() >= 2 && static_cast<uint8_t>(bytes[0]) == 0xFF && static_cast<uint8_t>(bytes[1]) == 0xFE) {
        size_t count = (bytes.size() - 2) / 2;
        outText.resize(count);
        memcpy(outText.data(), bytes.data() + 2, count * 2);
        return true;
    }
    // UTF-16 BE BOM
    if (bytes.size() >= 2 && static_cast<uint8_t>(bytes[0]) == 0xFE && static_cast<uint8_t>(bytes[1]) == 0xFF) {
        size_t count = (bytes.size() - 2) / 2;
        outText.resize(count);
        for (size_t i = 0; i < count; ++i) {
            uint8_t hi = static_cast<uint8_t>(bytes[2 + i * 2]);
            uint8_t lo = static_cast<uint8_t>(bytes[2 + i * 2 + 1]);
            outText[i] = static_cast<wchar_t>((hi << 8) | lo);
        }
        return true;
    }
    // UTF-8 BOM
    size_t offset = 0;
    if (bytes.size() >= 3 &&
        static_cast<uint8_t>(bytes[0]) == 0xEF &&
        static_cast<uint8_t>(bytes[1]) == 0xBB &&
        static_cast<uint8_t>(bytes[2]) == 0xBF) {
        offset = 3;
    }

    const char* ptr = bytes.data() + offset;
    int len = static_cast<int>(bytes.size() - offset);

    // Try strict UTF-8 first
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ptr, len, nullptr, 0);
    if (wlen > 0) {
        outText.resize(wlen);
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ptr, len, outText.data(), wlen);
        return true;
    }

    // Fallback to GBK / System ANSI codepage (very common for Chinese .lrc files)
    UINT cp = 936; // GBK
    wlen = MultiByteToWideChar(cp, 0, ptr, len, nullptr, 0);
    if (wlen <= 0) {
        cp = CP_ACP;
        wlen = MultiByteToWideChar(cp, 0, ptr, len, nullptr, 0);
    }
    if (wlen > 0) {
        outText.resize(wlen);
        MultiByteToWideChar(cp, 0, ptr, len, outText.data(), wlen);
        return true;
    }
    return false;
}

void cleanupTempCover(TrackMetadata& meta) {
    if (!meta.extractedCoverPath.empty()) {
        std::error_code ec;
        fs::remove(fs::path(meta.extractedCoverPath), ec);
        meta.extractedCoverPath.clear();
        meta.coverIsTempFile = false;
    }
}

bool loadTrackMetadata(const std::wstring& audioPath, TrackMetadata& outMeta, std::wstring& outError) {
    cleanupTempCover(outMeta);
    outMeta = TrackMetadata{};
    outMeta.audioPath = audioPath;

    if (!fs::exists(fs::path(audioPath))) {
        outError = L"音频文件不存在: " + audioPath;
        return false;
    }

    std::wstring ffprobe = findToolExecutable(L"ffprobe.exe");
    std::wstring ffmpeg = findToolExecutable(L"ffmpeg.exe");

    std::wstring cmd = quoteArg(ffprobe) +
        L" -v error -print_format flat -show_format -show_streams " + quoteArg(audioPath);

    std::string stdoutData;
    uint32_t exitCode = 1;
    if (!runProcessCaptureStdout(cmd, stdoutData, &exitCode) || exitCode != 0) {
        outError = L"无法使用 ffprobe 读取该音频文件，请确认文件未损坏且 FFmpeg/FFprobe 已安装。";
        return false;
    }

    bool hasAudioStream = false;
    bool hasCoverStream = false;
    double formatDuration = 0.0;
    double streamDuration = 0.0;
    int audioSampleRate = 44100;
    int audioChannels = 2;
    std::string audioCodecName;

    std::unordered_map<std::string, std::string> formatTags;
    std::unordered_map<int, std::string> streamTypes;
    std::unordered_map<int, std::string> streamCodecs;
    std::unordered_map<int, std::unordered_map<std::string, std::string>> streamTags;

    std::istringstream iss(stdoutData);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string val = unescapeFfprobeFlatValue(line.substr(eq + 1));

        if (key == "format.duration") {
            try { formatDuration = std::stod(val); } catch (...) {}
        } else if (key.rfind("format.tags.", 0) == 0) {
            std::string tagKey = toLowerAscii(key.substr(12));
            if (formatTags.find(tagKey) == formatTags.end() || formatTags[tagKey].empty()) {
                formatTags[tagKey] = val;
            }
        } else if (key.rfind("streams.stream.", 0) == 0) {
            size_t dotAfterIdx = key.find('.', 15);
            if (dotAfterIdx == std::string::npos) continue;
            int sIdx = -1;
            try { sIdx = std::stoi(key.substr(15, dotAfterIdx - 15)); } catch (...) { continue; }
            std::string rest = key.substr(dotAfterIdx + 1);
            if (rest == "codec_type") {
                streamTypes[sIdx] = val;
                if (val == "audio") hasAudioStream = true;
                if (val == "video") hasCoverStream = true;
            } else if (rest == "codec_name") {
                streamCodecs[sIdx] = val;
            } else if (rest == "sample_rate") {
                try { audioSampleRate = std::stoi(val); } catch (...) {}
            } else if (rest == "channels") {
                try { audioChannels = std::stoi(val); } catch (...) {}
            } else if (rest == "duration") {
                try {
                    double d = std::stod(val);
                    if (d > streamDuration) streamDuration = d;
                } catch (...) {}
            } else if (rest.rfind("tags.", 0) == 0) {
                std::string tagKey = toLowerAscii(rest.substr(5));
                if (streamTags[sIdx].find(tagKey) == streamTags[sIdx].end() || streamTags[sIdx][tagKey].empty()) {
                    streamTags[sIdx][tagKey] = val;
                }
            }
        }
    }

    // Merge tags with strict priority: format.tags > audio stream tags (ignore video/cover stream tags like "Album cover"!)
    std::unordered_map<std::string, std::string> tags = formatTags;
    for (const auto& [sIdx, sType] : streamTypes) {
        if (sType != "audio") continue;
        if (audioCodecName.empty()) {
            auto cit = streamCodecs.find(sIdx);
            if (cit != streamCodecs.end()) audioCodecName = toLowerAscii(cit->second);
        }
        auto sit = streamTags.find(sIdx);
        if (sit == streamTags.end()) continue;
        for (const auto& [k, v] : sit->second) {
            if (!v.empty() && (tags.find(k) == tags.end() || tags[k].empty())) {
                tags[k] = v;
            }
        }
    }

    if (!hasAudioStream) {
        outError = L"所选文件中未检测到音频流。";
        return false;
    }

    outMeta.durationSec = (formatDuration > 0.05) ? formatDuration : streamDuration;
    if (outMeta.durationSec <= 0.05) {
        outError = L"无法读取音频文件的有效时长。";
        return false;
    }
    outMeta.sampleRate = audioSampleRate > 0 ? audioSampleRate : 44100;
    outMeta.channels = audioChannels > 0 ? audioChannels : 2;
    outMeta.audioCodecName = utf8ToWide(audioCodecName);

    // Title
    if (auto it = tags.find("title"); it != tags.end() && !it->second.empty()) {
        outMeta.title = utf8ToWide(it->second);
    } else {
        outMeta.title = fs::path(audioPath).stem().wstring();
    }

    // Artist
    for (const char* k : {"artist", "album_artist", "albumartist", "composer", "author"}) {
        auto it = tags.find(k);
        if (it != tags.end() && !it->second.empty()) {
            outMeta.artist = utf8ToWide(it->second);
            break;
        }
    }

    // Album (optional, shown cleanly in CoverLyricsBars header)
    if (auto it = tags.find("album"); it != tags.end() && !it->second.empty()) {
        outMeta.album = utf8ToWide(it->second);
    }

    // Lyrics from embedded tags (ID3v2 USLT -> lyrics-xxx / lyrics, Vorbis -> lyrics / unsyncedlyrics, MP4 -> lyrics)
    for (const auto& [k, v] : tags) {
        if (v.empty()) continue;
        if (k == "lyrics" || k == "unsyncedlyrics" || k == "unsynced_lyrics" ||
            k == "lyric" || k.rfind("lyrics-", 0) == 0 || k.rfind("lyrics_", 0) == 0 ||
            k == "uslt" || k == "sylt") {
            outMeta.lyricsText = utf8ToWide(v);
            break;
        }
    }

    // If no embedded lyrics, auto-check sibling .lrc file
    if (outMeta.lyricsText.empty()) {
        fs::path lrcPath = fs::path(audioPath).replace_extension(L".lrc");
        if (fs::exists(lrcPath)) {
            readTextFileAutoEncoding(lrcPath.wstring(), outMeta.lyricsText);
        }
    }

    // Normalize line endings for Win32 edit control (\r\n)
    if (!outMeta.lyricsText.empty()) {
        std::wstring norm;
        norm.reserve(outMeta.lyricsText.size() + 64);
        for (size_t i = 0; i < outMeta.lyricsText.size(); ++i) {
            wchar_t c = outMeta.lyricsText[i];
            if (c == L'\r') {
                if (i + 1 < outMeta.lyricsText.size() && outMeta.lyricsText[i + 1] == L'\n') ++i;
                norm += L"\r\n";
            } else if (c == L'\n') {
                norm += L"\r\n";
            } else {
                norm.push_back(c);
            }
        }
        outMeta.lyricsText = std::move(norm);
    }

    // Extract embedded cover art if present
    if (hasCoverStream) {
        std::error_code ec;
        fs::path tempDir = fs::temp_directory_path(ec);
        std::wstring fileName = L"motivemv_cover_" + std::to_wstring(GetCurrentProcessId()) +
                                L"_" + std::to_wstring(GetTickCount64()) + L".png";
        std::wstring tempFile = (tempDir / fileName).wstring();
        std::wstring extractCmd = quoteArg(ffmpeg) +
            L" -y -v error -i " + quoteArg(audioPath) +
            L" -an -map 0:v:0 -frames:v 1 -c:v png " + quoteArg(tempFile);
        std::string dummy;
        uint32_t ecCode = 1;
        if (runProcessCaptureStdout(extractCmd, dummy, &ecCode) && ecCode == 0 && fs::exists(fs::path(tempFile))) {
            outMeta.coverPath = tempFile;
            outMeta.extractedCoverPath = tempFile;
            outMeta.coverIsTempFile = true;
        }
    }

    // Fallback: sibling cover image in same directory
    if (outMeta.coverPath.empty()) {
        fs::path dir = fs::path(audioPath).parent_path();
        std::wstring stem = fs::path(audioPath).stem().wstring();
        const std::wstring candidates[] = {
            stem + L".jpg", stem + L".jpeg", stem + L".png", stem + L".webp",
            L"cover.jpg", L"cover.png", L"folder.jpg", L"folder.png"
        };
        for (const auto& name : candidates) {
            fs::path p = dir / name;
            if (fs::exists(p)) {
                outMeta.coverPath = p.wstring();
                outMeta.coverIsTempFile = false;
                break;
            }
        }
    }

    // Background image: check dedicated sibling bg image first, else default-initialize to cover art
    // (User can independently replace, sync with cover, or clear to pure AE dark gradient!)
    {
        fs::path dir = fs::path(audioPath).parent_path();
        std::wstring stem = fs::path(audioPath).stem().wstring();
        const std::wstring bgCandidates[] = {
            stem + L"_bg.jpg", stem + L"_bg.png", stem + L"_background.jpg", stem + L"_background.png",
            L"background.jpg", L"background.png", L"bg.jpg", L"bg.png"
        };
        for (const auto& name : bgCandidates) {
            fs::path p = dir / name;
            if (fs::exists(p)) {
                outMeta.backgroundPath = p.wstring();
                break;
            }
        }
        if (outMeta.backgroundPath.empty() && !outMeta.coverPath.empty()) {
            outMeta.backgroundPath = outMeta.coverPath;
        }
    }

    return true;
}

} // namespace motive
