#pragma once

#include <filesystem>
#include <optional>

#include "core/Project.h"

namespace mw::import_export
{
    class MidiImporter
    {
    public:
        static std::optional<mw::core::Project> importFromFile(const std::filesystem::path& filePath, std::string* warning = nullptr);
    };
}
