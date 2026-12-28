#include "audio/ExternalFfmpegEncoder.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <fstream>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#endif

namespace
{
    // Passthrough has no decoder to catch a damaged render. Walk the RIFF
    // chunks without loading audio and require complete, nonempty PCM frames.
    bool hasWaveFrames(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        const auto length = file.tellg();
        if (!file || length < std::streamoff(12)) return false;
        unsigned char bytes[40]{};
        auto read = [&](std::uint64_t offset, int count)
        {
            file.seekg(static_cast<std::streamoff>(offset));
            return static_cast<bool>(file.read(reinterpret_cast<char*>(bytes), count));
        };
        auto u16 = [&](int i) -> std::uint32_t { return bytes[i] | (bytes[i+1] << 8); };
        auto u32 = [&](int i) { return u16(i) | (u16(i+2) << 16); };
        if (!read(0, 12) || std::memcmp(bytes, "RIFF", 4) || std::memcmp(bytes+8, "WAVE", 4))
            return false;
        const std::uint64_t end = 8ULL + u32(4);
        if (end > static_cast<std::uint64_t>(length)) return false;
        std::uint32_t alignment = 0;
        for (std::uint64_t at = 12; at + 8 <= end; )
        {
            if (!read(at, 8)) return false;
            const auto size = u32(4);
            at += 8;
            if (size > end - at) return false;
            if (!std::memcmp(bytes, "fmt ", 4))
            {
                if (size < 16 || !read(at, size >= 40 ? 40 : 16)) return false;
                auto format = u16(0);
                if (format == 0xfffe)
                {
                    if (size < 40 || u16(16) < 22) return false;
                    format = u32(24);
                }
                const auto channels = u16(2), bits = u16(14);
                alignment = u16(12);
                if ((format != 1 && format != 3) || (format == 3 && bits != 32 && bits != 64)
                    || !channels || !u32(4) || !bits || bits % 8 || bits > 64
                    || alignment != channels * (bits / 8)) return false;
            }
            else if (!std::memcmp(bytes, "data", 4))
                return alignment && size >= alignment && size % alignment == 0;
            at += size;
            at += size & 1u;
        }
        return false;
    }

    std::string quotePath(const std::filesystem::path& path)
    {
        return "\"" + path.string() + "\"";
    }

    std::string quoteArg(const std::string& value)
    {
        std::string escaped;

        for (char c : value)
        {
            if (c == '"')
                escaped += "\\\"";
            else
                escaped += c;
        }

        return "\"" + escaped + "\"";
    }

    void appendMetadata(std::ostringstream& command, const std::string& key, const std::string& value)
    {
        if (!value.empty())
            command << " -metadata " << key << "=" << quoteArg(value);
    }

    bool shouldAttachAlbumArt(const mw::audio::FfmpegEncodeRequest& request)
    {
        return request.format == mw::audio::EncodedAudioFormat::Mp3
            && !request.albumArtPath.empty();
    }

    std::string formatSecondsForFfmpeg(double seconds)
    {
        if (!std::isfinite(seconds))
            seconds = 0.0;

        std::ostringstream text;
        text << std::fixed << std::setprecision(6) << std::max(0.0, seconds);
        return text.str();
    }

#ifdef _WIN32
    std::wstring quotePathW(const std::filesystem::path& path)
    {
        return L"\"" + path.wstring() + L"\"";
    }

    std::wstring toWide(const std::string& value)
    {
        return std::filesystem::path(value).wstring();
    }

    std::wstring quoteArgW(const std::string& value)
    {
        std::wstring wide = toWide(value);
        std::wstring escaped;

        for (wchar_t c : wide)
        {
            if (c == L'"')
                escaped += L"\\\"";
            else
                escaped += c;
        }

        return L"\"" + escaped + L"\"";
    }

    void appendMetadataW(std::wostringstream& command, const std::string& key, const std::string& value)
    {
        if (!value.empty())
            command << L" -metadata " << toWide(key) << L"=" << quoteArgW(value);
    }

