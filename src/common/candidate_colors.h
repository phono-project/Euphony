#pragma once

namespace euphony {
// Traditional evidence contributes to ranking but never changes the tint.
constexpr unsigned candidateTint(bool model, bool user, bool english) {
    return unsigned(model) | (unsigned(user)<<1) | (unsigned(english)<<2);
}
struct CandidateColor { const char *key, *light, *dark; };
inline constexpr CandidateColor candidateColors[] = {
    {"background_color", "#FAFBFF", "#282828"},
    {"model_candidate_color", "#DFF2E5", "#204532"},
    {"user_candidate_color", "#FBE4EC", "#442D50"},
    {"model_user_candidate_color", "#FFA6CB", "#77294F"},
    {"english_candidate_color", "#FFF2C6", "#514627"},
    {"model_english_candidate_color", "#D0EBFA", "#21465D"},
    {"user_english_candidate_color", "#FFDDC1", "#603D2A"},
    {"model_user_english_candidate_color", "#E5D6FF", "#493568"},
};
}
