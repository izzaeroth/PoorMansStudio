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

    // Follow actual preset -> instrument -> sample links. Cache only the small
    // indexed tables, never the sample payload (which may be compressed SF3).
    struct SoundFontTables
    {
        using Bytes = std::vector<unsigned char>;
        Bytes phdr, pbag, pgen, inst, ibag, igen, shdr;
        std::uint64_t sampleBytes = 0;

        bool load(std::ifstream& file, const unsigned char* name, std::uint64_t offset, std::uint64_t size)
        {
            auto table = [&](Bytes& dest, unsigned width)
            {
                if (!dest.empty() || !size || size % width || size / width > 65536) return false;
                dest.resize(static_cast<std::size_t>(size));
                return readAt(file, offset, dest.data(), dest.size());
            };
            if (matches(name, "phdr")) return table(phdr, 38);
            if (matches(name, "pbag")) return table(pbag, 4);
            if (matches(name, "pgen")) return table(pgen, 4);
            if (matches(name, "inst")) return table(inst, 22);
            if (matches(name, "ibag")) return table(ibag, 4);
            if (matches(name, "igen")) return table(igen, 4);
            if (matches(name, "shdr")) return table(shdr, 46);
            return true;
        }

        // The terminal header and bag delimit the final zone. Ignore global
        // zones, which have no instrument/sample generator of their own.
        static std::vector<bool> linked(const Bytes& headers, unsigned width, unsigned indexOffset,
                                        const Bytes& bags, const Bytes& generators, unsigned opcode,
                                        const std::vector<bool>& targets)
        {
            const auto count = headers.size() / width;
            if (count < 2 || bags.empty() || targets.empty()) return {};
            std::vector<bool> ok(count - 1);
            for (std::size_t i = 0; i + 1 < count; ++i)
            {
                const auto* header = headers.data() + i * width;
                const auto first = little16(header + indexOffset);
                const auto limit = little16(header + width + indexOffset);
                if (first > limit || limit >= bags.size()/4) return {};
                for (unsigned zone = first; zone < limit; ++zone)
                {
                    const auto begin = little16(bags.data() + zone*4);
                    const auto end = little16(bags.data() + (zone+1)*4);
                    if (begin > end || end > generators.size()/4) return {};
                    if (begin == end) continue;
                    const auto* gen = generators.data() + (end-1)*4;
                    if (little16(gen) != opcode) continue;
                    const auto target = little16(gen+2);
                    if (target < targets.size() && targets[target]) ok[i] = true;
                }
            }
            return ok;
        }

        bool hasLinkedSample() const
        {
            if (sampleBytes < 2 || shdr.size() < 92) return false;
            std::vector<bool> samples(shdr.size()/46 - 1);
            for (std::size_t i = 0; i < samples.size(); ++i)
            {
                const auto* h = shdr.data() + i*46;
                const auto start = little32(h+20), end = little32(h+24);
                const auto type = little16(h+44);
                const auto limit = (type & 0x10) ? sampleBytes : sampleBytes/2;
                samples[i] = end > start && end <= limit && little32(h+36) > 0 && (type & 0xf) != 0;
            }
            const auto instruments = linked(inst, 22, 20, ibag, igen, 53, samples);
            const auto presets = linked(phdr, 38, 24, pbag, pgen, 41, instruments);
            for (std::size_t i = 0; i < presets.size(); ++i)
            {
                const auto* h = phdr.data()+i*38;
                if (presets[i] && little16(h+20) <= 127 && !nameOf(h).empty() && nameOf(h) != "EOP")
                    return true;
            }
            return false;
        }
    };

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
    std::vector<SoundFontPreset> readDirectory(const std::filesystem::path& sf2Path, bool verifyMedia)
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

        SoundFontTables tables;
        std::vector<SoundFontPreset> presets;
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
                const bool data = matches(listType.data(), "pdta");
                if (data)
                {
                    presets = findPhdr(file, payload + 4, payload + size);
                    if (!verifyMedia) return presets;
                }
                if (data || matches(listType.data(), "sdta"))
                {
                    const auto end = payload + size;
                    for (auto offset = payload + 4; end - offset >= 8; )
                    {
                        if (!readAt(file, offset, chunk.data(), 8)) return {};
                        const std::uint64_t n = little32(chunk.data()+4);
                        const auto step = 8 + n + (n & 1);
                        if (step > end - offset) return {};
                        if (!data && matches(chunk.data(), "smpl")) tables.sampleBytes = n;
                        if (data && !tables.load(file, chunk.data(), offset+8, n)) return {};
                        offset += step;
                    }
                }
            }

            const auto paddedSize = size + (size & 1ULL);
            if (paddedSize > riffEnd - payload)
                return {};
            cursor = payload + paddedSize;
        }
        if (!tables.hasLinkedSample()) return {};
        return presets;
    }

    std::vector<SoundFontPreset> SoundFontPresetReader::readPresets(const std::filesystem::path& path)
    {
        return readDirectory(path, false);
    }

    bool SoundFontPresetReader::hasInstrumentData(const std::filesystem::path& path)
    {
        return !readDirectory(path, true).empty();
    }
}