    std::wstring buildWindowsCommandLine(const mw::audio::FfmpegEncodeRequest& request)
    {
        std::wostringstream command;

        const bool attachAlbumArt = shouldAttachAlbumArt(request);

        command
            << quotePathW(request.ffmpegExePath)
            << L" -y"
            << L" -i "
            << quotePathW(request.inputWavPath);

        if (attachAlbumArt)
            command << L" -i " << quotePathW(request.albumArtPath) << L" -map 0:a:0 -map 1:v:0";

        appendMetadataW(command, "title", request.metadataTitle);
        appendMetadataW(command, "artist", request.metadataArtist);
        appendMetadataW(command, "album_artist", request.metadataAlbumArtist);
        appendMetadataW(command, "album", request.metadataAlbum);
        appendMetadataW(command, "genre", request.metadataGenre);
        appendMetadataW(command, "track", request.metadataTrackNumber);
        appendMetadataW(command, "date", request.metadataYear);

        if (request.outputChannels == 1 || request.outputChannels == 2)
            command << L" -ac " << request.outputChannels;

        switch (request.format)
        {
            case mw::audio::EncodedAudioFormat::Flac:
                command << L" -c:a flac";
                break;

            case mw::audio::EncodedAudioFormat::Mp3:
                command << L" -c:a libmp3lame -b:a " << request.mp3BitrateKbps << L"k";
                if (attachAlbumArt)
                {
                    command << L" -c:v copy -disposition:v attached_pic -id3v2_version 3";
                    command << L" -metadata:s:v " << toWide("title") << L"=" << quoteArgW("Album cover");
                    command << L" -metadata:s:v " << toWide("comment") << L"=" << quoteArgW("Cover (front)");
                }
                break;

            case mw::audio::EncodedAudioFormat::Ogg:
                command << L" -c:a libvorbis -b:a " << request.mp3BitrateKbps << L"k";
                break;

            case mw::audio::EncodedAudioFormat::M4a:
                command << L" -c:a aac -b:a " << request.mp3BitrateKbps << L"k -movflags +faststart";
                break;

            case mw::audio::EncodedAudioFormat::Wav:
            default:
                break;
        }

        command << L" " << quotePathW(request.outputPath);
        return command.str();
    }

    int runProcessWithTimeout(const mw::audio::FfmpegEncodeRequest& request, std::string& message)
    {
        auto commandLine = buildWindowsCommandLine(request);

        STARTUPINFOW startupInfo {};
        startupInfo.cb = sizeof(startupInfo);

        PROCESS_INFORMATION processInfo {};
        std::wstring mutableCommandLine = commandLine;

        const BOOL created = CreateProcessW(
            request.ffmpegExePath.wstring().c_str(),
            mutableCommandLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            nullptr,
            &startupInfo,
            &processInfo
        );

        if (!created)
        {
            const auto error = GetLastError();
            message = "Failed to start FFmpeg process. Windows error code: " + std::to_string(error);
            return -1;
        }

        const DWORD timeoutMs =
            request.timeoutSeconds <= 0
                ? 300000
                : static_cast<DWORD>(request.timeoutSeconds) * 1000u;

        const DWORD waitResult = WaitForSingleObject(processInfo.hProcess, timeoutMs);

        DWORD exitCode = 1;

        if (waitResult == WAIT_TIMEOUT)
        {
            TerminateProcess(processInfo.hProcess, 1);
            message = "FFmpeg timed out and was terminated.";
            exitCode = 1;
        }
        else if (waitResult == WAIT_OBJECT_0)
        {
            GetExitCodeProcess(processInfo.hProcess, &exitCode);
        }
        else
        {
            message = "Failed while waiting for FFmpeg process.";
            exitCode = 1;
        }

        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);

