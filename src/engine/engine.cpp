#include "engine.h"
#include "lexicon.h"
#include "dictionary.h"
#include "language_model.h"
#include "presentation.h"
#include "shuangpin.h"
#include "worker.h"
#include "traditional_runtime.h"
#ifdef _WIN32
#include "common/win_util.h"
#endif
#include <algorithm>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <unordered_set>

namespace euphony {
using json = nlohmann::json;
namespace {
struct Candidate {
    std::string text, commit, pinyin;
    bool model = false;
    size_t consumed = 0;
    std::vector<CandidatePiece> pieces;
    bool user = false;
    bool preferred = false;
    bool english = false;
    bool operator==(const Candidate&) const = default;
};
struct Selection { std::string source, text, pinyin; bool learnable; };
struct CandidateSnapshot {
    uint64_t generation = 0;
    size_t selection = 0;
    std::string source;
    std::vector<Candidate> candidates;
    bool awaitingModel = false;
};
struct State {
    uint64_t id = 0, generation = 0, candidateGeneration = 0, lastSeq = 0;
    bool hasSeq = false, pending = false, frozen = false, contextDisabled = false;
    // Freezing cancels inference but keeps the displayed list's learning eligibility.
    bool awaitingModel = false;
    std::string raw, history, error, candidateSource = "dictionary";
    std::string candidateInput;
    size_t cursor = 0, selection = 0;
    int commitCursorBack = 0;
    std::vector<Selection> selected;
    std::vector<Candidate> candidates, dictionary;
    std::optional<CandidateSnapshot> previousCandidates;
    std::unique_ptr<Traditional::Context> decoder;
    bool refresh = false;
    int pageSize = 5;
    std::string layout;
    Cancellation cancelled;
    std::vector<std::string> pendingPrefixes;
    std::string selectedText() const {
        std::string text; for (const auto& item : selected) text += item.text; return text;
    }
};
struct Completion { std::string session; uint64_t generation; Cancellation cancelled; Result result; };
std::filesystem::path directory() {
#ifdef _WIN32
    return module_directory();
#else
    return std::filesystem::current_path();
#endif
}
std::string pathString(const std::filesystem::path& file) {
    const auto bytes=file.u8string();
    return {reinterpret_cast<const char*>(bytes.data()),bytes.size()};
}
bool ruleWords(const json& c) {
    return c.value("user_words_enabled",true) && c.value("user_word_mode","hybrid")!="model";
}
bool modelWords(const json& c) {
    return c.value("user_words_enabled",true) && c.value("user_word_mode","hybrid")!="rules";
}
struct Resources {
    std::unique_ptr<Dictionary> dictionary;
    std::shared_ptr<const LanguageModel> languageModel;
    std::unique_ptr<ShuangpinProfile> shuangpin;
    std::unique_ptr<Traditional> traditional;
    std::string dictionaryError, languageModelError;

