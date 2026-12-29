#pragma once
#include "presentation.h"
#include <nlohmann/json_fwd.hpp>

namespace euphony {
struct Api;
struct Candidate {
    std::string text, commit, pinyin;
    bool model = false;
    size_t consumed = 0;
    std::vector<CandidatePiece> pieces;
    bool user = false;
    bool preferred = false;
    bool english = false;
    bool traditional = false;
    uint32_t frequency = 0;
    // Deletion targets the matched user record, not the winning action's reading.
    std::string userReading;
    bool operator==(const Candidate&) const = default;
};

std::vector<Candidate> rankCandidates(Api* api, const nlohmann::json& config, size_t length,
    const std::vector<Candidate>& models, const std::vector<Candidate>& english,
    const std::vector<Candidate>& dictionary);
}