        return static_cast<int>(exitCode);
    }

    std::wstring buildWindowsTrimCommandLine(const mw::audio::FfmpegTrimRequest& request)
    {
        std::wostringstream command;

        command
            << quotePathW(request.ffmpegExePath)
            << L" -y"
            << L" -ss " << toWide(formatSecondsForFfmpeg(request.trimStartSeconds))
            << L" -t " << toWide(formatSecondsForFfmpeg(request.trimDurationSeconds))
            << L" -i "
            << quotePathW(request.inputPath)
            << L" -map 0:a:0 -vn -sn -dn";

        if (request.outputChannels == 1 || request.outputChannels == 2)
            command << L" -ac " << request.outputChannels;

        if (request.outputSampleRate > 0)
            command << L" -ar " << request.outputSampleRate;

        if (request.mciCompatibleWav)
            command << L" -sample_fmt s16";

        command << L" -c:a pcm_s16le";

        if (request.mciCompatibleWav)
            command << L" -rf64 never -f wav";

        command << L" " << quotePathW(request.outputWavPath);

        return command.str();
    }

    int runTrimProcessWithTimeout(const mw::audio::FfmpegTrimRequest& request, std::string& message)
    {
        auto commandLine = buildWindowsTrimCommandLine(request);

        STARTUPINFOW startupInfo {};
        startupInfo.cb = sizeof(startupInfo);

        PROCESS_INFORMATION processInfo {};
        std::wstring mutableCommandLine = commandLine;

        const BOOL created = CreateProcessW(
            request.ffmpegExePath.wstring().c_str(),
            mutableCommandLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            nullptr,
            &startupInfo,
            &processInfo
        );

        if (!created)
        {
            const auto error = GetLastError();
            message = "Failed to start FFmpeg trim process. Windows error code: " + std::to_string(error);
            return -1;
        }

        const DWORD timeoutMs =
            request.timeoutSeconds <= 0
                ? 300000
                : static_cast<DWORD>(request.timeoutSeconds) * 1000u;

        const DWORD waitResult = WaitForSingleObject(processInfo.hProcess, timeoutMs);

        DWORD exitCode = 1;

        if (waitResult == WAIT_TIMEOUT)
        {
            TerminateProcess(processInfo.hProcess, 1);
            message = "FFmpeg trim timed out and was terminated.";
            exitCode = 1;
        }
        else if (waitResult == WAIT_OBJECT_0)
        {
            GetExitCodeProcess(processInfo.hProcess, &exitCode);
        }
        else
        {
            message = "Failed while waiting for FFmpeg trim process.";
            exitCode = 1;
        }

        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);

        return static_cast<int>(exitCode);
    }

    std::wstring buildWindowsEnhancePreviewCommandLine(const mw::audio::FfmpegEnhancePreviewRequest& request)
    {
        std::wostringstream command;

        command
            << quotePathW(request.ffmpegExePath)
            << L" -y"
            << L" -i "
            << quotePathW(request.inputPath)
            << L" -map 0:a:0 -vn -sn -dn";

        if (!request.audioFilterChain.empty())
            command << L" -af " << quoteArgW(request.audioFilterChain);

        if (request.outputChannels == 1 || request.outputChannels == 2)
            command << L" -ac " << request.outputChannels;

        if (request.outputSampleRate > 0)
            command << L" -ar " << request.outputSampleRate;

        if (request.mciCompatibleWav)
            command << L" -sample_fmt s16";

        command << L" -c:a pcm_s16le";

        if (request.mciCompatibleWav)
            command << L" -rf64 never -f wav";

        command << L" " << quotePathW(request.outputWavPath);
        return command.str();
    }

    int runEnhancePreviewProcessWithTimeout(const mw::audio::FfmpegEnhancePreviewRequest& request, std::string& message)
    {
        auto commandLine = buildWindowsEnhancePreviewCommandLine(request);

        STARTUPINFOW startupInfo {};
        startupInfo.cb = sizeof(startupInfo);

        PROCESS_INFORMATION processInfo {};
        std::wstring mutableCommandLine = commandLine;

        const BOOL created = CreateProcessW(
            request.ffmpegExePath.wstring().c_str(),
            mutableCommandLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            nullptr,
            &startupInfo,
            &processInfo
        );

        if (!created)
        {
            const auto error = GetLastError();
            message = "Failed to start FFmpeg enhancement preview process. Windows error code: " + std::to_string(error);
            return -1;
        }

        const DWORD timeoutMs =
            request.timeoutSeconds <= 0
                ? 300000
                : static_cast<DWORD>(request.timeoutSeconds) * 1000u;

        const DWORD waitResult = WaitForSingleObject(processInfo.hProcess, timeoutMs);

        DWORD exitCode = 1;

        if (waitResult == WAIT_TIMEOUT)
        {
            TerminateProcess(processInfo.hProcess, 1);
            message = "FFmpeg enhancement preview timed out and was terminated.";
            exitCode = 1;
        }
        else if (waitResult == WAIT_OBJECT_0)
        {
            GetExitCodeProcess(processInfo.hProcess, &exitCode);
        }
        else
        {
            message = "Failed while waiting for FFmpeg enhancement preview process.";
            exitCode = 1;
        }

        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);

        return static_cast<int>(exitCode);
    }

