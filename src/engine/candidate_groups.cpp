#include "candidate_groups.h"
#include "dictionary.h"
#include "sdk.h"
#include <map>

namespace euphony {
using nlohmann::json;

std::vector<Candidate> rankCandidates(Api* api, const json& config, size_t length,
    const std::vector<Candidate>& models, const std::vector<Candidate>& english,
    const std::vector<Candidate>& dictionary) {
    const auto model=config.value("model_weight",100), user=config.value("user_weight",40);
    const auto native=config.value("native_weight",0);
    const auto prefix=std::min(user,std::max(0,model-native-1));
    struct Source {
        const char* id;
        int weight;
        json hits=json::array();
    };
    Source sources[]={{"user",user},{"model",model},{"english",config.value("english_weight",20)},
                      {"prefix",prefix},{"native",native}};
    // The first presentation wins (model, English, native). The user reading
    // belongs to the group independently of which action produces the commit.
    std::map<std::pair<std::string,size_t>,size_t> index;
    std::vector<Candidate> groups;
    auto group=[&](const Candidate& row) {
        auto [it,added]=index.try_emplace({row.commit,row.consumed},groups.size());
        if (added) groups.push_back(row);
        return it->second;
    };
    auto hit=[&](Source& source,size_t id) {
        const auto& row=groups[id];
        auto effect=std::to_string(row.consumed);
        if (row.commit.empty()) effect+=":delete";
        source.hits.push_back({{"text",row.commit.empty()?"-":row.commit},{"effect",effect},
                               {"action",id},{"rank",source.hits.size()}});
    };
    for (const auto& row:models) hit(sources[1],group(row));
    for (const auto& row:english) {
        auto id=group(row);
        groups[id].english=true;
        hit(sources[2],id);
    }
    std::vector<size_t> personal;
    for (const auto& row:dictionary) {
        const auto id=group(row);
        auto& entry=groups[id];
        if (!entry.traditional && native) hit(sources[4],id);
        entry.traditional=true;
        if (!row.user) continue;
        if (entry.userReading.empty() && (entry.consumed==length || utf8Tail(entry.commit,1)!=entry.commit))
            personal.push_back(id);
        if (entry.userReading.empty() || row.preferred>entry.preferred ||
            (row.preferred==entry.preferred && row.frequency>entry.frequency)) {
            entry.user=true;
            entry.userReading=row.pinyin;
            if (!entry.model && !entry.english) entry.pinyin=row.pinyin;
            entry.preferred=row.preferred;
            entry.frequency=row.frequency;
        }
    }
    std::stable_sort(personal.begin(),personal.end(),[&](auto a,auto b){
        return groups[a].frequency>groups[b].frequency;
    });
    for (auto id:personal) hit(sources[groups[id].preferred?0:3],id);
    // A zero-weight final source cannot change earlier ranks. Keep its long
    // tail out of the SDK JSON round trip, including for single syllables.
    if (!api || (!native && models.empty() && english.empty() && personal.empty())) return groups;
    auto input=json::array();
    for (auto& source:sources)
        input.push_back({{"id",source.id},{"weight",source.weight},{"hits",std::move(source.hits)}});
    const json policy={{"policy_version","1.0"},{"sources",std::move(input)}};
    char* raw=nullptr;
    if (api->phono_candidates_rank(policy.dump().c_str(),&raw)!=PHONO_OK)
        throw std::runtime_error("Invalid candidate ranking policy");
    std::unique_ptr<char,decltype(api->phono_free)> buffer(raw,api->phono_free);
    std::vector<Candidate> result;
    result.reserve(groups.size());
    std::vector<bool> emitted(groups.size());
    for (const auto& item:json::parse(raw)) {
        auto id=item.at("evidence").at(0).at("action").get<size_t>();
        result.push_back(std::move(groups.at(id)));
        emitted[id]=true;
    }
    for (size_t id=0;id<groups.size();++id)
        if (!emitted[id]) result.push_back(std::move(groups[id]));
    return result;
}
}
