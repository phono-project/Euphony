#pragma once
#include "dictionary.h"
#include "traditional.h"
#include <filesystem>
#include <memory>

namespace euphony {
// Only the serialized engine thread accesses these handles. Each composition
// owns a separate incremental decoder, never a pointer into a borrowed view.
class Traditional {
    struct Runtime;
    std::shared_ptr<Runtime> runtime_;
public:
    Traditional(const std::filesystem::path& directory, const std::string& dict,
                const std::string& lm, const std::string& scheme);
    void userWord(const std::string& reading, const std::string& text, bool add);
    void enable(bool enabled);
    std::vector<std::string> readings(std::string_view pair) const;

    class Context {
        std::shared_ptr<Runtime> runtime_;
        et_context* context_ = nullptr;
        std::string keys_, history_;
    public:
        explicit Context(const Traditional&);
        ~Context();
        Context(const Context&) = delete;
        Context& operator=(const Context&) = delete;
        std::vector<DictionaryCandidate> lookup(const std::string& keys, const std::string& history);
    };
};
}