#endif
}

namespace mw::audio
{
    bool ExternalFfmpegEncoder::validateRequest(const FfmpegEncodeRequest& request, std::string& errorMessage)
    {
        const bool wavPassthrough = request.format == EncodedAudioFormat::Wav
            && request.outputChannels == 2
            && request.inputWavPath == request.outputPath;

        std::error_code inputError;
        if (!std::filesystem::is_regular_file(request.inputWavPath, inputError)
            || std::filesystem::file_size(request.inputWavPath, inputError) < 12 || inputError)
        {
            errorMessage = "Missing or incomplete WAV input.";
            return false;
        }
        if (request.outputChannels != 1 && request.outputChannels != 2)
        {
            errorMessage = "Choose mono or stereo output.";
            return false;
        }
        if (wavPassthrough)
        {
            if (hasWaveFrames(request.inputWavPath)) return true;
            errorMessage = "WAV input has no complete readable PCM or floating-point frames.";
            return false;
        }

        if (request.ffmpegExePath.empty())
        {
            errorMessage = "FFmpeg executable path is empty.";
            return false;
        }

        if (!std::filesystem::exists(request.ffmpegExePath))
        {
            errorMessage = "FFmpeg executable was not found: " + request.ffmpegExePath.string();
            return false;
        }

        if (request.inputWavPath.empty() || !std::filesystem::exists(request.inputWavPath))
        {
            errorMessage = "Input WAV file was not found: " + request.inputWavPath.string();
            return false;
        }

        if (request.format == EncodedAudioFormat::Mp3 && !request.albumArtPath.empty() && !std::filesystem::exists(request.albumArtPath))
        {
            errorMessage = "Album art image file was not found: " + request.albumArtPath.string();
            return false;
        }

        if (request.outputPath.empty())
        {
            errorMessage = "Encoded output path is empty.";
            return false;
        }

        return true;
    }

    std::string ExternalFfmpegEncoder::buildCommandLine(const FfmpegEncodeRequest& request)
    {
        std::ostringstream command;

        const bool attachAlbumArt = shouldAttachAlbumArt(request);

        command
            << quotePath(request.ffmpegExePath)
            << " -y"
            << " -i "
            << quotePath(request.inputWavPath);

        if (attachAlbumArt)
            command << " -i " << quotePath(request.albumArtPath) << " -map 0:a:0 -map 1:v:0";

        appendMetadata(command, "title", request.metadataTitle);
        appendMetadata(command, "artist", request.metadataArtist);
        appendMetadata(command, "album_artist", request.metadataAlbumArtist);
        appendMetadata(command, "album", request.metadataAlbum);
        appendMetadata(command, "genre", request.metadataGenre);
        appendMetadata(command, "track", request.metadataTrackNumber);
        appendMetadata(command, "date", request.metadataYear);

        if (request.outputChannels == 1 || request.outputChannels == 2)
            command << " -ac " << request.outputChannels;

        switch (request.format)
        {
            case EncodedAudioFormat::Flac:
                command << " -c:a flac";
                break;

            case EncodedAudioFormat::Mp3:
                command << " -c:a libmp3lame -b:a " << request.mp3BitrateKbps << "k";
                if (attachAlbumArt)
                {
                    command << " -c:v copy -disposition:v attached_pic -id3v2_version 3";
                    command << " -metadata:s:v title=" << quoteArg("Album cover");
                    command << " -metadata:s:v comment=" << quoteArg("Cover (front)");
                }
                break;

            case EncodedAudioFormat::Ogg:
                command << " -c:a libvorbis -b:a " << request.mp3BitrateKbps << "k";
                break;

            case EncodedAudioFormat::M4a:
                command << " -c:a aac -b:a " << request.mp3BitrateKbps << "k -movflags +faststart";
                break;

            case EncodedAudioFormat::Wav:
            default:
                break;
        }

        command << " " << quotePath(request.outputPath);
        return command.str();
    }

