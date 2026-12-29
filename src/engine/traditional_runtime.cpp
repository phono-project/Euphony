#include "traditional_runtime.h"
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace euphony {
namespace {
void check(int status) {
    if (status != ET_OK) throw std::runtime_error("Traditional engine error " + std::to_string(status));
}
int profile(const std::string& name) {
    static const std::unordered_map<std::string,int> schemes{
        {"",ET_PINYIN},{"ziranma",ET_ZIRANMA},{"ms",ET_MS},{"ziguang",ET_ZIGUANG},
        {"abc",ET_ABC},{"zhongwenzhixing",ET_ZHONGWENZHIXING},
        {"pinyinjiajia",ET_PINYINJIAJIA},{"xiaohe",ET_XIAOHE}};
    return schemes.at(name);
}
}
struct Traditional::Runtime {
#ifdef _WIN32
    HMODULE module = nullptr;
#else
    void* module = nullptr;
#endif
    const et_api* api = nullptr;
    et_engine* engine = nullptr;
    ~Runtime() {
        if (engine) api->close(engine);
#ifdef _WIN32
        if (module) FreeLibrary(module);
#else
        if (module) dlclose(module);
#endif
    }
};

Traditional::Traditional(const std::filesystem::path& directory, const std::string& dict,
                         const std::string& lm, const std::string& scheme)
    : runtime_(std::make_shared<Runtime>()) {
    auto& r = *runtime_;
#ifdef _WIN32
    r.module = LoadLibraryExW((directory / L"EuphonyTraditional.dll").c_str(), nullptr,
                               LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto get = r.module ? reinterpret_cast<et_get_api_fn>(GetProcAddress(r.module,"euphony_traditional_get_api")) : nullptr;
#else
    r.module = dlopen((directory / "EuphonyTraditional.so").c_str(), RTLD_NOW | RTLD_LOCAL);
    auto get = r.module ? reinterpret_cast<et_get_api_fn>(dlsym(r.module,"euphony_traditional_get_api")) : nullptr;
#endif
    if (!get || !(r.api = get(ET_ABI))) throw std::runtime_error("Missing or incompatible EuphonyTraditional library");
    if (r.api->open(dict.c_str(),lm.c_str(),profile(scheme),&r.engine) != ET_OK)
        throw std::runtime_error("Cannot load libime dictionary or language model");
}

void Traditional::userWord(const std::string& reading, const std::string& text, bool add) {
    auto& r = *runtime_;
    const auto result = r.api->user_word(r.engine,reading.c_str(),text.c_str(),add);
    // Nonstandard readings remain available through Euphony's rule index.
    if (result != ET_INVALID) check(result);
}
void Traditional::enable(bool enabled) {
    check(runtime_->api->enable_user_words(runtime_->engine,enabled));
}
std::vector<std::string> Traditional::readings(std::string_view pair) const {
    const char* const* list = nullptr;
    check(runtime_->api->readings(runtime_->engine,std::string(pair).c_str(),&list));
    std::vector<std::string> result;
    for (; *list; ++list) result.emplace_back(*list);
    return result;
}

Traditional::Context::Context(const Traditional& owner) : runtime_(owner.runtime_) {
    check(runtime_->api->create(runtime_->engine,&context_));
}
Traditional::Context::~Context() { runtime_->api->destroy(context_); }

std::vector<DictionaryCandidate> Traditional::Context::lookup(const std::string& keys, const std::string& history) {
    const auto* api = runtime_->api;
    // Broker owns splits (including model and rule-only selections). Decode
    // only the editable suffix and include the confirmed prefix in LM history.
    // Long compositions can exceed a single decoder input. Return prefix
    // candidates for them and let the broker retain the remaining keys.
    const auto input=keys.substr(0,ET_MAX_KEYS);
    if (!input.starts_with(keys_)) {
        check(api->edit(context_,ET_CLEAR,0));
        keys_.clear();
        history_.clear();
    }
    const auto tail = utf8Tail(history, 2);
    if (tail != history_) {
        const auto last = utf8Tail(tail,1);
        const auto first = tail.substr(0,tail.size()-last.size());
        const char* words[] = {first.c_str(),last.c_str()};
        check(api->history(context_,words + (first.empty() ? 1 : 0),tail.empty() ? 0 : first.empty() ? 1 : 2));
        history_ = tail;
    }
    if (input.size() > keys_.size()) {
        check(api->type(context_,input.c_str()+keys_.size()));
        keys_ = input;
    }
    et_view v{};
    check(api->view(context_,&v));
    std::vector<DictionaryCandidate> rows;
    for (uint32_t i=0; i<v.count; ++i) {
        const auto& item = v.candidates[i];
        if (!item.consumed || item.consumed > keys.size() || !*item.text) continue;
        rows.push_back({item.text,item.reading,item.consumed,item.unigram,item.consumed==keys.size()});
    }
    return rows;
}
}
