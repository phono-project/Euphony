#include "traditional.h"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#if defined(ET_REQUIRE_MSVC) && (!defined(_MSC_VER) || defined(__clang__) || !defined(_M_X64))
#error This consumer must be compiled with native x64 MSVC
#endif

#define CHECK(expr) do { if (!(expr)) { std::cerr << __LINE__ << ": " #expr "\n"; std::exit(1); } } while (0)
static_assert(sizeof(et_candidate) == 24 && sizeof(et_view) == 56);
namespace fs = std::filesystem;
static std::string path8(const fs::path &p) {
    auto bytes = p.u8string();
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}
static uint32_t find(const et_view &v, const std::string &word) {
    for (uint32_t i = 0; i < v.count; ++i)
        if (word == v.candidates[i].text) return i;
    return v.count;
}

int main() {
    auto root = fs::current_path();
#ifdef _WIN32
    auto module = LoadLibraryExW((root / L"EuphonyTraditional.dll").c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    CHECK(module);
    auto get = reinterpret_cast<et_get_api_fn>(GetProcAddress(module, "euphony_traditional_get_api"));
#else
    auto module = dlopen("./EuphonyTraditional.so", RTLD_NOW | RTLD_LOCAL);
    CHECK(module);
    auto get = reinterpret_cast<et_get_api_fn>(dlsym(module, "euphony_traditional_get_api"));
#endif
    CHECK(get && !get(0) && !get(ET_ABI + 1));
    const auto *api = get(ET_ABI);
    CHECK(api);
    auto dict = path8(root / "data/sc.dict");
    auto lm = path8(root / "data/zh_CN.lm");
    std::ifstream mixed(root / "data/mixed.tsv");
    std::string line;
    size_t count = 0;
    bool hasMixed = false;
    while (std::getline(mixed, line)) {
        ++count;
        hasMixed |= line == "AC米兰\ta'c'mi'lan\t0";
    }
    CHECK(count == 83 && hasMixed);
    et_engine *engine = nullptr;
    CHECK(api->open(dict.c_str(), lm.c_str(), 99, &engine) == ET_INVALID);
    CHECK(api->open("missing", lm.c_str(), 0, &engine) == ET_RESOURCE && !engine);
    CHECK(api->open(dict.c_str(), "missing", 0, &engine) == ET_RESOURCE && !engine);
    CHECK(api->open(dict.c_str(), lm.c_str(), 0, &engine) == ET_OK);
    et_context *a = nullptr, *b = nullptr;
    CHECK(api->create(engine, &a) == ET_OK && api->create(engine, &b) == ET_OK);
    auto view = [&](et_context *c) {
        et_view v{};
        CHECK(api->view(c, &v) == ET_OK);
        return v;
    };
    et_view invalid = view(a);
    CHECK(api->view(nullptr, &invalid) == ET_INVALID && !invalid.input && !invalid.candidates);
    CHECK(api->type(a, std::string(129, 'a').c_str()) == ET_INVALID);
    CHECK(api->type(a, "ni!") == ET_INVALID && !*view(a).input);
    CHECK(api->type(a, "nihao") == ET_OK && !*view(b).input);
    auto v = view(a);
    CHECK(find(v, "你好") < v.count);
    auto i = find(v, "你");
    CHECK(i < v.count && v.candidates[i].consumed == 2);
    CHECK(api->select(a, v.revision, v.count) == ET_INVALID);
    CHECK(api->select(a, v.revision, i) == ET_OK);
    CHECK(api->select(a, v.revision, i) == ET_STALE);
    v = view(a);
    CHECK(v.selected_bytes == 2 && std::string(v.selected) == "你" && std::string(v.selected_reading) == "ni");
    CHECK(api->edit(a, ET_CURSOR, 1) == ET_INVALID);
    CHECK(api->type(b, "nihao") == ET_OK);
    auto old = view(b);
    CHECK(api->user_word(engine, "ni", "倪好", 1) == ET_INVALID);
    CHECK(api->user_word(engine, "ni'", "你好", 1) == ET_INVALID);
    CHECK(api->user_word(engine, "ni''hao", "你好吗", 1) == ET_INVALID);
    CHECK(api->user_word(engine, "xxx", "你", 1) == ET_INVALID);
    CHECK(api->user_word(engine, "ni", "\xff", 1) == ET_INVALID);
    CHECK(api->user_word(engine, "ni'hao", "倪好", 1) == ET_OK);
    CHECK(std::string(old.input) == "nihao" && find(old, "你好") < old.count);
    CHECK(api->select(b, old.revision, 0) == ET_STALE);
    v = view(a);
    CHECK(v.selected_bytes == 2 && find(v, "好") < v.count);
    v = view(b);
    CHECK(find(v, "倪好") < v.count);
    CHECK(api->enable_user_words(engine, 0) == ET_OK);
    v = view(b);
    CHECK(find(v, "倪好") == v.count);
    CHECK(api->enable_user_words(engine, 1) == ET_OK);
    v = view(b);
    CHECK(find(v, "倪好") < v.count);
    CHECK(api->user_word(engine, "ni'hao", "倪好", 0) == ET_OK);
    v = view(b);
    CHECK(find(v, "倪好") == v.count);
    const char *words[] = {"世界"};
    CHECK(api->history(b, words, 1) == ET_OK && api->select(b, v.revision, 0) == ET_STALE);
    v = view(a);
    i = find(v, "好");
    CHECK(i < v.count && v.candidates[i].consumed == 3);
    CHECK(api->select(a, v.revision, i) == ET_OK);
    v = view(a);
    CHECK(std::string(v.selected) == "你好" && std::string(v.selected_reading) == "ni'hao");
    CHECK(api->edit(a, ET_BACKSPACE, 0) == ET_OK && view(a).selected_bytes == 2);
    CHECK(api->edit(a, ET_UNSELECT, 0) == ET_OK && !view(a).selected_bytes);
    CHECK(api->edit(a, ET_CURSOR, 2) == ET_OK && view(a).cursor == 2);
    CHECK(api->edit(a, ET_DELETE, 0) == ET_OK && std::string(view(a).input) == "niao");
    CHECK(api->edit(a, ET_BACKSPACE, 0) == ET_OK && std::string(view(a).input) == "nao");
    CHECK(api->edit(a, ET_CLEAR, 0) == ET_OK && !*view(a).input);
    CHECK(api->type(a, "nihao") == ET_OK);
    v = view(a);
    CHECK(api->type(a, v.input) == ET_OK && std::string(view(a).input) == "nihaonihao");
    api->destroy(a);
    CHECK(api->user_word(engine, "ni'hao", "倪好", 1) == ET_OK);
    api->close(engine);
    // Last context must still be able to rebuild, select and start a new edit.
    v = view(b);
    i = find(v, "倪好");
    CHECK(i < v.count && api->select(b, v.revision, i) == ET_OK);
    CHECK(std::string(view(b).selected) == "倪好");
    CHECK(api->edit(b, ET_CLEAR, 0) == ET_OK && api->type(b, "ni") == ET_OK);
    CHECK(view(b).count > 0);
    api->destroy(b);

    const char *keys[] = {"hk", "hk", "hq", "hk", "hd", "hd", "hc"};
    for (int scheme = ET_ZIRANMA; scheme <= ET_XIAOHE; ++scheme) {
        CHECK(api->open(dict.c_str(), lm.c_str(), scheme, &engine) == ET_OK);
        const char *const *results = nullptr;
        CHECK(api->readings(engine, "!!", &results) == ET_OK && !*results);
        auto pair = keys[scheme - 1];
        CHECK(api->readings(engine, pair, &results) == ET_OK);
        bool found = false;
        for (; *results; ++results) found |= std::string(*results) == "hao";
        CHECK(found);
        CHECK(api->create(engine, &a) == ET_OK);
        CHECK(api->type(a, (std::string("ni") + pair).c_str()) == ET_OK);
        v = view(a);
        CHECK(find(v, "你好") < v.count);
        api->destroy(a);
        api->close(engine);
    }
#ifdef _WIN32
    CHECK(FreeLibrary(module));
#else
    CHECK(dlclose(module) == 0);
#endif
}