    FfmpegEncodeResult ExternalFfmpegEncoder::encodeFromWav(const FfmpegEncodeRequest& request)
    {
        FfmpegEncodeResult result;
        result.commandLine = buildCommandLine(request);

        const bool wavPassthrough = request.format == EncodedAudioFormat::Wav
            && request.outputChannels == 2
            && request.inputWavPath == request.outputPath;

        if (wavPassthrough)
        {
            if (!validateRequest(request, result.message)) return result;
            result.success = true;
            result.exitCode = 0;
            result.message = "WAV selected; no FFmpeg conversion needed.";
            return result;
        }

        std::string errorMessage;
        if (!validateRequest(request, errorMessage))
        {
            result.success = false;
            result.message = errorMessage;
            return result;
        }

        if (std::filesystem::exists(request.outputPath) && !request.overwriteExistingFile)
        {
            result.success = false;
            result.message = "Encoded output already exists and overwrite is disabled.";
            return result;
        }

#ifdef _WIN32
        std::string processMessage;
        const int exitCode = runProcessWithTimeout(request, processMessage);
        result.exitCode = exitCode;
        result.success = (exitCode == 0);

        if (result.success)
            result.message = "FFmpeg conversion completed successfully.";
        else if (!processMessage.empty())
            result.message = processMessage;
        else
            result.message = "FFmpeg conversion failed with exit code: " + std::to_string(exitCode);

        return result;
#else
        const int exitCode = std::system(result.commandLine.c_str());
        result.exitCode = exitCode;
        result.success = (exitCode == 0);
        result.message = result.success ? "FFmpeg conversion completed successfully." : "FFmpeg conversion failed.";
        return result;
#endif
    }

    bool ExternalFfmpegEncoder::validateTrimRequest(const FfmpegTrimRequest& request, std::string& errorMessage)
    {
        if (request.ffmpegExePath.empty())
        {
            errorMessage = "FFmpeg executable path is empty.";
            return false;
        }

        if (!std::filesystem::exists(request.ffmpegExePath))
        {
            errorMessage = "FFmpeg executable was not found: " + request.ffmpegExePath.string();
            return false;
        }

        if (request.inputPath.empty() || !std::filesystem::exists(request.inputPath))
        {
            errorMessage = "Trim input file was not found: " + request.inputPath.string();
            return false;
        }

        if (request.outputWavPath.empty())
        {
            errorMessage = "Trim output WAV path is empty.";
            return false;
        }

        if (!std::isfinite(request.trimStartSeconds) || request.trimStartSeconds < 0.0)
        {
            errorMessage = "Trim start time is invalid.";
            return false;
        }

        if (!std::isfinite(request.trimDurationSeconds) || request.trimDurationSeconds <= 0.0)
        {
            errorMessage = "Trim duration is invalid.";
            return false;
        }

        return true;
    }

    std::string ExternalFfmpegEncoder::buildTrimCommandLine(const FfmpegTrimRequest& request)
    {
        std::ostringstream command;

        command
            << quotePath(request.ffmpegExePath)
            << " -y"
            << " -ss " << formatSecondsForFfmpeg(request.trimStartSeconds)
            << " -t " << formatSecondsForFfmpeg(request.trimDurationSeconds)
            << " -i "
            << quotePath(request.inputPath)
            << " -map 0:a:0 -vn -sn -dn";

        if (request.outputChannels == 1 || request.outputChannels == 2)
            command << " -ac " << request.outputChannels;

        if (request.outputSampleRate > 0)
            command << " -ar " << request.outputSampleRate;

        if (request.mciCompatibleWav)
            command << " -sample_fmt s16";

        command << " -c:a pcm_s16le";

        if (request.mciCompatibleWav)
            command << " -rf64 never -f wav";

        command << " " << quotePath(request.outputWavPath);

        return command.str();
    }

