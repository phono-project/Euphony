#include "dictionary.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <unordered_set>
#include <mutex>
#ifdef _WIN32
#include <windows.h>
#endif

namespace euphony {
namespace {
// Exact for pivots; a diagonal band and row cutoff suffice for membership tests.
size_t englishDistance(std::string_view a,std::string_view b,size_t cutoff) {
    if (a.size()>b.size()) std::swap(a,b);
    if (b.size()-a.size()>cutoff) return cutoff+1;
    cutoff=std::min(cutoff,b.size());
    const auto outside=cutoff+1;
    std::vector<size_t> previous(b.size()+1,outside),current(b.size()+1,outside);
    for(size_t j=0;j<=std::min(b.size(),cutoff);++j)previous[j]=j;
    for(size_t i=1;i<=a.size();++i) {
        std::fill(current.begin(),current.end(),outside);
        if(i<=cutoff)current[0]=i;
        const auto first=i>cutoff?i-cutoff:1;
        const auto last=std::min(b.size(),i+cutoff);
        auto minimum=current[0];
        for(size_t j=first;j<=last;++j) {
            current[j]=std::min({previous[j]+1,current[j-1]+1,previous[j-1]+(a[i-1]!=b[j-1])});
            minimum=std::min(minimum,current[j]);
        }
        if(minimum>cutoff)return outside;
        previous.swap(current);
    }
    return previous[b.size()];
}
}
EnglishDictionary::EnglishDictionary(const std::filesystem::path& path) {
    std::ifstream stream(path);
    if (!stream) throw std::runtime_error("Cannot open English dictionary");
    std::string line;
    while (std::getline(stream,line)) {
        std::istringstream row(line);
        Word word;
        if (!(row >> word.text >> word.frequency) || word.text.empty() ||
            word.text.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos) continue;
        words_.push_back(std::move(word));
    }
    if (words_.empty()) throw std::runtime_error("English dictionary is empty");
    std::stable_sort(words_.begin(),words_.end(),[](const auto& a,const auto& b) {
        if(a.text.size()!=b.text.size())return a.text.size()<b.text.size();
        return a.text<b.text;
    });
    words_.erase(std::unique(words_.begin(),words_.end(),[](const auto& a,const auto& b) { return a.text==b.text; }),words_.end());
    // Each length group is split into contiguous lexicographic buckets.
    for(size_t begin=0;begin<words_.size();) {
        size_t end=begin+1;
        while(end<words_.size() && end-begin<64 && words_[end].text.size()==words_[begin].text.size())++end;
        Bucket bucket{begin,end,begin+(end-begin)/2,0};
        for(size_t i=begin;i<end;++i) {
            words_[i].pivotDistance=englishDistance(words_[i].text,words_[bucket.pivot].text,words_[i].text.size());
            bucket.radius=std::max(bucket.radius,words_[i].pivotDistance);
        }
        buckets_.push_back(bucket);begin=end;
    }
}
std::vector<std::string> EnglishDictionary::lookup(std::string_view input,size_t limit,size_t maxDistance,size_t minWordLength) const {
    if (input.empty() || input.find_first_not_of("abcdefghijklmnopqrstuvwxyz")!=input.npos || !limit) return {};
    // The greatest possible edit distance is the longer word's length.
    maxDistance=std::min(maxDistance,std::max(input.size(),words_.back().text.size()));
    const auto minLength=std::max(minWordLength,input.size()>maxDistance?input.size()-maxDistance:0);
    auto first=std::lower_bound(buckets_.begin(),buckets_.end(),minLength,[&](const auto& bucket,size_t length) {
        return words_[bucket.begin].text.size()<length;
    });
    std::vector<const Word*> matches;
    for(auto it=first;it!=buckets_.end() && words_[it->begin].text.size()<=input.size()+maxDistance;++it) {
        const auto& pivot=words_[it->pivot].text;
        const auto distance=englishDistance(input,pivot,std::max(input.size(),pivot.size()));
        // d(q,w) >= d(q,p)-radius, and >= |d(q,p)-d(w,p)|.
        if(distance>it->radius+maxDistance)continue;
        for(size_t i=it->begin;i<it->end;++i) {
            const auto pivotDistance=words_[i].pivotDistance;
            if(distance>pivotDistance+maxDistance || pivotDistance>distance+maxDistance)continue;
            if(englishDistance(input,words_[i].text,maxDistance)<=maxDistance)matches.push_back(&words_[i]);
        }
    }
    auto rank=[&](const Word* a,const Word* b) {
        if ((a->text==input)!=(b->text==input)) return a->text==input;
        if (a->frequency!=b->frequency) return a->frequency>b->frequency;
        return a->text<b->text;
    };
    const auto count=std::min(limit,matches.size());
    std::partial_sort(matches.begin(),matches.begin()+count,matches.end(),rank);
    std::vector<std::string> result;
    for (size_t i=0;i<count;++i) result.push_back(matches[i]->text);
    return result;
}
std::vector<std::string> splitPinyin(std::string_view text) {
    std::vector<std::string> result;
    for (size_t start = 0; start < text.size();) {
        auto end = text.find('\'', start);
        if (end == text.npos) end = text.size();
        if (end > start) result.emplace_back(text.substr(start, end - start));
        start = end + 1;
    }
    return result;
}
std::string utf8Tail(std::string_view text, size_t count) {
    size_t start = text.size();
    while (count-- && start) {
        --start;
        while (start && (static_cast<unsigned char>(text[start]) & 0xc0) == 0x80) --start;
    }
    return std::string(text.substr(start));
}
size_t utf16Length(std::string_view text) {
    size_t count = 0;
    for (size_t i = 0; i < text.size();) {
        auto c = static_cast<unsigned char>(text[i]);
        size_t bytes = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        count += bytes == 4 ? 2 : 1;
        i += std::min(bytes, text.size() - i);
    }
    return count;
}
void Dictionary::insert(std::vector<Node>& trie, std::string_view key, uint32_t entry) {
    uint32_t node = 0;
    for (char c : key) {
        auto it = trie[node].next.find(c);
        if (it != trie[node].next.end()) { node = it->second; continue; }
        const auto next = static_cast<uint32_t>(trie.size());
        trie[node].next.emplace(c, next);
        trie.emplace_back();
        node = next;
    }
    trie[node].entries.push_back(entry);
}
Dictionary::Dictionary(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open libime dictionary: " + path.string());
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line.front() == '#') continue;
        std::istringstream fields(line);
        Entry entry{};
        if (!(fields >> std::quoted(entry.text) >> entry.pinyin)) continue;
        if (!(fields >> entry.weight)) entry.weight = 0;
        if (!std::isfinite(entry.weight) || entry.text.empty()) continue;
        auto syllables = splitPinyin(entry.pinyin);
        if (syllables.empty()) continue;
        std::string flat, initials;
        bool valid = true;
        for (auto& syllable : syllables) {
            for (auto& c : syllable) {
                if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
                if ((c < 'a' || c > 'z')) valid = false;
            }
            if (!valid) break;
            flat += syllable;
            initials += syllable[0];
            syllables_.insert(syllable);
        }
        if (!valid) continue;
        entry.pinyin.clear();
        for (auto& syllable : syllables) {
            if (!entry.pinyin.empty()) entry.pinyin += '\'';
            entry.pinyin += syllable;
        }
        const auto id = static_cast<uint32_t>(entries_.size());
        entries_.push_back(std::move(entry));
        insert(full_, flat, id);
        insert(initials_, initials, id);
    }
    if (entries_.empty()) throw std::runtime_error("libime dictionary contains no usable entries");
}
void Dictionary::loadReadings(const std::filesystem::path& source) {
    std::ifstream in(source);
    if (!in) throw std::runtime_error("Cannot open system reading table");
    // Keep only single-character pronunciations for abbreviated model completions.
    // Do not construct a second full system dictionary in the broker.
    for (std::string line; std::getline(in,line);) {
        if (line.empty() || line.front()=='#') continue;
        ++systemSize_;
        if (line.find('\'') != std::string::npos) continue;
        Entry entry{};
        std::istringstream fields(line);
        if (!(fields >> entry.text >> entry.pinyin >> entry.weight)) continue;
        syllables_.insert(entry.pinyin);
        entry.userOnly = true;
        insert(initials_,entry.pinyin.substr(0,1),static_cast<uint32_t>(entries_.size()));
        entries_.push_back(std::move(entry));
    }
}
void Dictionary::copyLearning(const Dictionary& previous) {
    learned_ = previous.learned_;
    saved_ = previous.saved_;
    for (const auto& [key,count] : learned_) {
        const auto split = key.find('\t');
        if (count && split!=key.npos) addLearnedEntry(key.substr(0,split),key.substr(split+1));
    }
}
std::string Dictionary::modelReading(const std::vector<std::string>& segments, std::string_view text) const {
    std::string reading;
    for (const auto& segment : segments) {
        if (segment.empty() || text.empty()) return {};
        size_t end = 1;
        while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) ++end;
        const auto character = text.substr(0, end);
        text.remove_prefix(end);
        if (!reading.empty()) reading += '\'';
        if (segment.size() > 1 && syllables_.contains(segment)) {
            reading += segment;
            continue;
        }
        // Resolve an initial against the chosen character, even if the full
        // model phrase is missing from the dictionary.
        const auto initial = initials_[0].next.find(segment.front());
        if (initial == initials_[0].next.end()) return {};
        const Entry* best = nullptr;
        for (auto id : initials_[initial->second].entries) {
            const auto& entry = entries_[id];
            if (entry.text != character || !entry.pinyin.starts_with(segment)) continue;
            if (entry.pinyin == segment) {
                best = &entry;
                break;
            }
            if (!best || entry.weight > best->weight) best = &entry;
        }
        if (!best) return {};
        reading += best->pinyin;
    }
    return text.empty() ? reading : std::string{};
}
double Dictionary::rank(const Entry& entry) const {
    auto it = learned_.find(entry.pinyin + "\t" + entry.text);
    // libime text weights are log10 scores. User selections supply a bounded
    // ranking bonus without persisting document history or model proposals.
    return entry.weight + (!userWordsEnabled_ || it == learned_.end() ? 0.0 : 2.0 * std::log1p(it->second));
}
std::vector<DictionaryCandidate> Dictionary::matches(std::string_view raw, bool prefixes, size_t limit,
    const LanguageModel::State* context, bool unigramOnly) const {
    std::string normalized;
    std::vector<size_t> sourceEnd;
    std::vector<size_t> boundaries;
    for (size_t i = 0; i < raw.size(); ++i) {
        char c = raw[i];
        if (c == '\'' || c == ' ') { if (!normalized.empty()) boundaries.push_back(normalized.size()); continue; }
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c < 'a' || c > 'z') break;
        normalized += c;
        sourceEnd.push_back(i + 1);
    }
    if (normalized.empty()) return {};
    std::vector<DictionaryCandidate> results;
    auto accept = [&](uint32_t id, size_t consumed, bool complete, bool abbreviated, bool completing = false) {
        const auto& entry = entries_[id];
        if (entry.userOnly && (!userWordsEnabled_ || !frequency(entry.pinyin,entry.text))) return;
        if (unigramOnly && (abbreviated || completing || !complete || entry.pinyin != normalized ||
            entry.pinyin.find('\'') != std::string::npos || utf8Tail(entry.text, 1) != entry.text)) return;
        if (completing && !abbreviated) {
            const auto tokens=splitPinyin(entry.pinyin);
            size_t total=0;for(const auto& token:tokens)total+=token.size();
            // A completion can extend only the last syllable of this word.
            // niha may propose ni'hao, but cannot invent ni'hao'ma.
            if(tokens.empty() || consumed<=total-tokens.back().size() || consumed>=total)return;
        }
        if (!abbreviated && !boundaries.empty()) {
            std::unordered_set<size_t> syllableEnds;
            size_t pos = 0;
            for (const auto& token : splitPinyin(entry.pinyin)) { pos += token.size(); syllableEnds.insert(pos); }
            for (auto boundary : boundaries) if (boundary < consumed && !syllableEnds.contains(boundary)) return;
        }
        double score = rank(entry);
        if (languageModel_) {
            if (unigramOnly) score = languageModel_->unigram(entry.text);
            else {
                LanguageModel::State next;
                score += context ? languageModel_->scoreText(*context, entry.text, next) : languageModel_->unigram(entry.text);
            }
        }
        results.push_back({entry.text, entry.pinyin, sourceEnd[consumed - 1],
            score - (abbreviated ? 8.0 : 0.0) - (completing ? 5.0 : 0.0) - 4.0 * splitPinyin(entry.pinyin).size(), complete, completing || abbreviated});
    };
    auto visit = [&](const std::vector<Node>& trie, bool abbreviated) {
        uint32_t node = 0;
        size_t matched = 0;
        for (char c : normalized) {
            auto it = trie[node].next.find(c);
            if (it == trie[node].next.end()) break;
            node = it->second;
            ++matched;
            if (prefixes || matched == normalized.size())
                for (auto id : trie[node].entries) accept(id, matched, matched == normalized.size(), abbreviated);
        }
        // Complete the final syllable while typing, but never consume bytes the
        // user did not enter. Bound traversal of very short prefixes.
        if (matched == normalized.size()) {
            std::vector<std::pair<uint32_t, int>> todo{{node, 0}};
            size_t visited = 0;
            while (!todo.empty() && ++visited < 12000) {
                auto [current, depth] = todo.back(); todo.pop_back();
                if (depth > 0)
                    for (auto id : trie[current].entries) {
                        const auto syllableCount = splitPinyin(entries_[id].pinyin).size();
                        // A completion extends one unfinished syllable. Avoid
                        // displaying an entire unrelated phrase for one letter.
                        if (abbreviated || syllableCount == 1 || normalized.size() > 2)
                            accept(id, matched, true, abbreviated, true);
                    }
                if (depth < (abbreviated ? 0 : 4))
                    for (const auto& [c, next] : trie[current].next) { (void)c; todo.emplace_back(next, depth + 1); }
            }
        }
    };
    visit(full_, false);
    if (normalized.size() <= 12 && boundaries.empty()) visit(initials_, true);
    std::stable_sort(results.begin(), results.end(), [this](const auto& a, const auto& b) {
        if (priority(a) != priority(b)) return priority(a) > priority(b);
        if (a.complete != b.complete) return a.complete;
        if (a.consumed != b.consumed) return a.consumed > b.consumed;
        return a.score > b.score;
    });
    std::unordered_set<std::string> seen;
    std::erase_if(results, [&](const auto& c) {
        return !seen.insert(c.text + "\t" + (userWordsEnabled_ && frequency(c.pinyin,c.text) ? c.pinyin : std::to_string(c.consumed))).second;
    });
    if (limit && results.size() > limit) results.resize(limit);
    return results;
}
std::vector<DictionaryCandidate> Dictionary::lookup(std::string_view raw, size_t limit,
    std::string_view history, bool unigramOnly) const {
    auto context = languageModel_ ? languageModel_->contextState(history) : LanguageModel::State{};
    // Prefer a path of complete syllables, with an unfinished final syllable.
    // Short input keeps alternate readings; longer input uses one global path.
    // Like libime's longest-match parser, a complete syllable beats initials.
    std::vector<size_t> nextBoundary(raw.size()+1, raw.size()+1);
    std::vector<int> cost(raw.size()+1, 100000);
    cost.back()=0;
    for (size_t pos=raw.size(); pos-->0;) {
        if (raw[pos]=='\'' || raw[pos]==' ') { cost[pos]=cost[pos+1]; nextBoundary[pos]=pos+1; continue; }
        for (size_t len=std::min(size_t(6),raw.size()-pos);len>0;--len) {
            std::string token(raw.substr(pos,len));
            for (auto& c:token) if(c>='A' && c<='Z') c+='a'-'A';
            const bool full=syllables_.contains(token);
            const bool partial=!full && pos+len==raw.size() &&
                std::any_of(syllables_.begin(),syllables_.end(),[&](const auto& syl){return syl.starts_with(token);});
            const int candidate=cost[pos+len]+1+(partial?2:0);
            if ((full || partial) && candidate<cost[pos]) { cost[pos]=candidate; nextBoundary[pos]=pos+len; }
        }
    }
    const bool constrained=raw.size()>6 && cost[0]<100000;
    std::vector<bool> boundary(raw.size()+1,false);
    if (constrained) for(size_t pos=0;pos<raw.size();pos=nextBoundary[pos]) { boundary[pos]=true; boundary[nextBoundary[pos]]=true; }
    auto compatible=[&](const DictionaryCandidate& word,size_t pos) {
        if (!constrained) return true;
        const auto end=pos+word.consumed;
        if (end>raw.size() || !boundary[pos] || !boundary[end]) return false;
        size_t source=pos;
        for(const auto& token:splitPinyin(word.pinyin)) {
            for(char c:token) {
                if(source==end) return end==raw.size(); // final-syllable completion
                char entered=raw[source++];
                if(entered>='A' && entered<='Z') entered+='a'-'A';
                if(c!=entered) return false; // no initials inside full pinyin
            }
            if(!boundary[source]) return false;
            while(source<end && (raw[source]=='\'' || raw[source]==' ')) ++source;
        }
        return source==end;
    };
    auto result = matches(raw, true, constrained ? 0 : limit, languageModel_ ? &context : nullptr, unigramOnly);
    std::erase_if(result,[&](const auto& word){return !compatible(word,0);});
    if (unigramOnly) return result;
    // A small beam gives an immediate fallback while the model runs.
    if (!languageModel_ && !result.empty() && result.front().complete) {
        if (result.size()>limit) result.resize(limit);
        return result;
    }
    struct Beam { std::string text, pinyin; double score; size_t words; LanguageModel::State state; bool predictive = false; };
    std::vector<std::vector<Beam>> beams(raw.size() + 1);
    beams[0].push_back({{}, {}, 0, 0, context});
    for (size_t pos = 0; pos < raw.size(); ++pos) {
        if (beams[pos].empty()) continue;
        if (raw[pos] == '\'') { beams[pos + 1] = beams[pos]; continue; }
        auto words = matches(raw.substr(pos), true, (languageModel_ || constrained) ? 0 : 12);
        std::erase_if(words,[&](const auto& word){return !compatible(word,pos);});
        // Preserve competing word lengths. Truncating all words together can
        // remove single-character paths before the LM can compare a sentence.
        std::unordered_map<size_t, size_t> perEnd;
        for (const auto& word : words) {
            if (languageModel_ && perEnd[word.consumed]++ >= 12) continue;
            const auto end = pos + word.consumed;
            if (end > raw.size() || !word.consumed) continue;
            for (const auto& previous : beams[pos]) {
                auto score = word.score;
                auto next = previous.state;
                if (languageModel_) {
                    // matches used an independent unigram for pruning; replace
                    // it with the probability conditioned on this beam's words.
                    score += languageModel_->scoreText(previous.state, word.text, next) - languageModel_->unigram(word.text);
                }
                beams[end].push_back({previous.text + word.text,
                    previous.pinyin + (previous.pinyin.empty() ? "" : "'") + word.pinyin,
                    previous.score + score - (languageModel_ ? 0.0 : 0.5), previous.words + 1, std::move(next),
                    previous.predictive || word.predictive});
            }
            auto& target = beams[end];
            std::stable_sort(target.begin(), target.end(), [](const auto& a, const auto& b) { return a.score > b.score; });
            if (target.size() > (languageModel_ ? 12 : 4)) target.resize(languageModel_ ? 12 : 4);
        }
    }
    std::vector<DictionaryCandidate> combined;
    const bool shortInput = languageModel_ && cost[0] == 2;
    const auto exact = [&](const auto& candidate) {
        return candidate.complete && !candidate.predictive && candidate.consumed == raw.size();
    };
    std::optional<double> bestExact;
    if (shortInput) {
        for (const auto& candidate : result)
            if (exact(candidate) && (!bestExact || candidate.score > *bestExact)) bestExact = candidate.score;
    }
    size_t novelCount = 0;
    std::optional<DictionaryCandidate> unknownFallback;
    for (const auto& beam : beams.back()) {
        if (beam.words < 2) continue;
        DictionaryCandidate candidate{beam.text, beam.pinyin, raw.size(), beam.score, true, beam.predictive};
        if (shortInput) {
            if (beam.predictive || utf8Tail(beam.text, 2) != beam.text) continue;
            // Keep alternative scoring for an attested word without spending
            // a slot on it. For a new combination, protect the word list.
            const bool attested = std::any_of(result.begin(), result.end(), [&](const auto& word) {
                return exact(word) && word.text == beam.text && word.pinyin == beam.pinyin;
            });
            if (!attested) {
                if (novelCount >= (bestExact ? 1u : 2u)) continue;
                const auto last = utf8Tail(beam.text, 1);
                const std::string_view first(beam.text.data(), beam.text.size() - last.size());
                if (!languageModel_->known(first) || !languageModel_->known(last)) {
                    if (!bestExact && !unknownFallback) unknownFallback = std::move(candidate);
                    continue;
                }
                if (bestExact) {
                    // The phrase must be competitive and its final transition
                    // must use a bigram or trigram, including with prior text.
                    constexpr double maxShortPhraseGap = 1.5; // log10 probability
                    if (beam.score < *bestExact - maxShortPhraseGap) continue;
                    LanguageModel::State firstState, lastState;
                    languageModel_->score(context, first, firstState);
                    unsigned matchedOrder = 0;
                    languageModel_->score(firstState, last, lastState, &matchedOrder);
                    if (matchedOrder < 2) continue;
                }
                ++novelCount;
            }
        }
        combined.push_back(std::move(candidate));
    }
    if (!novelCount && unknownFallback) combined.push_back(std::move(*unknownFallback));
    result.insert(result.begin(),combined.begin(),combined.end());
    std::stable_sort(result.begin(), result.end(), [this](const auto& a, const auto& b) {
        if (priority(a) != priority(b)) return priority(a) > priority(b);
        if (!languageModel_) return false;
        if (a.complete != b.complete) return a.complete;
        if (a.consumed != b.consumed) return a.consumed > b.consumed;
        return a.score > b.score;
    });
    std::unordered_set<std::string> seen;
    std::erase_if(result,[&](const auto& candidate){
        return !seen.insert(candidate.text+"\t"+(userWordsEnabled_ && frequency(candidate.pinyin,candidate.text) ? candidate.pinyin : std::to_string(candidate.consumed))).second;
    });
    if (result.size() > limit) result.resize(limit);
    return result;
}
void Dictionary::learn(std::string_view pinyin, std::string_view text) {
    auto& count = learned_[std::string(pinyin) + "\t" + std::string(text)];
    count = std::min(count + 1, uint32_t(100000));
    addLearnedEntry(pinyin,text);
}
uint32_t Dictionary::frequency(std::string_view pinyin, std::string_view text) const {
    const auto it = learned_.find(std::string(pinyin) + "\t" + std::string(text));
    return it == learned_.end() ? 0 : it->second;
}
uint32_t Dictionary::priority(const DictionaryCandidate& candidate) const {
    if (!userWordsEnabled_) return 0;
    if (userWordsExactOnly_ && (!candidate.complete || candidate.predictive)) return 0;
    if (!candidate.complete && utf8Tail(candidate.text,1) == candidate.text) return 0;
    return frequency(candidate.pinyin,candidate.text);
}
void Dictionary::forget(std::string_view pinyin, std::string_view text) {
    learned_.erase(std::string(pinyin) + "\t" + std::string(text));
}
void Dictionary::addLearnedEntry(std::string_view pinyin,std::string_view text) {
    if (text.empty() || pinyin.empty()) return;
    std::string flat,initials;
    for(const auto& syllable:splitPinyin(pinyin)) {
        if (!syllables_.contains(syllable)) return;
        flat+=syllable;initials+=syllable[0];
    }
    uint32_t node=0;
    bool found=true;
    for(char c:flat) {
        auto child=full_[node].next.find(c);
        if(child==full_[node].next.end()){found=false;break;}
        node=child->second;
    }
    if(found)
        for(auto id:full_[node].entries)
            if(entries_[id].pinyin==pinyin && entries_[id].text==text)return;
    const auto id=static_cast<uint32_t>(entries_.size());
    entries_.push_back({std::string(text),std::string(pinyin),0.0,true});
    insert(full_,flat,id);insert(initials_,initials,id);
}
void Dictionary::loadLearning(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in) return;
    try {
        learned_ = nlohmann::json::parse(in).at("selections").get<decltype(learned_)>(); saved_ = learned_;
        for(const auto& [key,count]:learned_) {
            (void)count;
            const auto separator=key.find('\t');
            if(separator!=std::string::npos)addLearnedEntry(std::string_view(key).substr(0,separator),std::string_view(key).substr(separator+1));
        }
    }
    catch (const nlohmann::json::exception&) { learned_.clear(); }
}
void Dictionary::saveLearning(const std::filesystem::path& file) const {
    if (file.empty()) return;
    static std::mutex persistenceMutex;
    std::lock_guard lock(persistenceMutex);
    std::filesystem::create_directories(file.parent_path());
    auto temporary = file; temporary += ".tmp";
    std::unordered_map<std::string, uint32_t> merged;
    // Merge only local deltas so an unchanged snapshot cannot resurrect a deletion.
    try {
        std::ifstream existing(file);
        if (existing) {
            auto stored = nlohmann::json::parse(existing).at("selections").get<decltype(learned_)>();
            merged = std::move(stored);
        }
    } catch (const nlohmann::json::exception&) { }
    for (const auto& [key,count] : saved_)
        if (!learned_.contains(key)) merged.erase(key);
    for (const auto& [key,count] : learned_) {
        const auto previous = saved_.find(key);
        const auto baseline = previous == saved_.end() ? 0 : previous->second;
        const auto delta = count > baseline ? count - baseline : 0;
        if (!delta) continue;
        merged[key] = static_cast<uint32_t>(std::min(uint64_t(100000),uint64_t(merged[key])+delta));
    }
    { std::ofstream out(temporary, std::ios::trunc); if (!out) return;
      out << nlohmann::json{{"schema_version", "1.0"}, {"selections", merged}}.dump(2);
      if (!out) return; }
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const auto error=GetLastError(); DeleteFileW(temporary.c_str());
        throw std::runtime_error("Cannot persist dictionary selections (Windows error "+std::to_string(error)+")");
    }
#else
    std::filesystem::rename(temporary,file);
#endif
    saved_ = learned_;
}
}
