#pragma once
#include <memory>
#include <functional>
#include <nlohmann/json.hpp>

namespace euphony {
struct Request;
struct Result;
// Called serially by the broker. Inference runs on the owned worker, and results
// are applied only while handling a request on the broker thread.
class Engine {
public:
    explicit Engine(const nlohmann::json& config);
    // Inject an inference implementation for deterministic worker/IPC tests.
    Engine(const nlohmann::json& config, std::function<Result(const Request&)> inference);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    // Prepare files outside the broker lock. Apply serially, taking the latest
    // learning snapshot immediately before persistence and publication.
    struct Change;
    static std::shared_ptr<Change> prepare(const nlohmann::json& current, nlohmann::json next, bool reloadModel = false);
    void apply(Change& change, const std::function<void()>& persist);
    nlohmann::json handle(const nlohmann::json& request);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
