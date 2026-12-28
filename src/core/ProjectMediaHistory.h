#pragma once
#include "core/Project.h"

namespace mw::core
{
    // Saving updates media in place. Keep edits (including trims and placement)
    // from the snapshot, and transplant only committed storage information.
    inline bool rebaseHistoryMedia(Project& snapshot, const Project& before,
                                   const Project& saved, bool moved)
    {
        const auto& oldClips = before.getAudioClips();
        const auto& newClips = saved.getAudioClips();
        if (oldClips.size() != newClips.size()) return false;

        for (auto& clip : snapshot.getAudioClips())
        {
            const auto& path = clip.projectRelativePath;
            if (path.empty()) continue;
            std::size_t match = oldClips.size();
            for (std::size_t i = 0; i < oldClips.size(); ++i)
            {
                if (oldClips[i].projectRelativePath != path) continue;
                match = i;
                if (oldClips[i].id == clip.id) break;
            }
            if (match == oldClips.size())
            {
                // A removed clip was never copied to the new folder. A relative
                // name there could resolve to unrelated audio.
                if (moved && path.is_relative()) return false;
                continue;
            }
            const auto& replacement = newClips[match];
            if (!moved && replacement.projectRelativePath == path) continue;
            clip.projectRelativePath = replacement.projectRelativePath;
            clip.originalSourcePath = replacement.originalSourcePath;
            clip.savedFormat = replacement.savedFormat;
            clip.durationSamples = replacement.durationSamples;
            clip.sampleRate = replacement.sampleRate;
            clip.channelCount = replacement.channelCount;
            clip.bitDepth = replacement.bitDepth;
            clip.sizeBytes = replacement.sizeBytes;
            clip.missingMedia = replacement.missingMedia;
            normalizeAudioClipTrim(clip);
        }
        snapshot.setName(saved.getName());
        return true;
    }
}
