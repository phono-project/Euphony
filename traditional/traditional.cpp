#include "traditional.h"
#include <fcitx-utils/utf8.h>
#include <libime/core/userlanguagemodel.h>
#include <libime/pinyin/pinyincontext.h>
#include <libime/pinyin/pinyindictionary.h>
#include <libime/pinyin/pinyinime.h>
#include <libime/pinyin/shuangpinprofile.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace libime;
namespace {
template<class F> int guarded(F fn) noexcept {
    try { return fn(); }
    catch (const std::invalid_argument &) { return ET_INVALID; }
    catch (...) { return ET_FAILED; }
}
bool valid(const char *s) {
    return s && *s && fcitx::utf8::validate(std::string_view(s));
}
struct Runtime {
    PinyinIME ime;
    std::shared_ptr<ShuangpinProfile> profile;
    uint64_t revision = 1;
    explicit Runtime(const char *lm, int scheme)
        : ime(std::make_unique<PinyinDictionary>(), std::make_unique<UserLanguageModel>(
              std::make_shared<StaticLanguageModelFile>(lm))) {
        ime.setNBest(5);
        ime.setScoreFilter(5);
        if (scheme != ET_PINYIN) {
            constexpr ShuangpinBuiltinProfile schemes[] = {
                ShuangpinBuiltinProfile::Ziranma, ShuangpinBuiltinProfile::MS,
                ShuangpinBuiltinProfile::Ziguang, ShuangpinBuiltinProfile::ABC,
                ShuangpinBuiltinProfile::Zhongwenzhixing, ShuangpinBuiltinProfile::PinyinJiajia,
                ShuangpinBuiltinProfile::Xiaohe};
            profile = std::make_shared<ShuangpinProfile>(schemes[scheme - 1]);
            ime.setShuangpinProfile(profile);
        }
    }
    bool accepts(char key) const {
        return (key >= 'a' && key <= 'z') || (key == ';' && profile && profile->validInput().contains(key));
    }
};
struct Text { std::string word, reading; };
}

struct et_engine {
    std::shared_ptr<Runtime> runtime;
    std::vector<std::string> alternatives;
    std::vector<const char *> pointers;
};
struct et_context {
    std::shared_ptr<Runtime> runtime;
    PinyinContext ctx;
    uint64_t seen, token = 0;
    std::vector<Text> strings;
    std::vector<et_candidate> rows;
    std::string selected, reading;
    explicit et_context(const et_engine &engine)
        : runtime(engine.runtime), ctx(&runtime->ime), seen(runtime->revision) {
        ctx.setUseShuangpin(bool(runtime->profile));
    }
    // Dictionary notifications clear libime's match cache but do not regenerate
    // the displayed lattice. Replay only the editable suffix, preserving splits.
    void refresh() {
        const auto start = ctx.selectedLength(), cursor = ctx.cursor();
        const auto suffix = ctx.userInput().substr(start);
        if (!suffix.empty()) {
            ctx.erase(start, ctx.size());
            ctx.type(suffix);
            ctx.setCursor(cursor);
        }
        seen = runtime->revision;
    }
    void change() {
        ++token;
        if (seen != runtime->revision) refresh();
    }
};