    explicit Resources(const json& config) {
        const auto data = directory() / "data";
        const auto path = std::filesystem::u8path(config.value("dictionary_path",""));
        const auto lm = config.value("language_model_path","");
        const auto scheme = config.value("input_mode","pinyin")=="shuangpin"
            ? config.value("shuangpin_scheme","xiaohe") : std::string{};
        std::error_code error;
        const bool bundled = std::filesystem::equivalent(path,data / "libime.tsv",error);
        if (bundled && !lm.empty() && !lm.ends_with(".arpa")) {
            try {
                auto runtime = std::make_unique<Traditional>(directory(),pathString(data/"sc.dict"),lm,scheme);
                auto rules = std::make_unique<Dictionary>(data/"mixed.tsv");
                rules->loadReadings(path);
                if (!scheme.empty()) shuangpin = std::make_unique<ShuangpinProfile>(*runtime);
                dictionary = std::move(rules);
                traditional = std::move(runtime);
                return;
            } catch (const std::exception& e) { dictionaryError = e.what(); }
        }
        // Keep custom TSV and missing-resource recovery compatible with older installs.
        try {
            dictionary = std::make_unique<Dictionary>(path);
            if (!scheme.empty()) shuangpin = std::make_unique<ShuangpinProfile>(scheme,dictionary->syllables());
        } catch (const std::exception& e) { dictionaryError = e.what(); }
        try {
            if (lm.empty()) throw std::runtime_error("Set the libime language model path");
            languageModel = std::make_shared<LanguageModel>(std::filesystem::u8path(lm));
            if (dictionary) dictionary->setLanguageModel(languageModel);
        } catch (const std::exception& e) { languageModelError = e.what(); }
    }
    void displayWord(const std::string& py,const std::string& word,uint32_t count) {
        if (!dictionary) return;
        bool existed=dictionary->frequency(py,word)!=0;
        dictionary->setFrequency(py,word,count);
        if (traditional && existed!=(count!=0)) traditional->userWord(py,word,count!=0);
    }
    void attachLearning(const json& config,const Frequencies& words) {
        if (!dictionary) return;
        for (const auto& [key,count]:words) {
            auto split=key.find('\t');
            displayWord(key.substr(0,split),key.substr(split+1),count);
        }
        dictionary->setUserWordsExactOnly(config.value("user_words_exact_only",true));
        dictionary->setUserWordsEnabled(ruleWords(config));
        if (traditional) traditional->enable(ruleWords(config));
    }
};
std::unique_ptr<EnglishDictionary> loadEnglish(const json& config) {
    const auto path = config.value("english_dictionary_path","");
    return path.empty() ? nullptr : std::make_unique<EnglishDictionary>(std::filesystem::u8path(path));
}
bool changed(const json& a, const json& b, std::initializer_list<const char*> keys) {
    for (auto key : keys)
        if (a.contains(key)!=b.contains(key) || (a.contains(key) && a.at(key)!=b.at(key))) return true;
    return false;
}
}
struct Engine::Change {
    json next;
    std::unique_ptr<Resources> resources;
    std::unique_ptr<EnglishDictionary> english;
    bool replaceEnglish = false;
    bool replaceModel = false, reloadModel = false;
};
struct Engine::Impl : Resources {
    json config;
    std::unique_ptr<EnglishDictionary> englishDictionary;
    Lexicon lexicon;
    std::unique_ptr<Core> core;
    Frequencies words;
    struct Pending { uint32_t confirmed; size_t remaining; };
    struct Written { std::string key; uint32_t count; bool saved; };
    std::unordered_map<std::string,Pending> pendingWords;
    std::deque<Written> writes;
    bool writeFailed=false;
    std::unordered_map<std::string, State> states;
    uint64_t nextId = 1, nextCandidateGeneration = 0;
    std::mutex completionsMutex;
    std::deque<Completion> completions;
    std::string modelError, englishDictionaryError;
    bool modelReady = false;
    uint64_t modelRevision = 0;
    Cancellation warmupToken;
    Worker worker;
    explicit Impl(json settings, Worker::Inference inference = {}) : Resources(settings), config(std::move(settings)),
        worker([this, infer=std::move(inference)](const Request& request) {
            if (request.settings.model.empty()) return core ? core->infer(request) : Result{};
            if (infer) return infer(request);
            if (!core) core = std::make_unique<Core>(&lexicon);
            return core->infer(request);
        }) {
        words=lexicon.open(std::filesystem::u8path(config.value("user_directory","")));
        attachLearning(config,words);
        lexicon.pause(config.value("pause_user_encoding",false));
        try { englishDictionary = loadEnglish(config); }
        catch (const std::exception& error) { englishDictionaryError=error.what(); }
        warmup();
    }
    void warmup() {
        if (warmupToken) warmupToken->store(true);
        modelReady = false;
        modelError.clear();
        Request request;
        if (config.value("model_enabled",true)) {
            request.settings = coreSettings();
            if (request.settings.model.empty()) modelError = "Set the model package directory in Euphony settings";
        }
        warmupToken = request.cancelled;
        worker.submit(std::move(request), [this, cancellation=warmupToken](Result result) {
            std::lock_guard lock(completionsMutex);
            completions.push_back({{},0,cancellation,std::move(result)});
        });
    }
    ~Impl() {
        lexicon.pause(true);
        worker.stop();
    }
    void display(const std::string& key,uint32_t count) {
        const auto split=key.find('\t');
        if (count) words[key]=count;
        else words.erase(key);
        displayWord(key.substr(0,split),key.substr(split+1),count);
    }
    void changeWord(const std::string& py,const std::string& word,uint32_t count) {
        const auto key=py+"\t"+word;
        if (config.value("user_directory","").empty()) { display(key,count); return; }
        auto& record=pendingWords.try_emplace(key,Pending{dictionary->frequency(py,word),0}).first->second;
        ++record.remaining;
        writeFailed=false;
        display(key,count);
        worker.persist([this,py,word,key,count] {
            bool saved=false;
            try { saved=lexicon.change(py,word,count); } catch (const std::exception&) {}
            std::lock_guard lock(completionsMutex);
            writes.push_back({key,count,saved});
        });
    }
    void drainWrites() {
        std::deque<Written> done;
        { std::lock_guard lock(completionsMutex); done.swap(writes); }
        for (const auto& w:done) {
            auto it=pendingWords.find(w.key);
            auto& record=it->second;
            if (w.saved) record.confirmed=w.count;
            if (--record.remaining) continue;
            const auto confirmed=record.confirmed;
            pendingWords.erase(it);
            if (!w.saved) {
                writeFailed=true;
                display(w.key,confirmed);
                for (auto& [name,state]:states) invalidate(state);
            }
        }
    }
    Settings coreSettings() const {
        auto engine = config.value("engine", json{{"schema_version", "1.0"}});
        engine["tokenizer"]["use_segmenter"] = config.value("input_mode", "pinyin") == "pinyin";
#ifdef _WIN32
        auto library = pathString(directory() / "phono_core.dll");
#else
        auto library = pathString(directory() / "libphono_core.so");
#endif
        return {config.value("model_directory", ""), library, engine.dump(),
            config.value("context", json{{"schema_version", "1.0"}}).dump(), config.value("context_slots", 4), modelRevision, modelWords(config)};
    }
    size_t historyLimit() const { return static_cast<size_t>(std::clamp(config.value("history_characters", 256), 0, 8192)); }
    void cancel(State& state, bool freeze = false) {
        if (state.cancelled) state.cancelled->store(true);
        state.pending = false;
        if (freeze) state.frozen = true;
    }
    void invalidate(State& state) {
        cancel(state);
        ++state.generation;
        state.decoder.reset();
        state.previousCandidates.reset();
        state.candidates.clear();
        state.dictionary.clear();
        state.candidateGeneration=++nextCandidateGeneration;
        state.selection=0;
        state.frozen=state.awaitingModel=false;
        state.refresh=!state.raw.empty();
    }
    void invalidateDeletedWord(const std::string& pinyin, const std::string& text) {
        // Copies already presented by TSF outlive the DLL's revision. Retire
        // affected lists too, so a stale click cannot learn a deleted word again.
        for (auto& [name,other] : states) {
            if (std::any_of(other.dictionary.begin(),other.dictionary.end(),[&](const auto& c) {
                return c.user && c.pinyin==pinyin && c.commit==text;
            })) invalidate(other);
        }
    }
    CandidateSnapshot candidateSnapshot(State& state) {
        return {state.candidateGeneration,state.selection,state.candidateSource,std::move(state.candidates),state.awaitingModel};
    }
    void candidateIdentity(State& state,const CandidateSnapshot& previous) {
        auto input=state.selectedText();input+='\0';input+=state.raw;
        // Even an empty inference response changes whether a displayed
        // selection may be learned. Keep the pre-response token distinct.
        if(input!=state.candidateInput || previous.candidates!=state.candidates ||
            previous.awaitingModel!=state.awaitingModel) {
            if(input==state.candidateInput && !previous.candidates.empty())
                state.previousCandidates=previous;
            else state.previousCandidates.reset();
            state.candidateGeneration=++nextCandidateGeneration;state.candidateInput=std::move(input);
        }
    }
    void freezePresentedCandidates(const json& request) {
        if (request.value("version",0)!=1 || request.value("op","")!="key" ||
            !request.contains("candidate_generation") || request.value("ctrl",false) || request.value("alt",false)) return;
        const auto found=states.find(request.value("session",""));
        if(found==states.end())return;
        auto& state=found->second;
        if(state.candidates.empty() || state.raw.empty() ||
            (state.hasSeq && request.value("seq",uint64_t(0))<=state.lastSeq))return;
        const auto token=request.at("candidate_generation").get<uint64_t>();
        const auto* previous=state.previousCandidates && state.previousCandidates->generation==token ? &*state.previousCandidates : nullptr;
        if(token!=state.candidateGeneration && !previous)return;
        const auto& candidates=previous ? previous->candidates : state.candidates;
        const auto selection=previous ? previous->selection : state.selection;
        const auto key=request.value("key","");
        bool interaction=key=="Space" || key=="Up" || key=="Down" || key=="Tab" || key=="PageUp" ||
            key=="PageDown" || key=="-" || key=="=" || key=="_" || key=="+" || key=="Delete";
        if(key=="Select" || key=="Highlight") {
            const auto index=request.value("index",-1);
            interaction=index>=0 && static_cast<size_t>(index)<candidates.size();
        } else if(key.size()==1 && key[0]>='0' && key[0]<='9' && !request.value("shift",false)) {
            const auto slot=key[0]=='0'?9:key[0]-'1';
            interaction=(selection/state.pageSize)*state.pageSize+slot<candidates.size();
        }
        // The user is operating the list already shown by TSF. Cancel queued
        // inference before draining it so a just-finished result cannot replace
        // that list between the click/key and its selection-token check.
        if(interaction) {
            if(previous) {
                // A poll can update the broker before its reply reaches the
                // TSF edit session. One prior list for this unchanged input
                // bridges that interval, including its highlighted page.
                state.candidates=previous->candidates;state.selection=previous->selection;
                state.candidateSource=previous->source;state.candidateGeneration=previous->generation;
                state.awaitingModel=previous->awaitingModel;
                state.previousCandidates.reset();++state.generation;
            }
            cancel(state,true);
        }
    }
    void mergeCandidates(State& state, const std::vector<Candidate>& models = {}) {
        std::vector<Candidate> before, after, english;
        const auto englishMin=static_cast<size_t>(config.value("english_min_letters",6));
        if (englishDictionary && state.cursor==state.raw.size() && state.raw.size()>=englishMin) {
            for (const auto& word:englishDictionary->lookup(state.raw,5,static_cast<size_t>(config.value("english_max_distance",1)),englishMin))
                english.push_back({word,word,{},false,state.raw.size(),{},false,false,true});
        }
        // Providers append in this order within each side of the model list.
        // Placement is independent of the source used for duplicate provenance.
        for (const auto& candidate:state.dictionary)
            if (candidate.user && (candidate.consumed==state.raw.size() || utf8Tail(candidate.commit,1)!=candidate.commit))
                (config.value("user_words_first",true) && candidate.preferred ? before : after).push_back(candidate);
        auto& englishSide=config.value("english_words_first",true) ? before : after;
        englishSide.insert(englishSide.end(),english.begin(),english.end());
        std::unordered_map<std::string,Candidate> provenance;
        for (const auto& source:config.value("candidate_source_priority",std::vector<std::string>{"model","user","english"})) {
            if (source=="model") for (const auto& candidate:models) provenance.try_emplace(candidate.commit,candidate);
            if (source=="user") for (const auto& candidate:state.dictionary) if (candidate.user) provenance.try_emplace(candidate.commit,candidate);
            if (source=="english") for (const auto& candidate:english) provenance.try_emplace(candidate.commit,candidate);
        }
        std::unordered_set<std::string> seen;
        state.candidates.clear();
        auto append=[&](const std::vector<Candidate>& candidates) {
            for (const auto& candidate:candidates) if (seen.insert(candidate.commit).second) {
                const auto source=provenance.find(candidate.commit);
                state.candidates.push_back(source==provenance.end() ? candidate : source->second);
            }
        };
        append(before); append(models); append(after); append(state.dictionary);
    }
    void drain() {
        std::deque<Completion> finished;
        { std::lock_guard lock(completionsMutex); finished.swap(completions); }
        for (auto& completion : finished) {
            if (completion.cancelled->load()) continue;
            modelReady = completion.result.ready || modelReady;
            if (!completion.result.error.empty()) modelError = completion.result.error;
            else if (completion.result.ready) modelError.clear();
            if (completion.session.empty()) continue;
            auto found = states.find(completion.session);
            if (found == states.end()) continue;
            auto& state = found->second;
            if (state.cancelled != completion.cancelled || state.generation != completion.generation || state.frozen || state.raw.empty()) continue;
            state.pending = false;
            state.error = completion.result.error;
            auto previous=candidateSnapshot(state);
            state.awaitingModel=false;
            std::vector<Candidate> models;
            const bool split = !state.selected.empty() && dictionary && completion.result.invalid.empty();
            for (const auto& decoded : completion.result.candidates) {
                auto presentation = presentCandidate(decoded, completion.result.invalid,
                    config.value("invalid_input", "pass") == "delete" ? InvalidInputPolicy::Delete : InvalidInputPolicy::PassThrough);
                std::string text; for (const auto& piece : presentation.pieces) text += piece.text;
                std::string pinyin;
                if (split) pinyin = dictionary->modelReading(completion.result.segments, decoded);
                // A dictionary completion can supply the full reading of abbreviated input.
                if (split && pinyin.empty()) {
                    for (const auto& word : state.dictionary) {
                        if (word.consumed == state.raw.size() && word.commit == decoded) {
                            pinyin = word.pinyin;
                            break;
                        }
                    }
                }
                models.push_back({text, presentation.committed, std::move(pinyin), true, state.raw.size(), std::move(presentation.pieces)});
            }
            mergeCandidates(state,models);
            state.candidateSource = !state.candidates.empty() && state.candidates.front().model ? "phono" : "dictionary";
            state.selection = 0;
            candidateIdentity(state,previous);
            ++state.generation;
        }
    }
    static bool blankPrefix(std::string_view prefix) {
        while (!prefix.empty()) {
            if (prefix.starts_with("\u200b")) prefix.remove_prefix(3);
            else if (std::string_view(" \t\r\n").find(prefix.front())!=prefix.npos) prefix.remove_prefix(1);
            else return false;
        }
        return true;
    }
    void synchronizeHistory(State& state, const json& request) {
        state.contextDisabled = request.value("context_disabled",false);
        if (state.contextDisabled) {
            if (!state.history.empty()) { cancel(state); ++state.generation; }
            state.history.clear(); state.pendingPrefixes.clear();
            return;
        }
        if (!config.value("use_surrounding", true) || !request.value("context_valid", false)) return;
        // The TSF host supplies only the prefix before the composition/caret.
        // Before the host reflects a commit, a blank or older prefix can
        // describe its temporary text buffer. Keep the local history until then.
        auto prefix = utf8Tail(request.value("surrounding", ""), historyLimit());
        if (!state.pendingPrefixes.empty()) {
            if (prefix == state.history) state.pendingPrefixes.clear();
            else if (blankPrefix(prefix) ||
                std::find(state.pendingPrefixes.begin(), state.pendingPrefixes.end(), prefix) != state.pendingPrefixes.end()) return;
            else state.pendingPrefixes.clear();
        }
        if (state.history != prefix) {
            state.history = std::move(prefix);
            // The next key/update resubmits inference with this document
            // prefix. poll handles this too so stale context cannot complete.
            cancel(state);
            ++state.generation;
        }
    }
    void record(State& state, const std::string& commit) {
        if (state.contextDisabled) { state.history.clear(); state.pendingPrefixes.clear(); return; }
        if (commit.empty()) return;
        if (state.pendingPrefixes.empty()) state.pendingPrefixes.push_back(state.history);
        state.history = utf8Tail(state.history + commit, historyLimit());
        state.pendingPrefixes.push_back(state.history);
        if (state.pendingPrefixes.size() > 64) state.pendingPrefixes.erase(state.pendingPrefixes.begin() + 1);
    }
    std::string normalizedPinyin(std::string raw) const {
        const auto normalization=config.value("engine",json::object()).value("tokenizer",json::object()).value("normalization",json::object());
        if(normalization.value("normalize_v_to_u",true))
            for(size_t i=1;i<raw.size();++i)
                if(raw[i]=='v' && std::string_view("jqxy").find(raw[i-1])!=std::string_view::npos)raw[i]='u';
        return raw;
    }
    std::vector<DictionaryCandidate> dictionaryCandidates(State& state, ShuangpinConversion* converted, bool* unigramOnly) {
        if (!dictionary || state.raw.empty() || !state.cursor) return {};
        if (!traditional) return ruleCandidates(state,converted,unigramOnly);
        bool ignored=false;
        auto rules=ruleCandidates(state,converted,&ignored);
        auto raw=state.raw.substr(0,state.cursor);
        const bool pairs=bool(shuangpin);
        std::string keys;
        std::vector<size_t> ends;
        if (pairs) {
            for (const auto& token : converted->tokens) {
                if (!keys.empty() && token.begin>ends.back()) {
                    keys+='\'';
                    ends.push_back(token.begin);
                }
                for (auto i=token.begin; i<token.end; ++i) {
                    keys+=raw[i]; ends.push_back(i+1);
                }
            }
        } else keys=normalizedPinyin(raw);
        if (keys.empty()) return rules;
        std::vector<DictionaryCandidate> rows;
        try {
            if (!state.decoder) state.decoder=std::make_unique<Traditional::Context>(*traditional);
            rows=state.decoder->lookup(keys,state.history+state.selectedText());
        } catch (const std::exception& error) {
            state.decoder.reset();
            state.error=error.what();
            return rules;
        }
        for (auto& row : rows) {
            if (pairs) row.consumed=ends.at(row.consumed-1);
            if (row.complete) row.consumed=raw.size();
            if (pairs) {
                row.predictive = std::any_of(converted->tokens.begin(),converted->tokens.end(),
                    [&](const auto& token){return token.begin<row.consumed && token.end-token.begin!=2;});
            } else {
                std::string flat=row.pinyin, spelling=keys.substr(0,row.consumed);
                std::erase(flat,'\'');
                std::erase(spelling,'\'');
                row.predictive=flat!=spelling;
            }
        }
        const bool single=pairs ? converted->invalid.empty() && converted->tokens.size()==1 &&
            converted->tokens.front().end-converted->tokens.front().begin==2 : dictionary->syllables().contains(keys);
        if (single && config.value("prefer_unigram_single_syllable",true) && state.history.empty() &&
                state.selected.empty() && state.cursor==state.raw.size()) {
            auto exact=[&](const auto& row) {
                return row.complete && !row.predictive && utf8Tail(row.text,1)==row.text &&
                    (!pairs || std::find(converted->tokens.front().alternatives.begin(),
                     converted->tokens.front().alternatives.end(),row.pinyin)!=converted->tokens.front().alternatives.end());
            };
            if (std::any_of(rows.begin(),rows.end(),exact)) {
                *unigramOnly=true;
                std::erase_if(rows,[&](const auto& row){ return !exact(row); });
                std::stable_sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){ return a.score>b.score; });
                rules.clear();
            }
        }
        if (pairs && !rows.empty()) preferShuangpinReading(*converted,rows.front().pinyin);
        rows.insert(rows.end(),rules.begin(),rules.end());
        // Retain libime order among equally preferred candidates.
        std::stable_sort(rows.begin(),rows.end(),[&](const auto& a,const auto& b) {
            return dictionary->priority(a)>dictionary->priority(b);
        });
        std::unordered_set<std::string> seen;
        std::erase_if(rows,[&](const auto& row) { return !seen.insert(row.text).second; });
        if (rows.size()>64) rows.resize(64);
        return rows;
    }
    std::vector<DictionaryCandidate> ruleCandidates(State& state, ShuangpinConversion* converted, bool* unigramOnly) {
        if (!dictionary || state.raw.empty() || !state.cursor) return {};
        auto raw = state.raw.substr(0, state.cursor);
        const auto history = state.history + state.selectedText();
        const bool preferUnigram = languageModel && config.value("prefer_unigram_single_syllable", true) &&
            history.empty() && state.selected.empty() && state.cursor == state.raw.size();
        if (config.value("input_mode", "pinyin") != "shuangpin" || !shuangpin) {
            raw = normalizedPinyin(std::move(raw));
            *unigramOnly = preferUnigram && dictionary->syllables().contains(raw);
            if (traditional) return dictionary->rules(raw);
            auto candidates = dictionary->lookup(raw, 64, history, *unigramOnly);
            // A syllable without a single-character entry cannot satisfy the
            // requested route; preserve the normal model path in that case.
            if (*unigramOnly && candidates.empty()) { *unigramOnly = false; return dictionary->lookup(raw, 64, history); }
            return candidates;
        }
        *converted = shuangpin->convert(raw);
        if (converted->tokens.empty()) return {};
        *unigramOnly = preferUnigram && converted->invalid.empty() && converted->tokens.size() == 1 &&
            converted->tokens.front().end - converted->tokens.front().begin == 2;
        // Preserve two-key ambiguities and resolve them against native words.
        std::vector<std::string> spellings{{}};
        for (const auto& token : converted->tokens) {
            std::vector<std::string> next;
            for (const auto& prefix : spellings)
                for (const auto& alternative : token.alternatives) {
                    next.push_back(prefix + (prefix.empty() ? "" : "'") + alternative);
                    if (next.size() >= 16) break;
                }
            if (next.size() > 16) next.resize(16);
            spellings = std::move(next);
        }
        const bool fullyTyped = std::all_of(converted->tokens.begin(), converted->tokens.end(),
            [](const auto& token) { return token.end - token.begin == 2; });
        std::vector<DictionaryCandidate> all;
        auto collect = [&](bool onlyUnigram) {
            for (const auto& spelling : spellings) {
                const auto syllables = splitPinyin(spelling);
                for (auto candidate : traditional ? dictionary->rules(spelling) : dictionary->lookup(spelling, 64, history, onlyUnigram)) {
                    // Completed pairs have already specified their syllables. Reject the
                    // dictionary's full-pinyin completions and alternate internal splits.
                    if (fullyTyped && std::string_view(spelling).substr(0, candidate.consumed) != candidate.pinyin)
                        continue;
                    if (candidate.complete) {
                        candidate.consumed = raw.size();
                    } else {
                        size_t consumed = 0, accepted = 0;
                        for (const auto& syllable : syllables) {
                            const auto end = consumed + (accepted ? 1 : 0) + syllable.size();
                            if (end > candidate.consumed) break;
                            consumed = end;
                            ++accepted;
                        }
                        if (!accepted || consumed != candidate.consumed) continue;
                        candidate.consumed = converted->tokens[accepted - 1].end;
                        candidate.complete = candidate.consumed == raw.size();
                    }
                    all.push_back(std::move(candidate));
                }
            }
        };
        collect(*unigramOnly);
        if (*unigramOnly && all.empty()) {
            *unigramOnly = false;
            collect(false);
        }
        std::stable_sort(all.begin(), all.end(), [this](const auto& a,const auto& b) {
            if (dictionary->priority(a) != dictionary->priority(b)) return dictionary->priority(a) > dictionary->priority(b);
            if (a.complete != b.complete) return a.complete;
            if (a.consumed != b.consumed) return a.consumed > b.consumed;
            return a.score > b.score;
        });
        std::unordered_set<std::string> seen;
        std::erase_if(all,[&](const auto& candidate){ return !seen.insert(candidate.text+"\t"+std::to_string(candidate.consumed)).second; });
        if (all.size() > 64) all.resize(64);
        if (!all.empty()) preferShuangpinReading(*converted, all.front().pinyin);
        return all;
    }
    void update(const std::string& session, State& state) {
        state.refresh=false;
        cancel(state);
        ++state.generation;
        auto previous=candidateSnapshot(state);
        state.awaitingModel=false;
        state.frozen = false; state.selection = 0; state.error.clear();
        state.dictionary.clear(); state.candidates.clear();
        ShuangpinConversion converted;
        bool unigramOnly = false;
        for (const auto& native : dictionaryCandidates(state, &converted, &unigramOnly)) {
            auto invalid = converted.invalid;
            std::erase_if(invalid,[&](const auto& range){return range.end > native.consumed;});
            auto presentation = presentCandidate(native.text, invalid,
                config.value("invalid_input", "pass") == "delete" ? InvalidInputPolicy::Delete : InvalidInputPolicy::PassThrough);
            std::string text; for (const auto& piece : presentation.pieces) text += piece.text;
            state.dictionary.push_back({text, presentation.committed, native.pinyin, false,
                native.consumed, std::move(presentation.pieces),
                ruleWords(config) && dictionary && dictionary->frequency(native.pinyin,presentation.committed) != 0,
                dictionary && dictionary->priority(native) != 0});
        }
        if (state.dictionary.empty() && converted.tokens.empty() && !converted.invalid.empty()) {
            auto presentation = presentCandidate({},converted.invalid,
                config.value("invalid_input", "pass") == "delete" ? InvalidInputPolicy::Delete : InvalidInputPolicy::PassThrough);
            state.dictionary.push_back({state.raw,presentation.committed,{},false,state.raw.size(),std::move(presentation.pieces)});
        }
        mergeCandidates(state);
        state.candidateSource = unigramOnly ? "unigram" : "dictionary";
        queueModel(session,state,unigramOnly,converted);
        candidateIdentity(state,previous);
    }
    void queueModel(const std::string& session, State& state, bool unigramOnly, ShuangpinConversion& converted) {
        if (!dictionaryError.empty()) state.error = dictionaryError;
        const auto maxChars = config.value("engine", json::object()).value("tokenizer", json::object()).value("max_pinyin_chars", 128);
        if (unigramOnly || !config.value("model_enabled", true) || state.raw.empty() ||
            (!state.selected.empty() && !config.value("model_in_split_mode", true)) ||
            state.cursor != state.raw.size() || state.raw.size() > static_cast<size_t>(maxChars)) return;
        // Once warmup has failed, a traditional selection must remain learnable.
        // A settings change or explicit reload clears the failure in warmup().
        if (!modelReady && !modelError.empty()) { state.error = modelError; return; }
        Request request;
        request.contextId = state.id; request.pinyin = state.raw; request.history = state.history + state.selectedText();
        request.settings = coreSettings();
        request.invalidPolicy = config.value("invalid_input", "pass") == "delete" ? InvalidInputPolicy::Delete : InvalidInputPolicy::PassThrough;
        if (config.value("input_mode", "pinyin") == "shuangpin" && shuangpin) {
            request.explicitSyllables = true;
            if (converted.tokens.empty()) converted = shuangpin->convert(state.raw);
            request.syllables = std::move(converted.tokens); request.invalid = std::move(converted.invalid);
        }
        state.cancelled = request.cancelled;
        state.pending = true;
        state.awaitingModel = true;
        const auto generation = state.generation;
        const auto cancellation = request.cancelled;
        worker.submit(std::move(request), [this, session, generation, cancellation](Result result) {
            std::lock_guard lock(completionsMutex);
            completions.push_back({session, generation, cancellation, std::move(result)});
        });
    }
    void clear(State& state) {
        auto previous=candidateSnapshot(state);
        cancel(state); ++state.generation;
        state.decoder.reset(); state.refresh=false;
        state.raw.clear(); state.selected.clear(); state.cursor = state.selection = 0;
        state.dictionary.clear(); state.candidates.clear(); state.error.clear(); state.frozen = false;
        state.awaitingModel = false;
        state.candidateSource = "dictionary";
        candidateIdentity(state,previous);
    }
    void commit(State& state, std::string& output, const std::string& text) {
        output += text;
        // Paired punctuation places the caret before the closing BMP mark.
        // Only text to the left of that caret belongs to model history.
        record(state,state.commitCursorBack == 1 && text.size() >= 3 ? text.substr(0,text.size()-3) : text);
        clear(state);
    }
    bool select(const std::string& session, State& state, size_t index, std::string& output) {
        if (index >= state.candidates.size()) return false;
        const auto candidate = state.candidates[index];
        cancel(state);
        if (candidate.english || (candidate.model && state.selected.empty())) {
            commit(state, output, state.selectedText() + candidate.commit);
            return true;
        }
        const auto consumed = std::min(candidate.consumed, state.raw.size());
        if (!consumed) return false;
        state.selected.push_back({state.raw.substr(0, consumed),candidate.commit,candidate.pinyin,!state.awaitingModel});
        state.raw.erase(0, consumed);
        if (!state.raw.empty() && state.raw.front() == '\'') {
            state.selected.back().source += '\''; state.raw.erase(0,1);
        }
        state.cursor = state.raw.size();
        if (state.raw.empty()) {
            const auto sentence=state.selectedText();
            if(config.value("learning",true) && config.value("user_words_enabled",true) && dictionary) {
                std::string pinyin;
                for(const auto& selected:state.selected) {
                    if(!selected.learnable || selected.pinyin.empty()){pinyin.clear();break;}
                    if(!pinyin.empty())pinyin+='\'';
                    pinyin+=selected.pinyin;
                }
                if (!pinyin.empty()) {
                    auto count=dictionary->frequency(pinyin,sentence);
                    if (count<UINT32_MAX) changeWord(pinyin,sentence,count+1);
                }
            }
            commit(state, output, sentence);
        }
        else update(session, state);
        return true;
    }
    void unselect(State& state) {
        if (state.selected.empty()) return;
        auto selected = std::move(state.selected.back()); state.selected.pop_back();
        state.raw.insert(0, selected.source); state.cursor = selected.source.size();
    }
    std::optional<std::string> punctuation(State& state, const std::string& key) {
        const auto fullwidth = [&]() -> std::optional<std::string> {
            if (!config.value("full_width",false)) return std::nullopt;
            if (key == "Space" || key == " ") return "　";
            if (key.size()!=1 || key[0] < '!' || key[0] > '~') return std::nullopt;
            if (key[0]>='0' && key[0]<='9' && !config.value("full_width_digits",false)) return std::nullopt;
            if (std::string_view("~@#%&*-=+|/").find(key[0])!=std::string_view::npos && !config.value("full_width_symbols",false)) return std::nullopt;
            const uint32_t code = uint32_t(static_cast<unsigned char>(key[0])) + 0xfee0;
            return std::string{char(0xe0 | (code >> 12)),char(0x80 | ((code >> 6) & 0x3f)),char(0x80 | (code & 0x3f))};
        };
        if (config.value("full_width",false) && config.value("full_width_symbols",false) && key.size()==1 &&
            std::string_view("~@#%&*-=+|/").find(key[0])!=std::string_view::npos) return fullwidth();
        if (!config.value("chinese_punctuation",true)) return fullwidth();
        // Decimal numbers and URL/email separators keep ASCII punctuation.
        if ((key == "." || key == "," || key == ":") && !state.history.empty() &&
            state.history.back() >= '0' && state.history.back() <= '9') return fullwidth();
        static const std::unordered_map<std::string,std::string> pairs{{"(","（）"},{"[","【】"},{"<","《》"},{"{","『』"}};
        if (auto pair=pairs.find(key);pair!=pairs.end()) {state.commitCursorBack=1;return pair->second;}
        static const std::unordered_map<std::string,std::string> map{{",","，"},{".","。"},{"?","？"},{"!","！"},
            {";","；"},{":","："},{"(","（"},{")","）"},{"[","【"},{"]","】"},{"<","《"},{">","》"},
            {"\\","、"},{"$","¥"},{"^","……"},{"_","——"},{"/","、"},{"|","·"},{"{","『"},{"}","』"}};
        auto found = map.find(key);
        if (found != map.end()) {
            if (key=="$" && config.value("full_width",false) && config.value("full_width_symbols",false)) return "￥";
            return found->second;
        }
        if (key == "\"") {
            const auto left = state.history.rfind("“"), right = state.history.rfind("”");
            if (left != std::string::npos && (right == std::string::npos || left > right)) return "”";
            state.commitCursorBack=1; return "“”";
        }
        if (key == "'") {
            const auto left = state.history.rfind("‘"), right = state.history.rfind("’");
            if (left != std::string::npos && (right == std::string::npos || left > right)) return "’";
            state.commitCursorBack=1; return "‘’";
        }
        return fullwidth();
    }
    bool key(const std::string& session, State& state, const json& request, std::string& output) {
        const auto key = request.value("key", "");
        const bool shift = request.value("shift", false);
        if (request.value("ctrl", false) || request.value("alt", false)) {
            cancel(state,true); state.history.clear(); state.pendingPrefixes.clear(); return false;
        }
        if (key == "CommitRaw") {
            std::string raw;
            for (const auto& selected : state.selected) raw += selected.source;
            commit(state,output,raw+state.raw);
            return true;
        }
        if (key == "Select" || key == "Highlight") {
            if (!request.contains("candidate_generation") || request.at("candidate_generation").get<uint64_t>() != state.candidateGeneration) return false;
            const auto index = request.value("index", -1);
            if (index < 0 || static_cast<size_t>(index) >= state.candidates.size()) return false;
            if (key == "Select") return select(session,state,index,output);
            cancel(state,true); state.selection = static_cast<size_t>(index); ++state.generation; return true;
        }
        if (!state.raw.empty() && (key == "Tab" || key == "PageUp" || key == "PageDown" || key == "-" || key == "=" || key == "_" || key == "+")) {
            cancel(state,true);
            const bool previous = key == "PageUp" || key == "-" || key == "_" || (key == "Tab" && shift);
            const auto count = state.candidates.size();
            const auto page = state.selection / state.pageSize;
            if (count) {
                const auto pages = (count + state.pageSize - 1) / state.pageSize;
                state.selection = (previous ? (page + pages - 1) % pages : (page + 1) % pages) * state.pageSize;
            }
            ++state.generation; return true;
        }
        const bool letter = key.size() == 1 && key[0] >= 'a' && key[0] <= 'z' && !shift;
        const bool separator = key == "'" && !state.raw.empty();
        const bool semicolon = key == ";" && !state.raw.empty() && config.value("input_mode", "pinyin") == "shuangpin" && shuangpin && shuangpin->usesSemicolon();
        if (letter || separator || semicolon) {
            const auto maxChars = config.value("engine", json::object()).value("tokenizer", json::object()).value("max_pinyin_chars",128);
            if (state.raw.size() >= static_cast<size_t>(maxChars)) return true;
            state.raw.insert(state.cursor,key); state.cursor += key.size(); update(session,state); return true;
        }
        if (state.raw.empty() && state.selected.empty()) {
            if (auto converted = punctuation(state,key)) { commit(state,output,*converted); return true; }
            // Passing an ordinary application key invalidates local prediction.
            state.history.clear(); state.pendingPrefixes.clear(); return false;
        }
        if (key.size()==1 && key[0]>='0' && key[0]<='9' && !shift) {
            const auto slot = key[0]=='0' ? 9 : key[0]-'1';
            return select(session,state,(state.selection/state.pageSize)*state.pageSize+slot,output);
        }
        if (key == "Space") {
            if (!select(session,state,state.selection,output)) commit(state,output,state.selectedText()+state.raw);
            return true;
        }
        if (key == "Enter") { commit(state,output,state.selectedText()+state.raw); return true; }
        if (key == "Escape") { clear(state); return true; }
        if (key == "Delete" && state.selection < state.candidates.size() && dictionary) {
            const auto& displayed = state.candidates[state.selection];
            const auto user=std::find_if(state.dictionary.begin(),state.dictionary.end(),[&](const auto& row) {
                return row.user && row.commit==displayed.commit && row.consumed==displayed.consumed;
            });
            if (user!=state.dictionary.end()) {
                if (request.contains("candidate_generation") && request.at("candidate_generation").get<uint64_t>() != state.candidateGeneration) return false;
                const auto reading=user->pinyin, word=user->commit;
                changeWord(reading,word,0);
                invalidateDeletedWord(reading,word);
                update(session,state);
                return true;
            }
        }
        if (key == "Up" || key == "Down") {
            cancel(state,true);
            if (!state.candidates.empty()) state.selection = (state.selection + state.candidates.size() + (key=="Down" ? 1 : -1)) % state.candidates.size();
            ++state.generation; return true;
        }
        if (key == "Backspace") {
            if (!state.cursor && !state.selected.empty()) unselect(state);
            else if (state.cursor) state.raw.erase(--state.cursor,1);
        } else if (key == "Delete") {
            if (state.cursor < state.raw.size()) state.raw.erase(state.cursor,1);
        } else if (key == "Left") {
            if (!state.cursor && !state.selected.empty()) unselect(state);
            else if (state.cursor) --state.cursor;
        } else if (key == "Right") state.cursor = std::min(state.raw.size(),state.cursor+1);
        else if (key == "Home") state.cursor = 0;
        else if (key == "End") state.cursor = state.raw.size();
        else {
            if (!select(session,state,state.selection,output)) commit(state,output,state.selectedText()+state.raw);
            if (!state.raw.empty()) return true;
            if (auto converted = punctuation(state,key)) { commit(state,output,*converted); return true; }
            state.history.clear(); state.pendingPrefixes.clear(); return false;
        }
        if (state.raw.empty() && state.selected.empty()) clear(state);
        else update(session,state);
        return true;
    }
    json response(const std::string& session,uint64_t seq,const State& state,bool eaten,const std::string& commit) const {
        const auto prefix = state.selectedText();
        json candidates = json::array();
        for (const auto& candidate : state.candidates) {
            json pieces = json::array();
            for (const auto& piece : candidate.pieces) pieces.push_back({{"text",piece.text},{"deleted",piece.deleted}});
            candidates.push_back({{"text",candidate.text},{"commit",prefix+candidate.commit},{"model",candidate.model},
                {"user",candidate.user},{"english",candidate.english},
                {"continues",!candidate.model && candidate.consumed < state.raw.size()},{"pieces",std::move(pieces)}});
        }
        return {{"version",1},{"session",session},{"seq",seq},{"eaten",eaten},{"preedit",prefix+state.raw},
            {"cursor",utf16Length(prefix+state.raw.substr(0,state.cursor))},{"commit",commit},
            {"commit_cursor_back",state.commitCursorBack},{"candidates",std::move(candidates)},
            {"selection",state.selection},{"page",state.selection/state.pageSize},{"page_size",state.pageSize},
            {"theme",config.value("theme","system")},
            {"background_color",config.value("background_color","#FAFBFF")},
            {"dark_background_color",config.value("dark_background_color","#282828")},
            {"dark_model_candidate_color",config.value("dark_model_candidate_color","#204532")},
            {"dark_user_candidate_color",config.value("dark_user_candidate_color","#442D50")},
            {"english_candidate_color",config.value("english_candidate_color","#FFF2C6")},
            {"dark_english_candidate_color",config.value("dark_english_candidate_color","#514627")},
            {"show_preedit",config.value("show_preedit",false)},
            {"candidate_layout",state.layout},
            {"model_candidate_color",config.value("model_candidate_color", "#DFF2E5")},
            {"user_candidate_color",config.value("user_candidate_color", "#FBE4EC")},
            {"generation",state.generation},{"candidate_generation",state.candidateGeneration},{"candidate_source",state.candidateSource},
            {"pending",state.pending},{"error",state.error}};
    }
};
Engine::Engine(const json& config) : impl_(std::make_unique<Impl>(config)) { }
Engine::Engine(const json& config, std::function<Result(const Request&)> inference)
    : impl_(std::make_unique<Impl>(config,std::move(inference))) { }
