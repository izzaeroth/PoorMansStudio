#pragma once

#include <filesystem>
#include <vector>

namespace mw::audio
{
    // Only real, readable SoundFont files are offered by the UI.
    // Missing project assignments remain project metadata, never catalog items.
    class SoundFontLibraryCatalog
    {
    public:
        static bool isAvailable(const std::filesystem::path& file);
        static std::vector<std::filesystem::path> scan(
            const std::filesystem::path& directory,
            const std::filesystem::path& selectedExternalFile = {});
    };
}
