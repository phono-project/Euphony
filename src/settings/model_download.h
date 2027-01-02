#pragma once

#include <filesystem>
#include <functional>
#include <stop_token>

#include <nlohmann/json.hpp>

namespace euphony {

using ModelDownloadProgress = std::function<void(const nlohmann::json&)>;

// Download and install the pinned model and recall dictionary into the
// current user's Euphony data directory. The returned object contains the
// two unpacked directories and the sources that succeeded.
nlohmann::json download_models(const std::filesystem::path& executable_directory,
    const ModelDownloadProgress& progress = {}, std::stop_token stop = {});

}