Engine::~Engine() = default;
std::shared_ptr<Engine::Change> Engine::prepare(const json& current, json next, bool reloadModel) {
    auto change=std::make_shared<Change>();
    if (changed(current,next,{"user_directory"})) throw std::runtime_error("Changing profiles requires a broker restart");
    if (changed(current,next,{"dictionary_path","language_model_path","input_mode"}) ||
        (next.value("input_mode","pinyin")=="shuangpin" && changed(current,next,{"shuangpin_scheme"}))) {
        change->resources=std::make_unique<Resources>(next);
        auto& r=*change->resources;
        if (!r.dictionaryError.empty()) throw std::runtime_error(r.dictionaryError);
        if (changed(current,next,{"language_model_path"}) && !next.value("language_model_path","").empty()
            && !r.languageModelError.empty()) throw std::runtime_error(r.languageModelError);
    }
    change->replaceEnglish=changed(current,next,{"english_dictionary_path"});
    if (change->replaceEnglish) change->english=loadEnglish(next);
    // A rapid disable/enable can supersede the queued unload before it runs.
    change->reloadModel=reloadModel || changed(current,next,{"model_enabled"});
    change->replaceModel=change->reloadModel || modelWords(current)!=modelWords(next) || changed(current,next,{"engine","context","context_slots","model_directory","input_mode"});
    change->next=std::move(next);
    return change;
}
void Engine::apply(Change& change,const std::function<void()>& persist) {
    auto& impl=*impl_;
    const auto& next=change.next;
    const bool historyChanged=changed(impl.config,next,{"history_characters","use_surrounding"});
    const bool userChanged=changed(impl.config,next,{"user_words_enabled","user_word_mode","user_words_exact_only"});
    const bool refresh=change.resources || change.replaceModel || change.replaceEnglish || historyChanged ||
        userChanged || changed(impl.config,next,{"invalid_input","prefer_unigram_single_syllable","model_in_split_mode",
        "english_min_letters","english_max_distance","english_words_first","user_words_first","candidate_source_priority"});
    if (change.resources) change.resources->attachLearning(next,impl.words);
    persist();
    if (refresh) for (auto& [name,state] : impl.states) {
        impl.invalidate(state);
        if (historyChanged) {
            state.history.clear();
            state.pendingPrefixes.clear();
        }
        if (change.replaceModel || historyChanged) state.id=impl.nextId++;
    }
    // Leave replaced resources with the caller for destruction outside the lock.
    if (change.resources) std::swap(static_cast<Resources&>(impl),*change.resources);
    else if (userChanged && impl.dictionary) {
        const bool enabled=ruleWords(next);
        impl.dictionary->setUserWordsEnabled(enabled);
        impl.dictionary->setUserWordsExactOnly(next.value("user_words_exact_only",true));
        if (impl.traditional) impl.traditional->enable(enabled);
    }
    if (change.replaceEnglish) {
        impl.englishDictionary.swap(change.english);
        impl.englishDictionaryError.clear();
    }
    if (changed(impl.config,next,{"pause_user_encoding"})) impl.lexicon.pause(next.value("pause_user_encoding",false));
    impl.config.swap(change.next);
    if (change.reloadModel) ++impl.modelRevision;
    if (change.replaceModel) impl.warmup();
}
json Engine::handle(const json& request) {
    auto& impl = *impl_;
    impl.drainWrites();
    const auto op = request.value("op", "");
    if (op=="status") {
        impl.drain();
        auto lexicon=impl.lexicon.status();
        // The worker may still be tearing down the previous binding. Publish
        // model-specific counters only after this configuration has warmed up.
        if (!impl.modelReady || !modelWords(impl.config)) {
            for (auto key : {"encoding_id","encoded","pending","unsupported","encoding_failed"})
                lexicon.erase(key);
            lexicon["ready"]=false;
            lexicon["running"]=false;
        }
        lexicon["write_failed"]=impl.writeFailed;
        lexicon["pending_keys"]=impl.pendingWords.size();
        lexicon["words"]=impl.words.size();
        return {{"version",1},{"user_lexicon",lexicon},{"model_ready",impl.modelReady},{"traditional_backend",impl.traditional ? "libime" : "tsv"},
            {"sessions",impl.states.size()},{"dictionary_ready",bool(impl.dictionary)},
            {"model_error",impl.modelError},{"dictionary_error",impl.dictionaryError},
            {"language_model_ready",bool(impl.languageModel || impl.traditional)},{"language_model_error",impl.languageModelError},
            {"english_dictionary_ready",bool(impl.englishDictionary)},{"english_dictionary_error",impl.englishDictionaryError},
            {"english_dictionary_entries",impl.englishDictionary ? impl.englishDictionary->size() : 0},
            {"language_model_order",impl.languageModel ? impl.languageModel->order() : impl.traditional ? 3 : 0},
            {"dictionary_entries",impl.dictionary ? impl.dictionary->size() : 0}};
    }
    const auto session = request.value("session", "");
    const auto seq = request.value("seq", uint64_t(0));
    if (request.value("version",0)!=1 || session.empty() || session.size()>128)
        throw std::runtime_error("Invalid engine protocol request");
    const auto current=impl.states.find(session);
    // TSF normally filters sensitive fields before IPC. Treat a sensitive
    // frame as a session boundary even if a client reuses its session ID.
    if (request.value("sensitive",false) ||
        (current==impl.states.end() && (op=="close" || op=="reset" || op=="poll"))) {
        if (current!=impl.states.end() && seq>current->second.lastSeq) {
            impl.cancel(current->second);
            impl.states.erase(current);
        }
        return {{"version",1},{"session",session},{"seq",seq},{"preedit",""},{"commit",""},
            {"eaten",false},{"pending",false},{"candidates",json::array()}};
    }
    impl.freezePresentedCandidates(request);
    impl.drain();
    if (current==impl.states.end()) {
        if (impl.states.size()>=256) throw std::runtime_error("Too many active input sessions");
    }
    auto& state = impl.states[session];
    if (state.raw.empty() && state.selected.empty()) {
        state.pageSize = std::clamp(impl.config.value("page_size",5),3,10);
        state.layout = impl.config.value("candidate_layout","vertical");
    }
    state.commitCursorBack = 0;
    if (!state.id) state.id = impl.nextId++;
    if (state.hasSeq && seq <= state.lastSeq) {
        auto answer = impl.response(session,seq,state,false,{}); answer["error"] = "Out-of-order or repeated request"; return answer;
    }
    state.hasSeq = true; state.lastSeq = seq;
    const auto beforeHistory = state.history;
    impl.synchronizeHistory(state,request);
    std::string commit;
    bool eaten = false;
    const bool refresh = state.refresh && (op=="poll" || op=="key");
    if (refresh) {
        impl.update(session,state);
        // Never apply a stale candidate click or number key to a rebuilt list.
        if (op=="key" && request.contains("candidate_generation"))
            return impl.response(session,seq,state,true,{});
    }
    if (op=="key" && request.contains("candidate_generation") &&
            request.at("candidate_generation").get<uint64_t>()!=state.candidateGeneration)
        return impl.response(session,seq,state,false,{});
    if (op == "key") eaten = impl.key(session,state,request,commit);
    else if (op == "reset" || op == "close") {
        impl.clear(state); state.history.clear(); state.pendingPrefixes.clear();
    } else if (op == "poll") {
        if (!refresh && beforeHistory != state.history && !state.raw.empty() && !state.frozen) impl.update(session,state);
    } else state.error = "Unsupported engine operation";
    auto answer = impl.response(session,seq,state,eaten,commit);
    if (op == "close" || op == "reset") impl.states.erase(session);
    return answer;
}
}
