#include "audio/SoundFontPresetReader.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <limits>
#include <string>
#include <utility>
#include <system_error>
#include <vector>

namespace
{
    // SoundFont 2 (.sf2 and compressed-sample .sf3) stores presets in the
    // RIFF sfbk/LIST(pdta)/phdr chunk. Never load the sample data into RAM.
    constexpr std::uint64_t presetHeaderBytes = 38;
    constexpr std::uint64_t maxPresetHeaders = 65536;

    std::uint32_t little32(const unsigned char* bytes)
    {
        return static_cast<std::uint32_t>(bytes[0])
            | (static_cast<std::uint32_t>(bytes[1]) << 8)
            | (static_cast<std::uint32_t>(bytes[2]) << 16)
            | (static_cast<std::uint32_t>(bytes[3]) << 24);
    }

    std::uint16_t little16(const unsigned char* bytes)
    {
        return static_cast<std::uint16_t>(static_cast<unsigned>(bytes[0])
            | (static_cast<unsigned>(bytes[1]) << 8));
    }

    bool readAt(std::ifstream& file, std::uint64_t offset, unsigned char* out, std::size_t count)
    {
        if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max()))
            return false;

        file.clear();
        file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        if (!file)
            return false;

        return static_cast<bool>(file.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(count)));
    }

    bool matches(const unsigned char* bytes, const char* fourcc)
    {
        return bytes[0] == static_cast<unsigned char>(fourcc[0])
            && bytes[1] == static_cast<unsigned char>(fourcc[1])
            && bytes[2] == static_cast<unsigned char>(fourcc[2])
            && bytes[3] == static_cast<unsigned char>(fourcc[3]);
    }

    std::string nameOf(const unsigned char* bytes)
    {
        std::string name;
        for (std::size_t i = 0; i < 20 && bytes[i] != 0; ++i)
            name.push_back(static_cast<char>(bytes[i]));
        while (!name.empty() && (name.back() == ' ' || name.back() == '\t'))
            name.pop_back();
        return name;
    }

    std::vector<mw::audio::SoundFontPreset> parsePresets(
        std::ifstream& file, std::uint64_t dataStart, std::uint64_t dataSize)
    {
        std::vector<mw::audio::SoundFontPreset> presets;
        if (dataSize < 2 * presetHeaderBytes || dataSize % presetHeaderBytes != 0
            || dataSize / presetHeaderBytes > maxPresetHeaders)
            return presets;

        const auto count = dataSize / presetHeaderBytes;
        std::array<unsigned char, 38> record{};
        if (!readAt(file, dataStart + (count - 1) * presetHeaderBytes, record.data(), record.size())
            || nameOf(record.data()) != "EOP")
            return {};

        presets.reserve(static_cast<std::size_t>(count - 1));
        for (std::uint64_t i = 0; i + 1 < count; ++i)
        {
            if (!readAt(file, dataStart + i * presetHeaderBytes, record.data(), record.size()))
                return {};

            const auto name = nameOf(record.data());
            if (name.empty() || name == "EOP")
                continue;

            mw::audio::SoundFontPreset preset;
            preset.name = name;
            preset.program = static_cast<int>(little16(record.data() + 20));
            preset.bank = static_cast<int>(little16(record.data() + 22));
            if (preset.program <= 127)
                presets.push_back(std::move(preset));
        }
        std::sort(presets.begin(), presets.end(), [](const auto& a, const auto& b)
        {
            if (a.bank != b.bank) return a.bank < b.bank;
            if (a.program != b.program) return a.program < b.program;
            return a.name < b.name;
        });
        return presets;
    }

    std::vector<mw::audio::SoundFontPreset> findPhdr(
        std::ifstream& file, std::uint64_t start, std::uint64_t end)
    {
        // Bounded RIFF traversal: LIST(pdta) contains subchunks; a byte scan
        // could mistake arbitrary sample data for a preset header.
        for (std::uint64_t cursor = start; cursor <= end && end - cursor >= 8; )
        {
            std::array<unsigned char, 8> chunk{};
            if (!readAt(file, cursor, chunk.data(), chunk.size()))
                return {};
            const std::uint64_t size = little32(chunk.data() + 4);
            const std::uint64_t payload = cursor + 8;
            if (size > end - payload)
                return {};
            if (matches(chunk.data(), "phdr"))
                return parsePresets(file, payload, size);

            const auto paddedSize = size + (size & 1ULL);
            if (paddedSize > end - payload)
                return {};
            cursor = payload + paddedSize;
        }
        return {};
    }
}

namespace mw::audio
{
    std::vector<SoundFontPreset> SoundFontPresetReader::readPresets(const std::filesystem::path& sf2Path)
    {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(sf2Path, ec))
            return {};

        const std::uint64_t fileSize = std::filesystem::file_size(sf2Path, ec);
        if (ec || fileSize < 12)
            return {};

        std::ifstream file(sf2Path, std::ios::binary);
        if (!file)
            return {};

        std::array<unsigned char, 12> riff{};
        if (!readAt(file, 0, riff.data(), riff.size())
            || !matches(riff.data(), "RIFF") || !matches(riff.data() + 8, "sfbk"))
            return {};

        const std::uint64_t riffEnd = 8ULL + little32(riff.data() + 4);
        if (riffEnd > fileSize || riffEnd < 12)
            return {};

        for (std::uint64_t cursor = 12; cursor <= riffEnd && riffEnd - cursor >= 8; )
        {
            std::array<unsigned char, 8> chunk{};
            if (!readAt(file, cursor, chunk.data(), chunk.size()))
                return {};
            const std::uint64_t size = little32(chunk.data() + 4);
            const std::uint64_t payload = cursor + 8;
            if (size > riffEnd - payload)
                return {};

            if (matches(chunk.data(), "LIST") && size >= 4)
            {
                std::array<unsigned char, 4> listType{};
                if (!readAt(file, payload, listType.data(), listType.size()))
                    return {};
                if (matches(listType.data(), "pdta"))
                    return findPhdr(file, payload + 4, payload + size);
            }

            const auto paddedSize = size + (size & 1ULL);
            if (paddedSize > riffEnd - payload)
                return {};
            cursor = payload + paddedSize;
        }
        return {};
    }
}