namespace {
int open_engine(const char *dict, const char *lm, int scheme, et_engine **out) noexcept {
    if (!out) return ET_INVALID;
    *out = nullptr;
    if (scheme < ET_PINYIN || scheme > ET_XIAOHE) return ET_INVALID;
    try {
        if (!valid(dict) || !valid(lm)) return ET_INVALID;
        std::ifstream stream(std::filesystem::u8path(dict), std::ios::binary);
        if (!stream || !std::filesystem::is_regular_file(std::filesystem::u8path(lm))) return ET_RESOURCE;
        auto engine = std::make_unique<et_engine>();
        engine->runtime = std::make_shared<Runtime>(lm, scheme);
        engine->runtime->ime.dict()->load(PinyinDictionary::SystemDict, stream, PinyinDictFormat::Binary);
        *out = engine.release();
        return ET_OK;
    } catch (...) { return ET_RESOURCE; }
}
int create(et_engine *e, et_context **out) {
    if (!out) return ET_INVALID;
    *out = nullptr;
    if (!e) return ET_INVALID;
    return guarded([&] { *out = new et_context(*e); return ET_OK; });
}
int type(et_context *c, const char *input) {
    if (!c || !input || !*input) return ET_INVALID;
    return guarded([&] {
        if (std::string_view(input).size() + c->ctx.size() > ET_MAX_KEYS) return ET_INVALID;
        for (char ch : std::string_view(input))
            if (ch != '\'' && !c->runtime->accepts(ch)) return ET_INVALID;
        // A caller may pass the previous view's input. Refresh and type
        // can both mutate libime's underlying string.
        const std::string keys(input);
        c->change();
        return c->ctx.type(keys) ? ET_OK : ET_INVALID;
    });
}
int edit(et_context *c, int action, uint32_t pos) {
    if (!c) return ET_INVALID;
    return guarded([&] {
        auto &ctx = c->ctx;
        c->change();
        switch (action) {
        case ET_CLEAR: ctx.clear(); ctx.clearContextWords(); break;
        case ET_CURSOR:
            if (pos < ctx.selectedLength() || pos > ctx.size()) return ET_INVALID;
            ctx.setCursor(pos); break;
        case ET_BACKSPACE:
            if (ctx.cursor() == ctx.selectedLength() && ctx.selectedLength()) ctx.cancel();
            else ctx.backspace();
            break;
        case ET_DELETE: ctx.del(); break;
        case ET_UNSELECT: if (ctx.selectedLength()) ctx.cancel(); break;
        default: return ET_INVALID;
        }
        return ET_OK;
    });
}
int history(et_context *c, const char *const *words, uint32_t n) {
    if (!c || (!words && n)) return ET_INVALID;
    return guarded([&] {
        std::vector<std::string> context;
        for (uint32_t i = 0; i < n; ++i) {
            if (!valid(words[i])) return ET_INVALID;
            context.emplace_back(words[i]);
        }
        ++c->token;
        c->ctx.setContextWords(context);
        c->refresh();
        return ET_OK;
    });
}
int view(et_context *c, et_view *out) {
    if (!out) return ET_INVALID;
    *out = {};
    if (!c) return ET_INVALID;
    return guarded([&] {
        if (c->seen != c->runtime->revision) c->change();
        auto &ctx = c->ctx;
        const auto &list = ctx.candidatesToCursor();
        const auto begin = ctx.selectedLength();
        c->strings.clear();
        c->strings.reserve(list.size());
        c->rows.clear();
        c->rows.reserve(list.size());
        const auto *lm = c->runtime->ime.model();
        for (const auto &item : list) {
            if (!item.size()) return ET_FAILED;
            // libime builds the lattice over the unselected suffix.
            const auto end = item.sentence().back()->to()->index();
            if (!end || end > ctx.size() - begin) return ET_FAILED;
            auto &text = c->strings.emplace_back(item.toString(), ctx.candidateFullPinyin(item));
            c->rows.push_back({text.word.c_str(), text.reading.c_str(),
                uint32_t(end), lm->singleWordScore(text.word)});
        }
        c->selected = ctx.selectedSentence();
        c->reading = ctx.selectedFullPinyin();
        *out = {c->token, ctx.userInput().c_str(), c->selected.c_str(), c->reading.c_str(),
                uint32_t(ctx.cursor()), uint32_t(begin), uint32_t(list.size()), c->rows.data()};
        return ET_OK;
    });
}
int select_candidate(et_context *c, uint64_t token, uint32_t idx) {
    if (!c) return ET_INVALID;
    return guarded([&] {
        if (c->seen != c->runtime->revision || token != c->token) return ET_STALE;
        if (idx >= c->ctx.candidatesToCursor().size()) return ET_INVALID;
        ++c->token;
        c->ctx.selectCandidatesToCursor(idx);
        return ET_OK;
    });
}
int user_word(et_engine *e, const char *reading, const char *text, int add) {
    if (!e) return ET_INVALID;
    return guarded([&] {
        if (!valid(reading) || !valid(text)) return ET_INVALID;
        auto p = std::string_view(reading);
        if (p.front() == '\'' || p.back() == '\'' || p.find("''") != p.npos) return ET_INVALID;
        if (fcitx::utf8::length(std::string_view(text)) !=
            1u + std::count(p.begin(), p.end(), '\'')) return ET_INVALID;
        auto *dict = e->runtime->ime.dict();
        if (add) dict->addWord(PinyinDictionary::UserDict, p, text);
        else if (!dict->removeWord(PinyinDictionary::UserDict, p, text)) return ET_INVALID;
        ++e->runtime->revision;
        return ET_OK;
    });
}
int enable(et_engine *e, int enabled) {
    if (!e) return ET_INVALID;
    return guarded([&] {
        e->runtime->ime.dict()->setFlags(PinyinDictionary::UserDict,
            enabled ? PinyinDictFlag::NoFlag : PinyinDictFlag::Disabled);
        ++e->runtime->revision;
        return ET_OK;
    });
}
int readings(et_engine *e, const char *keys, const char *const **out) {
    if (!out) return ET_INVALID;
    *out = nullptr;
    if (!e || !keys) return ET_INVALID;
    return guarded([&] {
        const std::string s(keys);
        e->alternatives.clear();
        e->pointers.clear();
        if (s.size() == 1 && e->runtime->accepts(s.front())) e->alternatives.push_back(s);
        else if (s.size() == 2 && e->runtime->profile) {
            const auto &table = e->runtime->profile->table();
            if (auto it = table.find(s); it != table.end())
                for (const auto &[syllable, flags] : it->second)
                    if (flags == PinyinFuzzyFlag::None && syllable.initial() != PinyinInitial::Invalid &&
                        syllable.final() != PinyinFinal::Invalid)
                        e->alternatives.push_back(syllable.toString());
        }
        for (auto &v : e->alternatives) e->pointers.push_back(v.c_str());
        e->pointers.push_back(nullptr);
        *out = e->pointers.data();
        return ET_OK;
    });
}
}
extern "C" const et_api *euphony_traditional_get_api(uint32_t abi) {
    static const et_api api{open_engine, [](et_engine *e) { delete e; },
        create, [](et_context *c) { delete c; }, type, edit, history, view,
        select_candidate, user_word, enable, readings};
    return abi == ET_ABI ? &api : nullptr;
}
