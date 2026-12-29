#pragma once
#include <filesystem>
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <unordered_map>

struct phono_engine;
struct phono_session;

namespace euphony {
using Frequencies = std::unordered_map<std::string,uint32_t>;

// Broker opens one store at startup. After that only the inference worker
// changes the binding and persists edits. The broker reads snapshots only.
class Lexicon {
public:
    Lexicon();
    ~Lexicon();
    Frequencies open(const std::filesystem::path& directory);
    bool change(const std::string& reading, const std::string& word, uint32_t count);
    void attach(phono_engine*, phono_session*);
    void detach();
    void pause(bool);
    nlohmann::json status() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