    FfmpegTrimResult ExternalFfmpegEncoder::trimToWav(const FfmpegTrimRequest& request)
    {
        FfmpegTrimResult result;
        result.commandLine = buildTrimCommandLine(request);

        std::string errorMessage;
        if (!validateTrimRequest(request, errorMessage))
        {
            result.success = false;
            result.message = errorMessage;
            return result;
        }

#ifdef _WIN32
        std::string processMessage;
        const int exitCode = runTrimProcessWithTimeout(request, processMessage);
        result.exitCode = exitCode;
        result.success = (exitCode == 0);

        if (result.success)
            result.message = "FFmpeg trim completed successfully.";
        else if (!processMessage.empty())
            result.message = processMessage;
        else
            result.message = "FFmpeg trim failed with exit code: " + std::to_string(exitCode);

        return result;
#else
        const int exitCode = std::system(result.commandLine.c_str());
        result.exitCode = exitCode;
        result.success = (exitCode == 0);
        result.message = result.success ? "FFmpeg trim completed successfully." : "FFmpeg trim failed.";
        return result;
#endif
    }


    bool ExternalFfmpegEncoder::validateEnhancePreviewRequest(const FfmpegEnhancePreviewRequest& request, std::string& errorMessage)
    {
        if (request.ffmpegExePath.empty())
        {
            errorMessage = "FFmpeg executable path is empty.";
            return false;
        }

        if (!std::filesystem::exists(request.ffmpegExePath))
        {
            errorMessage = "FFmpeg executable was not found: " + request.ffmpegExePath.string();
            return false;
        }

        if (request.inputPath.empty() || !std::filesystem::exists(request.inputPath))
        {
            errorMessage = "Enhancement preview input file was not found: " + request.inputPath.string();
            return false;
        }

        if (request.outputWavPath.empty())
        {
            errorMessage = "Enhancement preview output WAV path is empty.";
            return false;
        }

        if (request.audioFilterChain.empty())
        {
            errorMessage = "Enhancement preview filter chain is empty.";
            return false;
        }

        return true;
    }

    std::string ExternalFfmpegEncoder::buildEnhancePreviewCommandLine(const FfmpegEnhancePreviewRequest& request)
    {
        std::ostringstream command;

        command
            << quotePath(request.ffmpegExePath)
            << " -y"
            << " -i "
            << quotePath(request.inputPath)
            << " -map 0:a:0 -vn -sn -dn";

        if (!request.audioFilterChain.empty())
            command << " -af " << quoteArg(request.audioFilterChain);

        if (request.outputChannels == 1 || request.outputChannels == 2)
            command << " -ac " << request.outputChannels;

        if (request.outputSampleRate > 0)
            command << " -ar " << request.outputSampleRate;

        if (request.mciCompatibleWav)
            command << " -sample_fmt s16";

        command << " -c:a pcm_s16le";

        if (request.mciCompatibleWav)
            command << " -rf64 never -f wav";

        command << " " << quotePath(request.outputWavPath);
        return command.str();
    }

    FfmpegEnhancePreviewResult ExternalFfmpegEncoder::enhancePreviewToWav(const FfmpegEnhancePreviewRequest& request)
    {
        FfmpegEnhancePreviewResult result;
        result.commandLine = buildEnhancePreviewCommandLine(request);

        std::string errorMessage;
        if (!validateEnhancePreviewRequest(request, errorMessage))
        {
            result.success = false;
            result.message = errorMessage;
            return result;
        }

#ifdef _WIN32
        std::string processMessage;
        const int exitCode = runEnhancePreviewProcessWithTimeout(request, processMessage);
        result.exitCode = exitCode;
        result.success = (exitCode == 0);

        if (result.success)
            result.message = "FFmpeg enhancement preview completed successfully.";
        else if (!processMessage.empty())
            result.message = processMessage;
        else
            result.message = "FFmpeg enhancement preview failed with exit code: " + std::to_string(exitCode);

        return result;
#else
        const int exitCode = std::system(result.commandLine.c_str());
        result.exitCode = exitCode;
        result.success = (exitCode == 0);
        result.message = result.success ? "FFmpeg enhancement preview completed successfully." : "FFmpeg enhancement preview failed.";
        return result;
#endif
    }

}
