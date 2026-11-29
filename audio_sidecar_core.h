#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <vector>

namespace jcut::audio {

// Call with paths resolved against the same media root. Matching sidecars
// contain another treatment of the same recording, so share its transcript.
inline bool isWavSidecarForSource(const std::filesystem::path& source,
                                  const std::filesystem::path& candidate)
{
    const auto normalizedSource = source.lexically_normal();
    const auto normalizedCandidate = candidate.lexically_normal();
    if (normalizedSource.empty() || normalizedCandidate.empty() ||
        normalizedSource == normalizedCandidate ||
        normalizedSource.parent_path() != normalizedCandidate.parent_path()) {
        return false;
    }
    std::string extension = normalizedCandidate.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const std::string stem = normalizedSource.stem().string();
    const std::string candidateStem = normalizedCandidate.stem().string();
    return extension == ".wav" && !stem.empty() &&
        candidateStem.compare(0, stem.size(), stem) == 0 &&
        (candidateStem.size() == stem.size() ||
         std::string("_.- ").find(candidateStem[stem.size()]) != std::string::npos);
}

// Processed sidecars live beside their source: clip.wav, clip_denoised.wav,
// clip.master.wav, etc. Do not recurse into review excerpts or training data.
inline std::vector<std::string> discoverWavSidecars(
    const std::filesystem::path& source)
{
    namespace fs = std::filesystem;
    std::vector<std::string> paths;
    const std::string stem = source.stem().string();
    if (stem.empty()) return paths;
    std::error_code error;
    const fs::path directory = source.has_parent_path()
        ? source.parent_path() : fs::path(".");
    fs::directory_iterator it(directory, fs::directory_options::skip_permission_denied, error);
    const fs::directory_iterator end;
    while (!error && it != end) {
        const fs::path path = it->path();
        std::error_code entryError;
        if (isWavSidecarForSource(directory / source.filename(), path) &&
            it->is_regular_file(entryError)) {
            paths.push_back(path.lexically_normal().string());
        }
        it.increment(error);
    }
    std::sort(paths.begin(), paths.end());
    return paths;
}

} // namespace jcut::audio
