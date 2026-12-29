#pragma once
#include <cstdint>
#include <nlohmann/json.hpp>

namespace euphony::tsf {
// Retain only the latest provisional list. Repeated polls and fast typing
// must not extend the deadline indefinitely. Never delay preedit or commits.
class CandidateBuffer {
    using Json = nlohmann::json;
    Json latest_;
    std::uint64_t started_ = 0;
    std::uint64_t released_ = 0;
public:
    bool waiting() const { return !latest_.is_null(); }
    void reset() { latest_=nullptr; released_=0; }

    bool defer(const Json& reply, std::uint64_t now) {
        const auto generation=reply.value("candidate_generation",std::uint64_t{});
        const auto delay=reply.value("candidate_wait_ms",0);
        if (!generation || !reply.value("pending",false) || delay<=0) {
            reset();
            return false;
        }
        if (generation==released_) return false;
        if (!waiting()) started_=now;
        latest_=reply;
        return true;
    }
    bool due(std::uint64_t now) const {
        return waiting() && now-started_>=latest_.at("candidate_wait_ms").get<unsigned>();
    }
    Json release() {
        released_=latest_.at("candidate_generation").get<std::uint64_t>();
        Json result;
        result.swap(latest_);
        return result;
    }
};
}
