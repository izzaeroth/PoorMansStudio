#include "audio/SoundFontLibraryCatalog.h"
#include "audio/SoundFontPresetReader.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <system_error>

namespace
{
    bool hasSoundFontExtension(const std::filesystem::path& file)
    {
        auto ext = file.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c)
        {
            return static_cast<char>(std::tolower(c));
        });
        return ext == ".sf2" || ext == ".sf3";
    }
}

namespace mw::audio
{
    bool SoundFontLibraryCatalog::isAvailable(const std::filesystem::path& file)
    {
        if (file.empty() || !hasSoundFontExtension(file))
            return false;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(file, ec) || ec)
            return false;
        return !SoundFontPresetReader::readPresets(file).empty();
    }

    std::vector<std::filesystem::path> SoundFontLibraryCatalog::scan(
        const std::filesystem::path& directory,
        const std::filesystem::path& selectedExternalFile)
    {
        std::vector<std::filesystem::path> result;
        std::error_code ec;
        std::filesystem::directory_iterator it(directory,
            std::filesystem::directory_options::skip_permission_denied, ec);
        const std::filesystem::directory_iterator end;
        while (!ec && it != end)
        {
            const auto path = it->path();
            if (isAvailable(path))
                result.push_back(path);
            it.increment(ec);
        }
        // An explicitly chosen SoundFont may live outside the workspace.
        if (isAvailable(selectedExternalFile))
        {
            const auto equalPath = [&selectedExternalFile](const std::filesystem::path& candidate)
            {
                std::error_code a, b;
                const auto ca = std::filesystem::weakly_canonical(candidate, a);
                const auto cb = std::filesystem::weakly_canonical(selectedExternalFile, b);
                return !a && !b && ca == cb;
            };
            if (std::none_of(result.begin(), result.end(), equalPath))
                result.push_back(selectedExternalFile);
        }
        std::sort(result.begin(), result.end(), [](const auto& a, const auto& b)
        {
            return a.filename().string() < b.filename().string();
        });
        return result;
    }
}
