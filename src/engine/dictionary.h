#pragma once
#include "language_model.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace euphony {
class EnglishDictionary {
public:
    explicit EnglishDictionary(const std::filesystem::path& path);
    std::vector<std::string> lookup(std::string_view input, size_t limit = 5, size_t maxDistance = 1, size_t minWordLength = 1) const;
    size_t size() const { return words_.size(); }
private:
    struct Word { std::string text; uint64_t frequency; size_t pivotDistance = 0; };
    struct Bucket { size_t begin, end, pivot, radius; };
    std::vector<Word> words_;
    std::vector<Bucket> buckets_;
};
struct DictionaryCandidate {
    std::string text;
    std::string pinyin;
    size_t consumed = 0; // bytes of original composition
    double score = 0;
    bool complete = false;
    bool predictive = false; // the reading is abbreviated or unfinished
};
class Dictionary {
public:
    explicit Dictionary(const std::filesystem::path& path);
    std::vector<DictionaryCandidate> lookup(std::string_view raw, size_t limit = 64,
        std::string_view history = {}, bool unigramOnly = false) const;
    // With libime, only mixed spellings and learned phrases need a rule trie.
    void loadReadings(const std::filesystem::path& source);
    std::vector<DictionaryCandidate> rules(std::string_view raw) const { return matches(raw,true,64); }
    const auto& selections() const { return learned_; }
    void copyLearning(const Dictionary& previous);
    void setLanguageModel(std::shared_ptr<const LanguageModel> model) { languageModel_ = std::move(model); }
    void setUserWordsExactOnly(bool value) { userWordsExactOnly_ = value; }
    void setUserWordsEnabled(bool value) { userWordsEnabled_ = value; }
    const std::unordered_set<std::string>& syllables() const { return syllables_; }
    std::string modelReading(const std::vector<std::string>& segments, std::string_view text) const;
    size_t size() const { return systemSize_ ? systemSize_ : entries_.size(); }
    void learn(std::string_view pinyin, std::string_view text);
    uint32_t frequency(std::string_view pinyin, std::string_view text) const;
    uint32_t priority(const DictionaryCandidate& candidate) const;
    void forget(std::string_view pinyin, std::string_view text);
    void loadLearning(const std::filesystem::path& file);
    void saveLearning(const std::filesystem::path& file) const;
private:
    struct Entry { std::string text, pinyin; double weight; bool userOnly = false; };
    struct Node { std::unordered_map<char, uint32_t> next; std::vector<uint32_t> entries; };
    void insert(std::vector<Node>& trie, std::string_view key, uint32_t entry);
    std::vector<DictionaryCandidate> matches(std::string_view raw, bool prefixes, size_t limit,
        const LanguageModel::State* context = nullptr, bool unigramOnly = false) const;
    double rank(const Entry&) const;
    void addLearnedEntry(std::string_view pinyin,std::string_view text);
    size_t systemSize_ = 0;
    std::vector<Entry> entries_;
    std::vector<Node> full_{1}, initials_{1};
    std::unordered_set<std::string> syllables_;
    std::unordered_map<std::string, uint32_t> learned_;
    mutable std::unordered_map<std::string, uint32_t> saved_;
    std::shared_ptr<const LanguageModel> languageModel_;
    bool userWordsExactOnly_ = true;
    bool userWordsEnabled_ = true;
};
std::vector<std::string> splitPinyin(std::string_view);
std::string utf8Tail(std::string_view text, size_t characters);
size_t utf16Length(std::string_view text);
}
