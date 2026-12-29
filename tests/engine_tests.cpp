#include "engine/engine.h"
#include "tsf/candidate_view.h"
#include "common/candidate_colors.h"
#include "engine/lexicon.h"
#include "engine/dictionary.h"
#include "engine/language_model.h"
#include "engine/presentation.h"
#include "engine/shuangpin.h"
#include "engine/worker.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

using namespace euphony;
using json = nlohmann::json;
void check(bool condition,const char* message) { if (!condition) throw std::runtime_error(message); }
static void seedLegacy(const std::filesystem::path& dir,const Dictionary& dictionary) {
    std::filesystem::create_directories(dir);
    std::ofstream(dir/"learning.json") << json{{"schema_version","1.0"},{"selections",dictionary.selections()}};
}
static Frequencies stored(const std::filesystem::path& dir) {
    Lexicon store;
    auto words=store.open(dir);
    check(store.status().value("available",false),"could not read the closed user database");
    return words;
}
static void restore(Dictionary& dictionary,const std::filesystem::path& dir) {
    for (const auto& [key,count]:stored(dir)) {
        auto split=key.find('\t');
        dictionary.setFrequency(key.substr(0,split),key.substr(split+1),count);
    }
}
static void put(const std::filesystem::path& dir,const std::string& py,const std::string& word) {
    Lexicon store;
    store.open(dir);
    check(store.change(py,word,1),"seed user database");
}
static json lexiconStatus(Engine& engine) {
    return engine.handle({{"op","status"}}).at("user_lexicon");
}
size_t referenceDistance(const std::string& a,const std::string& b) {
    std::vector<std::vector<size_t>> d(a.size()+1,std::vector<size_t>(b.size()+1));
    for(size_t i=0;i<=a.size();++i)d[i][0]=i;
    for(size_t j=0;j<=b.size();++j)d[0][j]=j;
    for(size_t i=1;i<=a.size();++i)for(size_t j=1;j<=b.size();++j)
        d[i][j]=std::min({d[i-1][j]+1,d[i][j-1]+1,d[i-1][j-1]+(a[i-1]!=b[j-1])});
    return d.back().back();
}
struct Client {
    Engine& engine;
    std::string session;
    uint64_t seq = 0;
    json request(std::string op,std::string key={},json extras=json::object()) {
        json input{{"version",1},{"session",session},{"seq",++seq},{"op",op},{"key",key},
            {"sensitive",false},{"context_valid",false},{"surrounding",""}};
        input.update(extras);
        return engine.handle(input);
    }
    json type(std::string text) { json response; for(char c:text) response=request("key",std::string(1,c)); return response; }
};
static json waitForModel(Client& client,json reply) {
    for (int i=0; i<2000 && reply.at("pending").get<bool>(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        reply=client.request("poll");
    }
    check(!reply.at("pending").get<bool>(),"model result deadline");
    return reply;
}
static size_t row(const json& reply,const std::string& text) {
    const auto& list=reply.at("candidates");
    for (size_t i=0; i<list.size(); ++i) if (list[i]["text"]==text) return i;
    throw std::runtime_error("missing expected traditional candidate: "+text);
}
static void brokerEngineTests(const std::filesystem::path& temp) {
    const std::filesystem::path data=EUPHONY_TEST_DATA_DIR;
    const auto user=temp/"broker";
    json settings{{"dictionary_path",(data/"libime.tsv").string()},
        {"language_model_path",(data/"zh_CN.lm").string()},{"model_enabled",false},
        {"user_directory",user.string()},{"input_mode","pinyin"},{"learning",true}};
    Engine engine(settings);
    auto status=[&]{return engine.handle({{"op","status"}});};
    auto apply=[&](json patch) {
        auto next=settings; next.update(patch);
        auto change=Engine::prepare(settings,next);
        engine.apply(*change,[&]{settings=next;});
    };
    check(status()["traditional_backend"]=="libime","bundled dictionary uses the private DLL");
    Client a{engine,"a"},b{engine,"b"};
    auto answer=a.type("ni");
    check(answer["candidate_source"]=="unigram" && answer["candidates"][0]["text"]=="你","single syllable route");
    check(answer.at("anchor_candidates")==true && answer.at("candidate_wait_ms")==0,
        "dictionary-only results appear immediately");
    const auto token=answer["candidate_generation"];
    apply({{"page_size",4},{"candidate_layout","horizontal"}});
    answer=a.request("poll");
    check(answer["candidate_generation"]==token && answer["page_size"]==5,"layout update preserves active list");
    auto other=b.type("hao");
    check(other["page_size"]==4 && other["candidate_layout"]=="horizontal","idle session adopts new layout");
    check(a.request("key","Space")["commit"]=="你","original list still selectable");
    check(b.request("poll")["preedit"]=="hao","compositions are independent");
    b.request("reset");
    a.request("reset");
    check(status()["sessions"]==0,"reset releases sessions");
    b.request("poll"); b.request("close");
    check(status()["sessions"]==0,"late poll and close cannot resurrect sessions");

    auto splitAndErase=[&] {
        auto list=a.type("nihao");
        a.request("key","Select",{{"index",row(list,"你")},{"candidate_generation",list["candidate_generation"]}});
        for (int n=0; n<3; ++n) list=a.request("key","Backspace");
        check(list["preedit"]=="你" && list["candidates"].empty(),"empty suffix retains the selected prefix");
    };
    splitAndErase();
    const auto undone=a.request("key","Backspace");
    a.request("reset");
    a.type("nihao");
    auto hidden=a.request("poll",{},{{"sensitive",true}});
    check(undone["preedit"]=="ni","undo split after deleting the entire suffix");
    check(hidden["preedit"]=="" && hidden["candidates"].empty(),"entering a sensitive field clears the previous composition");
    hidden=a.request("key","n",{{"sensitive",true}});
    check(hidden["eaten"]==false && hidden["preedit"]=="","sensitive keys bypass the engine");
    check(a.request("poll")["preedit"]=="","sensitive text cannot become a later composition");
    splitAndErase();
    check(a.request("key","Escape")["preedit"]=="","escape after deleting the entire suffix");
    splitAndErase();
    check(a.request("key","Space")["commit"]=="你","commit the selected prefix without a suffix");
    a.request("reset");

    answer=a.type("nihao");
    auto index=row(answer,"你");
    check(answer["candidates"][index]["continues"]==true,"libime provides a split");
    answer=a.request("key","Select",{{"candidate_generation",answer["candidate_generation"]},{"index",index}});
    check(answer["preedit"]=="你hao","split preserves suffix");
    a.request("key","Home");
    check(a.request("key","Backspace")["preedit"]=="nihao","undo split restores original input");
    a.request("key","End");
    auto next=settings; next["input_mode"]="shuangpin"; next["shuangpin_scheme"]="xiaohe";
    auto prepared=Engine::prepare(settings,next);
    // An input may complete while the next resources are being prepared.
    answer=a.request("poll");
    index=row(answer,"你好");
    check(a.request("key","Select",{{"candidate_generation",answer["candidate_generation"]},{"index",index}})["commit"]=="你好",
          "learn before resource swap");
    answer=b.type("nihao");
    const auto old=answer["candidate_generation"];
    engine.apply(*prepared,[&]{settings=next;});
    answer=b.request("key","Select",{{"candidate_generation",old},{"index",0}});
    check(answer["commit"]=="" && answer["candidate_generation"]!=old,"stale click cannot select after reload");
    b.request("reset");
    answer=b.type("nihc");
    index=row(answer,"你好");
    check(answer["candidates"][index]["user"]==true,"reload includes learning completed during preparation");
    a.request("reset");
    auto observed=a.type("nihc");
    check(observed["candidates"][row(observed,"你好")]["user"]==true,"shared user index");
    b.request("key","Highlight",{{"candidate_generation",answer["candidate_generation"]},{"index",index}});
    b.request("key","Delete");
    auto refreshed=a.request("poll");
    check(!refreshed["candidates"][row(refreshed,"你好")]["user"].get<bool>(),"deletion refreshes other lists");
    check(a.request("key","Space",{{"candidate_generation",observed["candidate_generation"]}})["commit"]=="",
          "stale list cannot relearn a deleted word");
    a.request("close");
    b.request("reset");
    answer=b.type("nihc");
    check(!answer["candidates"][row(answer,"你好")]["user"].get<bool>(),"deletion keeps the system entry");
    auto failed=settings; failed["dictionary_path"]=(temp/"missing.tsv").string();
    bool rejected=false;
    try { Engine::prepare(settings,failed); } catch (const std::exception&) { rejected=true; }
    check(rejected && status()["traditional_backend"]=="libime","invalid dictionary leaves current runtime intact");
    failed=settings; failed["model_enabled"]=true;
    auto rollback=Engine::prepare(settings,failed);
    rejected=false;
    try { engine.apply(*rollback,[]{throw std::runtime_error("disk full");}); }
    catch (const std::runtime_error&) { rejected=true; }
    check(rejected && b.request("poll")["candidate_generation"]==answer["candidate_generation"],"failed save keeps active list");
    b.request("close");
    apply({{"input_mode","pinyin"}});
    a.request("reset");
    answer=a.type("acmilan");
    row(answer,"AC米兰");
    a.request("close");
    check(status()["sessions"]==0,"close releases decoder");

    std::atomic<int> starts{0},cancelled{0},loads{0};
    settings["model_enabled"]=true;
    settings["model_directory"]="first";
    settings["prefer_unigram_single_syllable"]=false;
    Engine async(settings,[&](const Request& r) {
        Result result; result.ready=true;
        if (r.pinyin.empty()) { ++loads; return result; }
        if (r.settings.model=="first") {
            ++starts;
            for(int i=0;i<2000 && !r.cancelled->load();++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (r.cancelled->load()) ++cancelled;
            result.candidates={"旧模型"};
        } else result.candidates={"新模型"};
        return result;
    });
    Client pending{async,"reused"};
    auto waitStart=[&](int count) {
        for(int i=0;i<2000 && starts<count;++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(starts==count,"inference started");
    };
    pending.type("n"); waitStart(1);
    pending.request("close");
    pending.type("n"); waitStart(2);
    tsf::CandidateBuffer buffer;
    auto provisional=pending.request("poll");
    check(provisional.at("candidate_wait_ms")==80 && buffer.defer(provisional,100),
        "ready model defers provisional rows by default");
    check(buffer.defer(provisional,150) && !buffer.due(179) && buffer.due(180),
        "polling cannot restart timeout");
    auto latest=provisional;
    latest["candidate_generation"]=provisional.at("candidate_generation").get<uint64_t>()+1;
    latest["preedit"]="ni";
    check(buffer.defer(latest,170) && buffer.due(180) && buffer.release()["preedit"]=="ni",
        "continuous typing retains only latest rows within a bounded wait");
    check(!buffer.defer(latest,181) && !buffer.waiting(),"same fallback never waits twice");
    buffer.reset();
    check(buffer.defer(latest,200) && !buffer.due(201),"next composition has its own timeout");
    auto complete=latest;
    complete["pending"]=false;
    check(!buffer.defer(complete,205) && !buffer.waiting(),"model result replaces buffer immediately");
    buffer.defer(latest,300);
    buffer.reset();
    check(!buffer.due(1000),"closed session cannot republish stale rows");
    next=settings; next["wait_for_model"]=false;next["anchor_candidates"]=false;
    auto display=Engine::prepare(settings,next);
    async.apply(*display,[&]{settings=next;});
    auto immediate=pending.request("poll");
    check(!immediate.at("anchor_candidates").get<bool>() && !buffer.defer(immediate,1010),
        "display switches apply without restarting the model");
    next=settings; next["theme"]="dark"; next["wait_for_model"]=true; next["model_wait_timeout_ms"]=120;
    auto light=Engine::prepare(settings,next);
    async.apply(*light,[&]{settings=next;});
    check(loads==1 && cancelled==1 && pending.request("poll")["pending"]==true,"visual changes do not reload inference");
    check(pending.request("poll").at("candidate_wait_ms")==120,"configured timeout reaches TSF");
    next["model_directory"]="second";
    auto heavy=Engine::prepare(settings,next);
    async.apply(*heavy,[&]{settings=next;});
    answer=waitForModel(pending,pending.request("poll"));
    check(cancelled==2 && loads==2 && answer["candidates"][0]["text"]=="新模型","only new model can publish");
    pending.request("close");
}
static void dynamicTests(const std::filesystem::path& temp,const char* model) {
    const std::filesystem::path data=EUPHONY_TEST_DATA_DIR;
    const auto profile=temp/"dynamic";
    std::filesystem::create_directories(profile);
    json entries={{"zhe'jiang'da'xue\t浙江大学",7},{"ni'hao\t你好",3},{"a'c'mi'lan\tAC米兰",9}};
    // More than one encoding batch, including the entry deleted below.
    const std::pair<const char*,const char*> alphabet[]={{"ni","你"},{"hao","好"},{"ma","吗"},{"ta","他"}};
    for (int i=0;i<4096;++i) {
        std::string py,word;
        for (int j=0;j<6;++j) {
            const auto& part=alphabet[(i>>(2*j))&3];
            if (j) py+="'";
            py+=part.first;
            word+=part.second;
        }
        entries[py+"\t"+word]=1;
    }
    std::ofstream(profile/"learning.json")<<json{{"schema_version","1.0"},{"selections",entries}};
    json config{{"dictionary_path",(data/"libime.tsv").string()},{"language_model_path",(data/"zh_CN.lm").string()},
        {"user_directory",profile.string()},{"model_enabled",true},{"model_directory",model},{"pause_user_encoding",true}};
    {
        Engine engine(config);
        Client client{engine,"encoding"};
        auto apply=[&](json patch) {
            auto next=config; next.merge_patch(patch);
            auto change=Engine::prepare(config,next);
            engine.apply(*change,[&]{config=next;});
        };
        auto until=[&](auto condition) {
            for (int i=0;i<6000;++i) {
                auto status=engine.handle({{"op","status"}});
                if (condition(status.at("user_lexicon"))) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            throw std::runtime_error("encoding state timeout: "+lexiconStatus(engine).dump());
        };
        until([](const json& s){return s.value("pending",0)==4099;});
        apply({{"pause_user_encoding",false}});
        until([](const json& s){return s.value("running",false) && s["pending"]>0;});
        const auto list=client.type("nihao");
        client.request("key","Highlight",{{"index",row(list,"你好")},{"candidate_generation",list["candidate_generation"]}});
        client.request("key","Delete");
        client.request("reset");
        client.type("ni");
        check(client.request("key","Space")["commit"]=="你","add word during encoding");
        apply({{"model_directory",temp.string()}});
        until([&](const json& s){
            check(!s.at("running").get<bool>() && !s.at("ready").get<bool>() && !s.contains("encoding_id"),
                "an offline model must not expose the previous binding");
            return s["pending_keys"]==0 && engine.handle({{"op","status"}})["model_error"]!="";
        });
        apply({{"model_directory",model},{"user_word_mode","model"}});
        until([](const json& s){return s.value("ready",false) && s["pending"]==0;});
        check(lexiconStatus(engine)["unsupported"]>=1,"mixed text remains in storage without model codes");
        client.request("reset");
        const auto prediction=waitForModel(client,client.type("zjdx"));
        const auto& top=prediction["candidates"][0];
        check(top["model"]==true && top["user"]==false && top["commit"]=="浙江大学",
              "dynamic index alone changes real model prediction");
        client.request("reset");
        apply({{"user_word_mode","rules"}});
        const auto mixed=client.type("acmilan");
        check(mixed["candidates"][row(mixed,"AC米兰")]["user"]==true,"mixed user word remains available by rule");
    }
    const auto words=stored(profile);
    check(!words.contains("ni'hao\t你好") && words.at("ni\t你")==1 && words.at("zhe'jiang'da'xue\t浙江大学")==7,
        "encoding and model switch must preserve concurrent edits");
}
static void packageTests(const std::filesystem::path& temp) {
    const auto model = std::getenv("PHONO_TEST_MODEL_DIR");
    const auto base = std::getenv("PHONO_TEST_DICTIONARY_DIR");
    if (!model && !base && !std::getenv("PHONO_REQUIRE_TEST_MODEL")) return;
    check(model && *model && base && *base, "Both the release model and base dictionary are required");
    dynamicTests(temp,model);
    const std::filesystem::path data=EUPHONY_TEST_DATA_DIR;
    json config{{"dictionary_path",(data/"libime.tsv").string()}, {"language_model_path",(data/"zh_CN.lm").string()},
        {"learning",false},{"model_enabled",true},{"model_directory",model},{"input_mode","pinyin"},
        {"engine",{{"schema_version","1.0"},{"dictionaries",json::array()}}},
        {"context",{{"schema_version","1.0"},{"beam_size",3}}}};
    Engine engine(config);
    Client client{engine,"packages"};
    auto apply=[&](json patch, bool reload=false) {
        auto next=config;
        next.merge_patch(patch);
        auto change=Engine::prepare(config,next,reload);
        engine.apply(*change,[&]{config=next;});
    };
    auto status=[&]{return engine.handle({{"op","status"}});};
    auto predict=[&](std::string input) {
        auto reply=input.empty() ? client.request("poll") : client.type(input);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        while (reply.at("pending").get<bool>() && std::chrono::steady_clock::now()<deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            reply=client.request("poll");
        }
        check(!reply.at("pending").get<bool>(),"package inference deadline");
        std::vector<std::string> predictions;
        for (const auto& item : reply.at("candidates"))
            if (item.at("model").get<bool>()) predictions.push_back(item.at("commit").get<std::string>());
        return predictions;
    };
    const auto plain=predict("zjdx");
    check(!plain.empty() && plain.front()!="浙江大学","baseline without static retrieval");
    apply({{"engine",{{"dictionaries",{base}}}}});
    const auto recalled=predict("");
    check(!recalled.empty() && recalled.front()=="浙江大学","base dictionary changes abbreviation prediction");
    check(status()["model_ready"]==true,"package ready");
    std::string history;
    for (int i=0; i<12; ++i) history+="今天的天气很好。";
    auto contextPrediction=[&](const std::string& prefix) {
        auto result=waitForModel(client,client.request("poll","",{{"context_valid",true},{"surrounding",prefix}}));
        check(!result.at("candidates").empty() && result.at("candidates")[0].at("model")==true,
            "real inference after sliding or clearing history");
        return result.at("candidates")[0].at("commit");
    };
    contextPrediction(history);
    contextPrediction(history+"我");
    check(contextPrediction("")==recalled.front(),"empty history removes the previous document prefix");
    client.request("reset");
    check(predict("nihao").size()==3,"default beam size");
    apply({{"context",{{"beam_size",1}}},{"context_slots",1}});
    check(predict("")==std::vector<std::string>{"你好"},"beam and slot hot update");
    apply({{"engine",{{"dictionaries",{base,temp.string()}}}}});
    check(predict("").empty() && status()["model_ready"]==false && status()["model_error"]!="","reject invalid second package");
    row(client.request("poll"),"你好");
    client.request("reset");
    const auto offline=client.type("nihao");
    check(offline["pending"]==false,"failed package must not put traditional selections into model wait");
    row(offline,"你好");
    apply({{"engine",{{"dictionaries",{base}}}},{"model_directory",temp.string()}});
    check(predict("").empty() && status()["model_error"].get<std::string>().find("manifest.json")!=std::string::npos,
        "legacy model error identifies missing manifest");
    client.request("reset");
    apply({{"model_directory",model},{"input_mode","shuangpin"},{"shuangpin_scheme","xiaohe"}});
    check(predict("nihc")==std::vector<std::string>{"你好"},"exact syllables after package recovery");
    apply(json::object(),true);
    check(predict("")==std::vector<std::string>{"你好"},"reload unchanged paths");
    apply({{"model_enabled",false}});
    check(predict("").empty() && status()["model_ready"]==false,"disable releases active model");
    std::cout << "RVQ96 package inference and dictionary hot reload passed\n";
}
// Invoked by lexicon_storage.py with a fresh profile. SQLite fault injection
// and model metadata fixtures are installed only while the broker is closed.
static void storageTest(std::string mode) {
    const std::filesystem::path data=EUPHONY_TEST_DATA_DIR;
    const auto directory=std::getenv("EUPHONY_TEST_PROFILE");
    check(directory && *directory,"isolated test profile required");
    json config{{"dictionary_path",(data/"libime.tsv").string()}, {"language_model_path",(data/"zh_CN.lm").string()},
        {"user_directory",directory},{"model_enabled",false},{"input_mode","pinyin"}};
    if (mode=="--migrate") {
        config["model_directory"]=std::getenv("PHONO_TEST_MODEL_DIR");
        config["model_enabled"]=true;
        config["pause_user_encoding"]=true;
    }
    Engine engine(config);
    if (mode=="--broken") {
        check(!lexiconStatus(engine).at("available").get<bool>(),"invalid JSON must block migration");
        return;
    }
    if (mode=="--empty") {
        check(lexiconStatus(engine).at("words")==0,"empty database must not reimport deleted words");
        return;
    }
    Client client{engine,"storage"};
    auto apply=[&](json patch) {
        auto next=config; next.merge_patch(patch);
        auto change=Engine::prepare(config,next);
        engine.apply(*change,[&]{config=next;});
    };
    auto until=[&](auto condition) {
        for (int i=0;i<3000;++i) {
            const auto state=lexiconStatus(engine);
            if (condition(state)) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        throw std::runtime_error("user dictionary timeout: "+lexiconStatus(engine).dump());
    };
    if (mode=="--migrate") {
        until([](const json& s){return s.value("pending",0)>0 && s.value("encoding_id","")!="previous-model";});
        check(lexiconStatus(engine)["encoded"]==0,"incompatible codes must not be reused");
        apply({{"pause_user_encoding",false}});
        until([](const json& s){return s.value("ready",false) && s["pending"]==0;});
        check(lexiconStatus(engine)["encoded"]==2,"migrated words reencoded");
        apply({{"user_word_mode","rules"}});
        const auto rules=lexiconStatus(engine);
        check(rules.at("ready")==false && !rules.contains("encoding_id") && !rules.contains("encoded"),
            "rules mode must hide the previous model's encoding progress");
        until([&](const json&){return engine.handle({{"op","status"}})["model_ready"]==true;});
        apply({{"user_word_mode","hybrid"},{"pause_user_encoding",true}});
        until([](const json& s){return s.value("ready",false);});
        check(lexiconStatus(engine)["encoded"]==2,"compatible codes survive rebind");
        return;
    }
    auto select=[&](std::string key) {
        const auto result=client.type("nihao");
        const auto index=row(result,"你好");
        check(result["candidates"][index]["user"]==true,"user word expected");
        client.request("key","Highlight",{{"candidate_generation",result["candidate_generation"]},{"index",index}});
        client.request("key",key);
    };
    if (mode=="--seed") {
        const auto imported=lexiconStatus(engine);
        check(imported.at("words")==1 && imported.at("skipped")==2,"preserve valid rows and report invalid ones");
        return;
    }
    if (mode=="--confirmed" || mode=="--overwrite") select("Space");
    select("Delete");
    apply({{"input_mode","shuangpin"},{"shuangpin_scheme","xiaohe"}});
    if (mode=="--overwrite") return; // stop() must drain even the last deletion.
    until([](const json& s){return s["pending_keys"]==0;});
    check(lexiconStatus(engine)["write_failed"]==true,"write failure reported");
    client.request("reset");
    const auto restored=client.type("nihc");
    check(restored["candidates"][row(restored,"你好")]["user"]==true,"rollback restores active libime index");
}
int main(int argc,char** argv) {
#ifdef _WIN32
    const auto pid = GetCurrentProcessId();
#else
    const auto pid = getpid();
#endif
    auto temp = std::filesystem::temp_directory_path() / ("euphony-engine-test-"+std::to_string(pid));
    try {
        constexpr std::string_view tintKeys[]={"background_color","model_candidate_color","user_candidate_color",
            "model_user_candidate_color","english_candidate_color","model_english_candidate_color",
            "user_english_candidate_color","model_user_english_candidate_color"};
        static_assert(std::size(candidateColors)==std::size(tintKeys));
        for (unsigned mask=0;mask<std::size(tintKeys);++mask) {
            auto tint=candidateTint(mask&1,mask&2,mask&4);
            check(candidateColors[tint].key==tintKeys[mask],"independent combination palette");
        }
        if (argc==2) { storageTest(argv[1]); return 0; }
        std::filesystem::create_directories(temp);
        auto fixture = temp / "dictionary.tsv";
        { std::ofstream out(fixture); out << "你\tni\t-0.1\n尼\tni\t-1\n倪\tni\t-2\n好\thao\t0\n"
            "你好\tni'hao\t0\n中国\tzhong'guo\t0\n吗\tma\t0\n嘛\tma\t-1\n居\tju\t0\n举\tju\t-1\n"; }
        {
            auto path=temp/"segmentation.tsv";
            { std::ofstream out(path); out << "框\tkuang\t0\n哭\tku\t0\n啊\ta\t0\n你\tni\t0\n哥\tge\t0\n安\tan\t0\n西\txi\t0\n先\txian\t0\n"; }
            Dictionary dictionary(path);
            auto shortInput=dictionary.lookup("xian");
            check(std::any_of(shortInput.begin(),shortInput.end(),[](const auto& c){return c.pinyin=="xian";}),"short input keeps whole syllable");
            check(std::any_of(shortInput.begin(),shortInput.end(),[](const auto& c){return c.pinyin=="xi";}),"short input keeps alternate prefix");
            auto longInput=dictionary.lookup("kuangkuang");
            check(!longInput.empty() && longInput[0].pinyin=="kuang'kuang","long input prefers full syllables over ku a n g");
            for(const auto& c:longInput) check(c.pinyin=="kuang" || c.pinyin=="kuang'kuang","long input prunes incompatible syllable paths");
            auto explicitInput=dictionary.lookup("xi'anxi'an");
            check(!explicitInput.empty() && explicitInput[0].pinyin=="xi'an'xi'an","explicit separators override segmentation");
        }
        json config{{"dictionary_path",fixture.string()},{"model_enabled",false},{"input_mode","pinyin"},
            {"learning",true},{"user_directory",temp.string()},{"page_size",3},{"history_characters",32},
            {"engine",{{"schema_version","1.0"},{"tokenizer",{{"max_pinyin_chars",128}}}}},
            {"context",{{"schema_version","1.0"}}}};
        for (bool enabled : {true, false}) {
            auto settings=config;
            settings["model_enabled"]=true;
            settings["model_directory"]=temp.string();
            settings["learning"]=false;
            if (!enabled) settings["model_in_split_mode"]=false;
            Engine engine(settings,[](const Request& request) {
                Result result;
                result.ready=true;
                if (request.pinyin=="m" && request.history=="再你") result.candidates={"嘛"};
                return result;
            });
            Client client{engine,"split-model"};
            client.request("key","n",{{"context_valid",true},{"surrounding","再"}});
            client.request("key","i");
            auto answer=client.request("key","m");
            const auto& list=answer["candidates"];
            const auto part=std::find_if(list.begin(),list.end(),[](const auto& c){return c["text"]=="你";});
            check(part!=list.end(),"split model fixture provides a partial candidate");
            answer=client.request("key","Select",{{"index",part-list.begin()},{"candidate_generation",answer["candidate_generation"]}});
            check(answer["preedit"]=="你m" && answer["pending"]==enabled,"split mode follows the model setting");
            if (enabled) {
                for (int i=0;i<1000 && answer["pending"].get<bool>();++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    answer=client.request("poll");
                }
                check(answer["candidate_source"]=="phono" && answer["candidates"][0]["text"]=="嘛",
                    "split inference uses application history and the selected prefix");
                check(client.request("key","Space")["commit"]=="你嘛","split inference commits the prefix exactly once");
            }
        }
        {
            Engine engine(config);
            Client a{engine,"A"}, b{engine,"B"};
            auto answer=a.type("ni");
            check(answer["preedit"]=="ni", "pinyin composition");
            check(answer["candidates"][0]["text"]=="你", "exact syllable outranks longer completion");
            check(answer["cursor"]==2,"UTF-16 cursor");
            b.type("hao");
            check(a.request("poll")["preedit"]=="ni","sessions are isolated");
            const auto chosen=a.request("key","Space");
            check(chosen["commit"]=="你","dictionary space selection");
            check(a.request("poll")["commit"]=="","poll does not replay commit");
            check(engine.handle({{"version",1},{"session","A"},{"seq",a.seq},{"op","key"},{"key","Space"}})["commit"]=="","repeated seq never commits twice");
            check(b.request("key","Enter")["commit"]=="hao","Enter commits raw pinyin");
            a.type("nihao");
            check(a.request("key","CommitRaw")["commit"]=="nihao","mode switch commits raw input");
            a.type("nihao");
            answer=a.request("key","Left");
            check(answer["cursor"]==4,"cursor moves within raw pinyin");
            a.request("key","Home");
            a.request("key","Delete");
            check(a.request("poll")["preedit"]=="ihao","Delete edits at cursor");
            a.request("key","Escape");
            answer=a.type("nim");
            auto index=std::find_if(answer["candidates"].begin(),answer["candidates"].end(),[](const auto& c){ return c["text"]=="你"; })-answer["candidates"].begin();
            check(index<static_cast<decltype(index)>(answer["candidates"].size()),"partial dictionary proposal");
            answer=a.request("key","Select",{{"index",index},{"candidate_generation",answer["candidate_generation"]}});
            check(answer["preedit"]=="你m" && answer["commit"]=="","partial selection keeps composition");
            check(a.request("key","CommitRaw")["commit"]=="nim","raw commit restores partially selected source");
            answer=a.type("nim");
            answer=a.request("key","Select",{{"index",index},{"candidate_generation",answer["candidate_generation"]}});
            check(answer["cursor"]==2,"selected Chinese prefix uses UTF-16 cursor");
            answer=a.request("key","Home");
            answer=a.request("key","Backspace");
            check(answer["preedit"]=="nim","Backspace can undo partial selection");
            a.request("key","Escape");
            auto normalized=a.type("jv");
            check(normalized["candidates"][0]["text"]=="居","immediate dictionary matches core j/q/x/y v normalization");
            a.request("key","Escape");
            answer=a.type("ni");
            const auto stale=answer["candidate_generation"];
            a.request("key","a");
            check(a.request("key","Select",{{"index",0},{"candidate_generation",stale}})["commit"]=="","stale candidate clicks rejected");
            a.request("key","Escape");
            answer=a.type("ni");
            const auto listIdentity=answer["candidate_generation"];
            auto highlighted=a.request("key","Highlight",{{"index",1},{"candidate_generation",listIdentity}});
            check(highlighted["candidate_generation"]==listIdentity && highlighted["generation"]!=answer["generation"],"highlight preserves candidate identity");
            auto finalized=a.request("key","Select",{{"index",1},{"candidate_generation",listIdentity}});
            check(finalized["commit"]=="尼","UIless Highlight then Select can use one candidate identity");
            check(a.request("key",",")["commit"]=="，","Chinese punctuation");
            for (const auto& [key, expected] : std::vector<std::pair<std::string,std::string>>{
                {"\\","、"},{"/","、"},{"|","·"},{"$","¥"},{"^","……"},{"_","——"},{"{","『』"},{"}","』"}})
                check(a.request("key",key)["commit"]==expected,"Chinese punctuation mapping");
            auto pair=a.request("key","(");
            check(pair["commit"]=="（）" && pair["commit_cursor_back"]==1,"paired punctuation positions caret");
            check(a.request("key",".",{{"context_valid",true},{"surrounding","12"}})["eaten"]==false,"decimal keeps ASCII");
            check(a.request("key",",",{{"sensitive",true}})["eaten"]==false,"password punctuation passes through");
            a.type("ni");
            a.request("key","Space",{{"sensitive",true}});
        }
        check(std::filesystem::exists(temp/"user.sqlite3"),"learning file is written");
        check(stored(temp)["ni\t你"]==1,"sensitive or undone partial selection does not learn");
        {
            auto punctuationConfig=config; punctuationConfig["learning"]=false;
            punctuationConfig["user_directory"]=(temp/"punctuation").string();
            Engine punctuation(punctuationConfig); Client client{punctuation,"punctuation"};
            client.type("ni");
            check(client.request("key","\\")["commit"]=="你、","Backslash confirms composition and inserts enumeration comma");
        }
        {
            put(temp,"ni'hao'ma","你好吗");
            auto disabledConfig=config;disabledConfig["learning"]=false;
            {
                Engine disabled(disabledConfig);Client client{disabled,"learning-off"};
                auto phrase=client.type("nihaoma");
                check(phrase["candidates"][0]["text"]=="你好吗","learning off preserves existing user phrases");
                check(client.request("key","Space")["commit"]=="你好吗","existing learned phrase remains selectable");
            }
            check(stored(temp)["ni'hao'ma\t你好吗"]==1,"learning off does not record a new selection");
        }
        for (bool full : {false,true}) for (bool digits : {false,true}) for (bool symbols : {false,true}) for (bool chinese : {false,true}) {
            auto settings=config; settings["full_width"]=full; settings["full_width_digits"]=digits;
            settings["full_width_symbols"]=symbols; settings["chinese_punctuation"]=chinese; settings["learning"]=false;
            Engine engine(settings); Client client{engine,"width-options"};
            auto number=client.request("key","2");
            check(number["eaten"]==(full && digits),"digit conversion follows full-width preference");
            if(full && digits) check(number["commit"]=="２","enabled digits use full-width form");
            if (chinese) check(client.request("key","$")["commit"]==(full && symbols ? "￥" : "¥"),"Currency width follows functional-symbol preference");
            for(const auto& [key,wide] : std::vector<std::pair<std::string,std::string>>{
                {"~","～"},{"@","＠"},{"#","＃"},{"%","％"},{"&","＆"},{"*","＊"},{"-","－"},{"=","＝"},{"+","＋"},{"|","｜"},{"/","／"}}) {
                auto result=client.request("key",key);
                if(full && symbols) check(result["commit"]==wide,"enabled functional symbols use full-width form");
                else if(chinese && (key=="|" || key=="/")) check(result["commit"]==(key=="|"?"·":"、"),"disabled symbols preserve half-width Chinese mapping");
                else check(result["eaten"]==false,"disabled symbols pass through as ASCII");
            }
        }
        {
            auto widthConfig=config; widthConfig["full_width"]=true; widthConfig["full_width_digits"]=true; widthConfig["chinese_punctuation"]=false;
            Engine fullWidth(widthConfig); Client client{fullWidth,"width"};
            check(client.request("key","1")["commit"]=="１","full-width digits");
            check(client.request("key","A",{{"shift",true}})["commit"]=="Ａ","full-width uppercase");
            check(client.request("key","Space")["commit"]=="　","idle full-width space");
            check(client.request("key",",")["commit"]=="，","full-width ASCII punctuation");
            check(client.request("key","n")["preedit"]=="n","full-width mode still accepts pinyin");
        }
        Dictionary real(std::filesystem::path(EUPHONY_TEST_DATA_DIR)/"libime.tsv");
        check(real.size()>250000,"substantive libime dictionary is shipped");
        check(!real.lookup("nihao").empty(),"real dictionary nihao");
        check(real.modelReading({"hao","m"},"好吗") == "hao'ma", "model learning expands abbreviated syllables");
        {
            auto arpa=temp/"ranking.arpa";
            {std::ofstream out(arpa);out << "\\data\\\nngram 1=12\nngram 2=7\n\n\\1-grams:\n"
                "-8\t<unk>\t0\n-1\t<s>\t0\n-1\t</s>\t0\n"
                "-0.1\t你\t0\n-3\t尼\t0\n-4\t倪\t0\n-0.2\t好\t0\n"
                "-0.3\t吗\t0\n-2\t嘛\t0\n-2.3\t你好\t0\n-6\t倪好\t0\n-2\t居\t0\n"
                "\n\\2-grams:\n-0.1\t<s> 你\n-3\t<s> 尼\n-0.01\t你 好\n-3\t尼 好\n"
                "-0.01\t好 尼\n-4\t好 你\n-0.01\t好 吗\n\n\\end\\\n";}
            auto model=std::make_shared<LanguageModel>(arpa);
            check(model->order()==2 && model->known("你"),"KenLM ARPA vocabulary loads");
            check(model->unigram("你")>model->unigram("尼"),"KenLM null state provides real unigram order");
            auto contextual=model->contextState("好");LanguageModel::State next;
            check(model->score(contextual,"尼",next)>model->score(contextual,"你",next),"KenLM uses preceding word bigrams");
            auto segmentedFile=temp/"segmentation.tsv";
            {std::ofstream out(segmentedFile);out<<"你\tni\t0\n尼\tni\t0\n好\thao\t0\n倪好\tni'hao\t0\n";}
            Dictionary segmented(segmentedFile);segmented.setLanguageModel(model);
            check(segmented.lookup("nihao")[0].text=="你好","KenLM can prefer a split path over an existing low-probability whole word");
            check(segmented.lookup("ni",64,"好")[0].text=="尼","dictionary ranking uses real surrounding context");
            auto truncateFile=temp/"truncation.tsv";
            {std::ofstream out(truncateFile);for(int i=0;i<70;++i)out<<"罕"<<i<<"\tni\t0\n";out<<"你\tni\t-0.1\n";}
            Dictionary truncated(truncateFile);truncated.setLanguageModel(model);
            check(truncated.lookup("ni")[0].text=="你","LM ranks before the candidate limit is applied");
            auto routeConfig=config;
            routeConfig["language_model_path"]=arpa.string();routeConfig["model_enabled"]=true;
            routeConfig["model_directory"]=temp.string();
            routeConfig["user_directory"]="";
            // Routing tests need a working model independently of the package fixtures.
            const auto readyModel=[](const Request& request) {
                Result result;
                result.ready=true;
                if (!request.pinyin.empty()) result.candidates={"模型"};
                return result;
            };
            Engine routed(routeConfig,readyModel);Client routing{routed,"routing"};
            auto status=routed.handle({{"op","status"}});
            check(status["language_model_ready"]==true && status["language_model_error"]=="","LM readiness is exposed to settings");
            auto single=routing.type("ni");
            check(single["candidate_source"]=="unigram" && !single["pending"].get<bool>() && single["candidates"][0]["text"]=="你", "default single complete syllable avoids deep inference");
            for(const auto& candidate:single["candidates"])
                check(!candidate["model"].get<bool>() && utf8Tail(candidate["text"].get<std::string>(),1)==candidate["text"].get<std::string>(),"unigram route contains single-character dictionary words only");
            auto withContext=routing.request("poll",{},{{"context_valid",true},{"surrounding","好"}});
            check(withContext["candidate_source"]=="dictionary" && withContext["pending"]==true,"new surrounding context restores deep inference");

            Client continuation{routed,"continuation"};
            continuation.type("hao");
            check(continuation.request("key","Space",{{"context_valid",true},{"surrounding","前文"}})["commit"]=="好",
                "commit after existing application text");
            const json emptyPrefix{{"context_valid",true},{"surrounding",""}};
            continuation.request("key","n",emptyPrefix);
            const auto firstContinuation=continuation.request("key","i",emptyPrefix);
            check(firstContinuation["candidates"][0]["text"]=="尼" && firstContinuation["candidate_source"]!="unigram",
                "first continuation uses the commit even when the host temporarily returns an empty prefix");
            continuation.request("poll",{},{{"context_valid",true},{"surrounding","前文好"}});
            const auto clearedPrefix=continuation.request("poll",{},emptyPrefix);
            check(clearedPrefix["candidate_source"]=="unigram" && clearedPrefix["candidates"][0]["text"]=="你",
                "an empty application prefix is authoritative after the host acknowledges the commit");

            for (const std::string prefix : {" ", "\r\n", "\u200b"}) {
                Client placeholder{routed,"placeholder"};
                placeholder.type("hao");
                check(placeholder.request("key","Space")["commit"]=="好","commit before a placeholder snapshot");
                const json snapshot{{"context_valid",true},{"surrounding",prefix}};
                placeholder.request("key","n",snapshot);
                const auto first=placeholder.request("key","i",snapshot);
                check(first["candidates"][0]["text"]=="尼",
                    "a placeholder-only prefix cannot erase the first unacknowledged commit");
                placeholder.request("close");
            }

            routing.request("reset");
            auto incomplete=routing.type("n");
            check(incomplete["candidate_source"]!="unigram" && incomplete["pending"]==true,"initial abbreviation is not a complete syllable");
            routing.request("reset");
            auto multiple=routing.type("nihao");
            check(multiple["candidate_source"]!="unigram" && multiple["pending"]==true,"multiple syllables retain deep inference");
            routeConfig["prefer_unigram_single_syllable"]=false;
            Engine disabled(routeConfig,readyModel);Client toggle{disabled,"toggle"};
            auto bypassed=toggle.type("ni");
            check(bypassed["candidate_source"]!="unigram" && bypassed["pending"]==true,"single-syllable switch restores deep inference");
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            auto frozen=toggle.request("key","Highlight",{{"index",0},{"candidate_generation",bypassed["candidate_generation"]}});
            check(frozen["candidate_generation"]==bypassed["candidate_generation"] && !frozen["pending"].get<bool>() && frozen["error"]=="",
                "a displayed-list interaction freezes queued completion before it can replace the list");
            auto stillFrozen=toggle.request("poll");
            check(stillFrozen["candidate_generation"]==frozen["candidate_generation"] && stillFrozen["error"]=="","cancelled completion never changes a frozen displayed list");
            routeConfig["prefer_unigram_single_syllable"]=true;routeConfig["input_mode"]="shuangpin";
            Engine shuangpin(routeConfig,readyModel);Client pairs{shuangpin,"pair-route"};
            check(pairs.type("ni")["candidate_source"]=="unigram","one complete shuangpin pair uses unigram ranking");
            pairs.request("reset");
            check(pairs.type("nihc")["pending"]==true,"two shuangpin syllables retain deep inference");
            routeConfig["language_model_path"]=(temp/"missing.lm").string();
            Engine missing(routeConfig,readyModel);Client fallback{missing,"missing-lm"};
            check(missing.handle({{"op","status"}})["language_model_ready"]==false,"missing LM is reported");
            check(fallback.type("ni")["pending"]==true,"missing LM preserves the normal deep-model path");
        }
        {
            const auto modelPath=std::filesystem::path(EUPHONY_TEST_DATA_DIR)/"zh_CN.lm";
            auto official=std::make_shared<LanguageModel>(modelPath);
            check(official->order()>=2,"official libime model contains n-gram statistics");
            check(official->unigram("你")>official->unigram("㘈"),"official LM ranks common ni above a rare character");
            real.setLanguageModel(official);
            auto common=real.lookup("ni",64,{},true);
            check(!common.empty() && common[0].text=="你","actual libime data ranks ni by frequency");
            check(real.lookup("nihao")[0].text=="你好","actual libime n-grams rank phrase segmentation");
            auto unicodeFile=temp/std::filesystem::u8path("语言模型.lm");
            // CI can place the checkout and system temporary directory on different volumes.
            check(std::filesystem::copy_file(modelPath,unicodeFile),"Unicode language-model filename fixture is created");
            {LanguageModel unicode(unicodeFile);check(unicode.known("你"),"KenLM loads a real Chinese filename through its native path adapter");}
        }
        {
            auto memoryConfig=config;
            const auto directory=temp/"memory";
            memoryConfig["user_directory"]=directory.string();
            memoryConfig["user_candidate_color"]="#CC2233";
            {
                Engine engine(memoryConfig); Client client{engine,"memory"};
                auto answer=client.type("nihaoma");
                for (const auto* text : {"倪","好","嘛"}) {
                    const auto& list=answer["candidates"];
                    auto found=std::find_if(list.begin(),list.end(),[&](const auto& c){return c["text"]==text;});
                    check(found!=list.end(),"manual phrase component exists");
                    answer=client.request("key","Select",{{"index",found-list.begin()},{"candidate_generation",answer["candidate_generation"]}});
                }
                check(answer["commit"]=="倪好嘛","whole manually composed phrase commits");
                answer=client.type("nihaoma");
                check(answer["candidates"][0]["text"]=="倪好嘛" && answer["candidates"][0]["user"]==true,"remembered phrase leads immediately");
                check(answer["user_candidate_color"]=="#CC2233","configured memory color reaches frontend");
                client.request("key","Space");
            }
            Dictionary restored(fixture);restore(restored,directory);
            check(restored.frequency("ni'hao'ma","倪好嘛")==2,"whole phrase count persists");
            memoryConfig["user_weight"]=140;
            memoryConfig["model_enabled"]=true;memoryConfig["model_directory"]=temp.string();
            {
                Engine engine(memoryConfig,[](const Request&) {Result result;result.ready=true;result.candidates={"你好嘛"};return result;});
                Client client{engine,"memory-model"};auto answer=client.type("nihaoma");
                const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
                while(answer["pending"]==true && std::chrono::steady_clock::now()<deadline) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));answer=client.request("poll");
                }
                check(answer["pending"]==false,"memory model fixture completes");
                check(answer["candidates"][0]["user"]==true && answer["candidates"][0]["model"]==false,"memory leads distinct model result");
                answer=client.request("key","Delete",{{"candidate_generation",answer["candidate_generation"]}});
                check(answer["preedit"]=="nihaoma" && answer["commit"]=="","forget preserves input");
                for(const auto& c:answer["candidates"])check(c["user"]==false,"forget immediately removes memory priority");
            }
            Dictionary forgotten(fixture);restore(forgotten,directory);
            check(forgotten.frequency("ni'hao'ma","倪好嘛")==0,"forgotten phrase stays forgotten after restart");
            auto pairConfig=memoryConfig;pairConfig["model_enabled"]=false;pairConfig["input_mode"]="shuangpin";pairConfig["shuangpin_scheme"]="xiaohe";
            check(!stored(directory).contains("ni'hao'ma\t倪好嘛"),"empty database remains authoritative");
            put(directory,"ni'hao'ma","倪好嘛");
            {
            Engine pairs(pairConfig);Client pair{pairs,"memory-pairs"};auto answer=pair.type("nihcma");
            check(answer["candidates"][0]["text"]=="倪好嘛" && answer["candidates"][0]["user"]==true,"shuangpin reuses canonical phrase");
            pair.request("key","Delete");
            }
            Dictionary deletedAgain(fixture);restore(deletedAgain,directory);
            check(deletedAgain.frequency("ni'hao'ma","倪好嘛")==0,"shuangpin deletion persists");
        }
        {
            // Same surface and initials, different readings. The model has
            // no reading of its own for a direct commit.
            const auto dir=temp/"ambiguous-delete";
            const auto path=temp/"ambiguous.tsv";
            { std::ofstream out(path); out<<"你\tni\t0\n好\thao\t0\n海\thai\t0\n"; }
            Dictionary entries(path);
            entries.learn("ni'hao","你好");
            entries.learn("ni'hao","你好");
            entries.learn("ni'hai","你好");
            seedLegacy(dir,entries);
            auto settings=config;
            settings["dictionary_path"]=path.string();
            settings["user_directory"]=dir.string();
            settings["model_enabled"]=true;
            settings["model_directory"]=temp.string();
            {
                Engine engine(settings,[](const Request&){
                    Result result;result.ready=true;result.candidates={"你好"};return result;
                });
                Client c{engine,"ambiguous"};
                auto answer=waitForModel(c,c.type("nh"));
                auto first=answer["candidates"].at(0);
                check(first["user"]==true && first["model"]==true,"merged abbreviated user hit");
                auto after=waitForModel(c,c.request("key","Delete",{{"candidate_generation",answer["candidate_generation"]}}));
                check(after["candidates"].at(0)["user"]==true,"other matching reading remains selectable");
            }
            const auto remaining=stored(dir);
            check(remaining.size()==1 && remaining.at("ni'hai\t你好")==1,"Delete targets only the highest-frequency reading");
        }
        for (bool early : {false, true}) {
            auto settings = config;
            const auto directory = temp / (early ? "split-model-early" : "split-model-learn");
            settings["user_directory"] = directory.string();
            settings["model_enabled"] = true;
            settings["model_directory"] = temp.string();
            {
            Engine engine(settings, [early](const Request& request) {
                Result result;
                result.ready = true;
                if (early && request.pinyin == "nihaoma") {
                    while (!request.cancelled->load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                if (request.pinyin == "haoma") {
                    result.candidates = {"豪马"};
                    result.segments = {"hao", "ma"};
                }
                return result;
            });
            Client client{engine, "split-model-memory"};
            auto answer = client.type("nihaoma");
            auto waitForModel = [&] {
                for (int i = 0; i < 1000 && answer["pending"] == true; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    answer = client.request("poll");
                }
                check(answer["pending"] == false, "split learning inference completes");
            };
            if (!early) waitForModel();
            const auto& list = answer["candidates"];
            auto prefix = std::find_if(list.begin(), list.end(), [](const auto& item) { return item["text"] == "倪"; });
            check(prefix != list.end() && answer["pending"] == early, "prefix has expected learning eligibility");
            answer = client.request("key","Select",{{"index",prefix-list.begin()},{"candidate_generation",answer["candidate_generation"]}});
            waitForModel();
            check(answer["candidates"][0]["model"] == true, "split suffix comes from the model");
            check(client.request("key","Space")["commit"] == "倪豪马", "split model result commits once");
            if (!early) {
                answer = client.type("nihaoma");
                check(answer["candidates"][0]["user"] == true && answer["candidates"][0]["text"] == "倪豪马",
                    "model-assisted phrase is recalled as a user word");
            }
            }
            Dictionary restored(fixture);
            restore(restored,directory);
            check(restored.frequency("ni'hao'ma","倪豪马") == (early ? 0u : 1u), "model suffix respects all earlier selections");
            check(restored.frequency("hao'ma","豪马") == 0,"model suffix is not learned separately");
        }
        for(const auto& interaction:std::vector<std::string>{"Select","Space","Highlight"}) {
            auto raceConfig=config;raceConfig["model_enabled"]=true;
            raceConfig["model_directory"]=temp.string();
            const auto directory=temp/("shown-list-"+interaction);
            raceConfig["user_directory"]=directory.string();
            std::atomic_bool release=false;
            Engine engine(raceConfig,[&](const Request& request) {
                Result result;result.ready=true;
                if(request.pinyin!="ni")return result;
                while(!release.load() && !request.cancelled->load())std::this_thread::sleep_for(std::chrono::milliseconds(1));
                result.candidates={"倪"};return result;
            });
            Client client{engine,"shown-list"};
            auto shown=client.type("ni");
            const auto displayedToken=shown["candidate_generation"];
            check(shown["candidates"][0]["text"]=="你","race fixture begins with a displayed dictionary list");
            release.store(true);
            json updated;
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
            do {
                updated=client.request("poll");
                if(updated["candidate_source"]=="phono")break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            } while(std::chrono::steady_clock::now()<deadline);
            check(updated["candidate_source"]=="phono" && updated["candidates"][0]["text"]=="倪" &&
                updated["candidate_generation"]!=displayedToken,"a model poll changes the broker list before the displayed list changes");
            const auto newerToken=updated["candidate_generation"];
            auto selected=client.request("key",interaction,{{"index",1},{"candidate_generation",displayedToken}});
            if(interaction=="Highlight") {
                check(selected["candidate_generation"]==displayedToken && selected["selection"]==1,"previous displayed list remains stable after UIless highlight");
                selected=client.request("key","Select",{{"index",1},{"candidate_generation",displayedToken}});
            }
            check(selected["commit"]==(interaction=="Space"?"你":"尼"),"an old displayed token selects its original candidate after a same-input model poll");
            check(lexiconStatus(engine)["words"]==0,
                "choosing a displayed list from before inference completes does not learn");
            auto next=client.type("ni");
            check(next["candidate_generation"].get<uint64_t>()>newerToken.get<uint64_t>(),"restoring a displayed token never reuses future candidate token IDs");
            const auto oldInputToken=next["candidate_generation"];
            client.request("key","a");
            check(client.request("key","Select",{{"index",0},{"candidate_generation",oldInputToken}})["commit"]=="","old tokens are rejected after the input changes");
        }
        {
            auto settings=config;
            const auto directory=temp/"early-selection";
            settings["user_directory"]=directory.string();
            settings["model_enabled"]=true;
            settings["model_directory"]=temp.string();
            std::atomic_bool complete=false;
            Engine engine(settings,[&](const Request& request) {
                while (!complete.load() && !request.cancelled->load())
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                Result result;
                result.ready=true;
                return result;
            });
            Client client{engine,"early-selection"};
            auto answer=client.type("nim");
            check(answer["pending"]==true,"early split fixture has pending inference");
            const auto& list=answer["candidates"];
            const auto part=std::find_if(list.begin(),list.end(),[](const auto& c){return c["text"]=="你";});
            check(part!=list.end(),"early split fixture provides a partial candidate");
            answer=client.request("key","Select",{{"index",part-list.begin()},{"candidate_generation",answer["candidate_generation"]}});
            check(answer["preedit"]=="你m","early selection still enters split mode");
            complete.store(true);
            for (int i=0;i<1000 && answer["pending"].get<bool>();++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                answer=client.request("poll");
            }
            check(answer["pending"]==false,"split fixture finishes inference");
            const auto sentence=client.request("key","Space")["commit"].get<std::string>();
            check(sentence.starts_with("你") && sentence.size()>std::string_view("你").size(),"early split still commits the full sentence");
            {
                check(lexiconStatus(engine)["words"]==0,
                    "a sentence with an early selected segment is not learned after later inference completes");
            }
            const auto shown=client.type("hao");
            auto finished=waitForModel(client,shown);
            check(shown["pending"]==true && shown["candidates"]==finished["candidates"],
                "empty inference keeps the displayed rows");
            auto early=client.request("key","Space",{{"candidate_generation",shown["candidate_generation"]}});
            check(early["commit"]=="好" && lexiconStatus(engine)["words"]==0,
                "a pending list remains ineligible for learning after an empty model result");
            answer=client.type("hao");
            for (int i=0;i<1000 && answer["pending"].get<bool>();++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                answer=client.request("poll");
            }
            check(answer["pending"]==false && client.request("key","Space",{{"candidate_generation",answer["candidate_generation"]}})["commit"]=="好",
                "a completed dictionary list still commits normally");
            check(lexiconStatus(engine)["words"]==1,"dictionary selections after inference finishes still learn");
            auto current=waitForModel(client,client.type("hao"));
            check(current["candidates"][0]["user"]==true,"pending keyboard fixture");
            auto untouched=client.request("key","Delete",{{"unseen_candidates",true}});
            check(lexiconStatus(engine)["words"]==1 && untouched["preedit"]=="hao","cannot delete an unseen match");
            client.request("reset");
            waitForModel(client,client.type("ni"));
            check(client.request("key","1",{{"unseen_candidates",true}})["commit"]=="你" &&
                lexiconStatus(engine)["words"]==1,"fast keyboard selection commits without learning an unseen row");
        }
        {
            Dictionary combined(fixture);
            auto proposals=combined.lookup("nihaoma");
            check(!proposals.empty() && proposals[0].text=="你好吗","dictionary combination keeps best beam first");
            std::unordered_set<std::string> texts;
            for(const auto& proposal:proposals)
                check(texts.insert(proposal.text+"\t"+std::to_string(proposal.consumed)).second,"dictionary combinations are deduplicated");
            auto completionFile=temp/"completion.tsv";
            {std::ofstream out(completionFile);out<<"你好\tni'hao\t0\n你好吗\tni'hao'ma\t10\n";}
            Dictionary completion(completionFile);
            auto incomplete=completion.lookup("niha");
            check(!incomplete.empty() && incomplete[0].text=="你好","completion extends only the last entered syllable");
            for(const auto& proposal:incomplete)check(proposal.text!="你好吗","completion does not invent another syllable");
        }
        {
            auto path = temp / "short-combinations.tsv";
            { std::ofstream out(path); out << "乱码\tluan'ma\t0\n乱\tluan\t0\n吗\tma\t0\n马\tma\t0\n麻\tma\t0\n"
                "你\tni\t0\n好\thao\t0\n号\thao\t0\n毫\thao\t0\n倪\tni\t0\n"; }
            auto arpa = temp / "short-combinations.arpa";
            { std::ofstream out(arpa); out << "\\data\\\nngram 1=12\nngram 2=3\n\n\\1-grams:\n"
                "-8\t<unk>\t0\n-1\t<s>\t0\n-1\t</s>\t0\n-3\t乱码\t0\n-2\t乱\t0\n-2\t吗\t0\n"
                "-1\t马\t0\n-1.5\t麻\t0\n-1\t你\t0\n-1\t好\t0\n-1.5\t号\t0\n-2\t毫\t0\n"
                "\n\\2-grams:\n-1\t乱 吗\n-4\t乱 马\n-1\t你 好\n\n\\end\\\n"; }
            Dictionary dictionary(path);
            dictionary.setLanguageModel(std::make_shared<LanguageModel>(arpa));
            const auto has = [](const auto& candidates, std::string_view text, bool complete) {
                return std::any_of(candidates.begin(), candidates.end(), [&](const auto& candidate) {
                    return candidate.text == text && candidate.complete == complete;
                });
            };
            const auto withWord = dictionary.lookup("luan'ma");
            check(has(withWord,"乱码",true) && has(withWord,"乱吗",true), "short fallback keeps exact words and supported combinations");
            check(!has(withWord,"乱麻",true) && !has(withWord,"乱马",true), "short fallback filters unigram-only and low-scoring combinations");
            const auto withoutWord = dictionary.lookup("ni'hao");
            check(std::count_if(withoutWord.begin(),withoutWord.end(),[](const auto& candidate) { return candidate.complete; }) == 2,
                "short fallback keeps only two combinations without an exact word");
            check(has(withoutWord,"你好",true) && has(withoutWord,"你",false) && !has(withoutWord,"倪好",true),
                "short fallback keeps a split option alongside combinations of known characters");
        }
        for (const auto& mode : {"pinyin", "shuangpin"}) for (bool enabled : {false,true}) for (bool first : {false,true}) {
            const auto directory=temp/(std::string("user-options-")+mode+(enabled?"-on":"-off")+(first?"-first":"-after"));
            Dictionary personal(fixture);personal.learn("ni'hao'ma","倪好嘛");seedLegacy(directory,personal);
            auto settings=config;settings["user_directory"]=directory.string();settings["input_mode"]=mode;
            settings["user_words_enabled"]=enabled;settings["user_weight"]=first?140:40;settings["learning"]=false;
            settings["model_enabled"]=true;settings["model_directory"]=temp.string();
            {
                Engine engine(settings,[](const Request&) {Result result;result.ready=true;result.candidates={"模型整句"};return result;});
                Client client{engine,"user-options"};auto answer=client.type(std::string(mode)=="pinyin" ? "nihaoma" : "nihcma");
                const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
                while(answer["pending"]==true && std::chrono::steady_clock::now()<deadline) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));answer=client.request("poll");
                }
                check(answer["pending"]==false,"user option fixture completes");
                check(answer["candidates"][0]["text"]==((enabled && first)?"倪好嘛":"模型整句"),"user word enable and placement settings control model ordering");
                if (enabled) {
                    const auto& list=answer["candidates"];
                    auto found=std::find_if(list.begin(),list.end(),[](const auto& c){return c["user"]==true;});
                    check(found!=list.end(),"user word remains available after model results");
                    answer=client.request("key","Highlight",{{"index",found-list.begin()},{"candidate_generation",answer["candidate_generation"]}});
                    answer=client.request("key","Delete",{{"candidate_generation",answer["candidate_generation"]}});
                    check(answer["commit"]=="" && answer["pending"]==true,"deleting a user word regenerates candidates without committing");
                    for (const auto& c:answer["candidates"])check(c["user"]==false,"deleted word no longer carries user identity");
                } else for (const auto& c:answer["candidates"])check(c["user"]==false,"disabled memories do not mark native candidates as user words");
            }
            Dictionary restored(fixture);restore(restored,directory);
            check(restored.frequency("ni'hao'ma","倪好嘛")==uint32_t(enabled?0:1),"disabling user words retains memory and explicit deletion persists with learning off");
            if (!enabled) check(restored.lookup("nihaoma")[0].text=="倪好嘛","retained memories work when enabled again");
        }
        for (const auto& mode : {"pinyin", "shuangpin"}) for (bool exactOnly : {false,true}) {
            const auto directory=temp/(std::string("exact-memory-")+mode+(exactOnly?"-on":"-off"));
            Dictionary personal(fixture);personal.learn("ni'hao","倪好");seedLegacy(directory,personal);
            auto settings=config;settings["user_directory"]=directory.string();settings["input_mode"]=mode;
            settings["user_words_exact_only"]=exactOnly;settings["user_weight"]=140;
            settings["model_enabled"]=true;settings["model_directory"]=temp.string();
            Engine engine(settings,[](const Request&) {Result result;result.ready=true;result.candidates={"模型整句"};return result;});
            Client client{engine,"exact-memory"};
            for (int kind : {0,1,2}) {
                const bool pairs=std::string(mode)=="shuangpin";
                const auto input=kind==0 ? (pairs?"nihc":"nihao") : kind==1 ? (pairs?"nihcma":"nihaoma") : (pairs?"nih":"niha");
                auto answer=client.type(input);
                const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
                while(answer["pending"]==true && std::chrono::steady_clock::now()<deadline) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));answer=client.request("poll");
                }
                check(answer["pending"]==false,"exact-match fixture completes");
                check(answer["candidates"][0]["text"]==((!exactOnly || kind==0)?"倪好":"模型整句"),"exact-match setting orders whole, prefix and unfinished user words");
                client.request("reset");
            }
        }
        for (const auto& mode : {"pinyin", "shuangpin"}) {
            const auto directory=temp/(std::string("single-memory-")+mode);
            Dictionary personal(fixture);personal.learn("ni","倪");seedLegacy(directory,personal);
            auto settings=config;settings["user_directory"]=directory.string();settings["input_mode"]=mode;
            settings["user_words_exact_only"]=false;
            settings["model_enabled"]=true;settings["model_directory"]=temp.string();
            Engine engine(settings,[](const Request&) {Result result;result.ready=true;result.candidates={"模型整句"};return result;});
            Client client{engine,"single-memory"};auto answer=client.type(std::string(mode)=="pinyin" ? "nihaoma" : "nihcma");
            check(answer["candidates"][0]["text"]!="倪","single memory does not lead before inference");
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
            while(answer["pending"]==true && std::chrono::steady_clock::now()<deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));answer=client.request("poll");
            }
            check(answer["candidates"][0]["text"]=="模型整句","single memory stays behind model for longer input");
        }
        {
            Dictionary personal(fixture);
            personal.learn("ni","倪");
            check(personal.lookup("ni")[0].text=="倪","single-character memory leads for single-syllable input");
            check(personal.lookup("nihaoma")[0].text!="倪","single-character memory does not lead for longer input");
            personal.learn("ni'hao'ma","你好吗");
            check(personal.lookup("nihaoma")[0].text=="你好吗","new explicit dictionary phrase is reusable");
            auto profile=temp/"personal";
            seedLegacy(profile,personal);
            Dictionary restored(fixture);restore(restored,profile);
            check(restored.lookup("nihaoma")[0].text=="你好吗","learned phrases survive migration");
        }
        for (const auto& example : std::vector<std::pair<std::string,std::string>>{
            {"ziranma","nihkma"},{"ms","nihkma"},{"ziguang","nihqma"},{"abc","nihkma"},
            {"zhongwenzhixing","nihdma"},{"pinyinjiajia","nihdma"},{"xiaohe","nihcma"}}) {
            ShuangpinProfile profile(example.first,real.syllables());
            auto converted=profile.convert(example.second);
            check(converted.tokens.size()==3 && converted.tokens[0].alternatives[0]=="ni" &&
                converted.tokens[1].alternatives[0]=="hao" && converted.tokens[2].alternatives[0]=="ma","seven shuangpin profiles");
            check(profile.convert("u'i'v").tokens.empty(),"lone u/i/v remain invalid");
            check(profile.convert("lo").tokens[0].alternatives==std::vector<std::string>{"lo","luo"},"shuangpin ambiguity preserved");
        }
        {
            auto path = temp / "shuangpin-boundaries.tsv";
            { std::ofstream out(path); out << "语\tyu\t0\n予以\tyu'yi\t0\n语音\tyu'yin\t-1\n"
                "你\tni\t0\n你好\tni'hao\t0\n咯\tlo\t0\n罗\tluo\t0\n"; }
            auto settings = config;
            settings["dictionary_path"] = path.string();
            settings["input_mode"] = "shuangpin";
            settings["shuangpin_scheme"] = "xiaohe";
            settings["learning"] = false;
            settings["user_words_enabled"] = false;
            settings["user_directory"] = "";
            Engine engine(settings);
            Client yin{engine,"shuangpin-yin"}, yi{engine,"shuangpin-yi"},
                incomplete{engine,"shuangpin-incomplete"}, ambiguous{engine,"shuangpin-ambiguous"};
            const auto has = [](const json& reply, std::string_view word, bool continues = false) {
                return std::any_of(reply["candidates"].begin(), reply["candidates"].end(), [&](const json& candidate) {
                    return candidate["text"].get_ref<const std::string&>() == word && candidate["continues"] == continues;
                });
            };
            const auto exact = yin.type("yuyb");
            check(exact["candidates"][0]["text"] == "语音", "a shorter reading cannot consume a complete shuangpin pair");
            check(!has(exact,"予以") && !has(exact,"予以",true), "shuangpin rejects readings ending inside a pair");
            check(has(exact,"语",true), "shuangpin keeps prefix candidates at pair boundaries");
            const auto other = yi.type("yuyi");
            check(has(other,"予以") && !has(other,"语音"), "shuangpin does not complete a fully typed pair to another syllable");
            check(has(incomplete.type("nih"),"你好"), "shuangpin still completes an unfinished final pair");
            const auto both = ambiguous.type("lo");
            check(has(both,"咯") && has(both,"罗"), "shuangpin keeps both valid readings of an ambiguous pair");
        }
        {
            auto settings=config; settings["model_enabled"]=true; settings["model_directory"]=temp.string(); settings["user_directory"]="";
            std::atomic_bool leaked=false;
            Engine engine(settings,[&](const Request& request) { if (!request.history.empty()) leaked=true; Result result;result.ready=true;return result; });
            Client client{engine,"console"};
            client.request("key","n",{{"context_disabled",true},{"context_valid",true},{"surrounding","旧上下文"}});
            client.request("key","CommitRaw",{{"context_disabled",true}});
            client.request("key","h",{{"context_disabled",true}});
            for(int i=0;i<100;++i) { auto answer=client.request("poll",{},{{"context_disabled",true}}); if(!answer["pending"].get<bool>())break; std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
            check(!leaked.load(),"console ignores surrounding text and committed history");
        }
        {
            auto englishFile=temp/"english.tsv";
            {std::ofstream out(englishFile);out<<"nihaoma\t30\nnihao\t10\nnihc\t3\nhello\t5\nhelloworld\t20\n";}
            EnglishDictionary words(englishFile);
            check(words.lookup("hello")[0]=="hello","exact English word beats more frequent completion");
            check(words.lookup("hell")[0]=="hello","English excludes distant prefix completions");
            check(words.lookup("hello'").empty() && words.lookup("zzzz").empty(),"English ignores separators and absent prefixes");
            EnglishDictionary bundled(std::filesystem::path(EUPHONY_TEST_DATA_DIR)/"english.tsv");
            check(bundled.size()>=370000 && bundled.lookup("euphony")[0]=="euphony","bundled English dictionary includes broad vocabulary");
            const auto started=std::chrono::steady_clock::now();
            for(int i=0;i<100;++i)bundled.lookup(i%2?"hello":"configuration");
            std::cout<<"100 bundled English lookups: "<<std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count()<<" ms\n";
            // Compare the pruned search to an independent full scan across many
            // length groups and lexicographic bucket boundaries.
            std::vector<std::string> vocabulary,level={""};
            for(int length=1;length<=6;++length) {
                std::vector<std::string> next;
                for(const auto& prefix:level)for(char c:std::string("abc"))next.push_back(prefix+c);
                vocabulary.insert(vocabulary.end(),next.begin(),next.end());level=std::move(next);
            }
            auto bucketFile=temp/"english-buckets.tsv";
            {std::ofstream out(bucketFile);for(size_t i=vocabulary.size();i>0;--i)out<<vocabulary[i-1]<<'\t'<<(i%53)<<'\n';}
            EnglishDictionary bucketed(bucketFile);
            std::vector<std::string> queries={"z","abcdefg","abdc","aaaaaaa","c"};
            for(size_t i=0;i<vocabulary.size();i+=37)queries.push_back(vocabulary[i]);
            for(const auto& query:queries)for(size_t threshold:{0,1,2,3,10}) {
                std::vector<size_t> expected;
                for(size_t i=0;i<vocabulary.size();++i)if(referenceDistance(query,vocabulary[i])<=threshold)expected.push_back(i);
                std::sort(expected.begin(),expected.end(),[&](size_t a,size_t b) {
                    if((vocabulary[a]==query)!=(vocabulary[b]==query))return vocabulary[a]==query;
                    if((a+1)%53!=(b+1)%53)return (a+1)%53>(b+1)%53;
                    return vocabulary[a]<vocabulary[b];
                });
                for(size_t limit:{1,5,2000}) {
                    std::vector<std::string> reference;
                    for(size_t i=0;i<std::min(limit,expected.size());++i)reference.push_back(vocabulary[expected[i]]);
                    check(bucketed.lookup(query,limit,threshold)==reference,"triangle pruning and banded distance match full Levenshtein scan");
                }
            }
            check(words.lookup("helloworld",5,0)==std::vector<std::string>{"helloworld"},"zero distance permits exact English only");
            check(words.lookup("helloworld",0,1).empty(),"zero result limit stays empty");
            check(words.lookup("hallo")==std::vector<std::string>{"hello"},"one substitution is accepted at the inclusive distance boundary");
            check(words.lookup("helllo")==std::vector<std::string>{"hello"},"one deletion is accepted");
            check(words.lookup("helllo",5,1,6).empty(),"words below the minimum length are excluded even within the edit distance");
            check(words.lookup("hell")==std::vector<std::string>{"hello"},"one insertion is accepted");
            check(words.lookup("hlelo").empty(),"transposition counts as two Levenshtein edits");
            for(int threshold:{0,1}) {
                auto settings=config;settings["english_dictionary_path"]=englishFile.string();settings["english_min_letters"]=4;settings["english_max_distance"]=threshold;settings["user_directory"]="";
                Engine filtered(settings);Client client{filtered,"distance-setting"};auto answer=client.type("hallo");
                const bool matched=std::any_of(answer["candidates"].begin(),answer["candidates"].end(),[](const auto& c){return c["english"]==true;});
                check(matched==(threshold==1),"engine applies the configured English edit distance");
            }
            {
                auto settings=config;settings["english_dictionary_path"]=englishFile.string();settings["user_directory"]="";
                Engine defaults(settings);Client client{defaults,"english-default-minimum"};
                auto answer=client.type("nihao");
                check(std::none_of(answer["candidates"].begin(),answer["candidates"].end(),[](const auto& c){return c["english"]==true;}),
                    "default English matching waits for six letters");
                answer=client.type("m");
                check(answer["candidates"][0]["text"]=="nihaoma" && answer["candidates"][0]["english"]==true,
                    "a long English word within the distance is recalled");
                check(std::none_of(answer["candidates"].begin(),answer["candidates"].end(),[](const auto& c){return c["english"]==true && c["text"]=="nihao";}),
                    "a shorter word at the same distance is excluded");
            }
            auto directory=temp/"english-learning";std::filesystem::create_directories(directory);
            Dictionary personal(fixture);personal.learn("ni'hao","倪好");seedLegacy(directory,personal);
            auto wait=[](Client& client,json answer) {
                for(int i=0;i<1000 && answer["pending"].get<bool>();++i) {std::this_thread::sleep_for(std::chrono::milliseconds(1));answer=client.request("poll");}
                check(!answer["pending"].get<bool>(),"English ranking inference completed");return answer;
            };
            for(bool userFirst:{false,true}) for(bool englishFirst:{false,true}) {
                auto settings=config;settings["model_enabled"]=true;settings["model_directory"]=temp.string();
                settings["user_directory"]=directory.string();settings["learning"]=false;
                settings["english_dictionary_path"]=englishFile.string();settings["english_min_letters"]=4;settings["english_max_distance"]=2;settings["user_weight"]=userFirst?140:40;settings["english_weight"]=englishFirst?120:20;
                Engine engine(settings,[](const Request&){Result result;result.ready=true;result.candidates={"模型词","模型二"};return result;});
                Client client{engine,"placement"};auto answer=wait(client,client.type("nihao"));
                std::vector<std::string> expected;
                if(userFirst)expected.push_back("倪好");
                if(englishFirst){expected.push_back("nihao");expected.push_back("nihaoma");expected.push_back("nihc");}
                expected.push_back("模型词");expected.push_back("模型二");
                if(!userFirst)expected.push_back("倪好");
                if(!englishFirst){expected.push_back("nihao");expected.push_back("nihaoma");expected.push_back("nihc");}
                for(size_t i=0;i<expected.size();++i)check(answer["candidates"][i]["text"]==expected[i],"before/after lists preserve user then English provider order");
                auto index=std::find_if(answer["candidates"].begin(),answer["candidates"].end(),[](const auto& c){return c["text"]=="nihao";})-answer["candidates"].begin();
                check(answer["candidates"][index]["english"]==true,"English provenance is exposed for highlighting");
                check(client.request("key","Select",{{"index",index},{"candidate_generation",answer["candidate_generation"]}})["commit"]=="nihao","English commits the word directly");
            }
            auto settings=config;settings["model_enabled"]=true;settings["model_directory"]=temp.string();settings["user_directory"]=directory.string();settings["learning"]=false;
            settings["english_dictionary_path"]=englishFile.string();settings["english_min_letters"]=5;
            {
            Engine engine(settings,[](const Request&){Result result;result.ready=true;result.candidates={"nihao","倪好","倪好"};return result;});
            Client client{engine,"provenance"};auto answer=wait(client,client.type("niha"));
            for(const auto& candidate:answer["candidates"])check(candidate["english"]==false,"English minimum length is configurable");
            answer=wait(client,client.type("o"));
            check(answer["candidates"][0]["text"]=="倪好" && answer["candidates"][0]["model"]==true && answer["candidates"][0]["user"]==true,"user and model evidence outrank earlier English and model hit");
            check(answer["candidates"][1]["text"]=="nihao" && answer["candidates"][1]["model"]==true && answer["candidates"][1]["english"]==true,"model and English evidence retained");
            check(std::count_if(answer["candidates"].begin(),answer["candidates"].end(),
                [](const auto& c){return c["commit"]=="倪好";})==1,"duplicate beams merge once");
            check(answer["model_user_candidate_color"]=="#FFA6CB","pink model/user tint");
            auto removed=wait(client,client.request("key","Delete",{{"candidate_generation",answer["candidate_generation"]}}));
            check(removed["candidates"][row(removed,"倪好")]["model"]==true && removed["candidates"][row(removed,"倪好")]["user"]==false,"Delete keeps the overlapping model candidate");
            }
            check(!stored(directory).contains("ni'hao\t倪好"),"Delete removes the underlying user entry");
            put(directory,"ni'hao","倪好");
            {
                settings["learning"]=true;
                settings["dark_model_user_candidate_color"]="#AA3377";
                Engine custom(settings,[](const Request&){
                    Result result;result.ready=true;result.candidates={"nihao","倪好","你"};return result;
                });
                Client c{custom,"weighted"};
                auto answer=wait(c,c.type("nihao"));
                check(answer["dark_model_user_candidate_color"]=="#AA3377","custom combined color on wire");
                auto reweight=[&](json patch) {
                    auto next=settings;next.merge_patch(patch);
                    auto change=Engine::prepare(settings,next);
                    custom.apply(*change,[&]{settings=next;});
                    answer=wait(c,c.request("poll"));
                };
                reweight({{"english_weight",60}});
                check(answer["candidates"][0]["commit"]=="nihao","hot update reranks without typing");
                reweight({{"english_weight",40}});
                check(answer["candidates"][0]["commit"]=="倪好","user rank breaks equal scores before model order");
                check(c.request("key","Space")["commit"]=="倪好","model and user commit once");
                c.request("reset");
                answer=wait(c,c.type("nihao"));
                size_t prefix=999, full=999;
                for (size_t i=0;i<answer["candidates"].size();++i) {
                    const auto& item=answer["candidates"][i];
                    if (item["commit"]=="你" && item["continues"]==true && prefix==999) prefix=i;
                    if (item["commit"]=="你" && item["continues"]==false) full=i;
                }
                check(prefix!=999 && full!=999,"same text with different consumption stays selectable");
                auto split=c.request("key","Select",{{"index",prefix},{"candidate_generation",answer["candidate_generation"]}});
                check(split["commit"]=="" && split["preedit"]=="你hao","partial action preserves suffix");
                c.request("reset");
                answer=wait(c,c.type("nihao"));
                check(c.request("key","Select",{{"index",full},{"candidate_generation",answer["candidate_generation"]}})["commit"]=="你",
                    "full action consumes all input");
                reweight({{"native_weight",200},{"model_weight",0},{"user_weight",0},{"english_weight",100}});
                answer=wait(c,c.type("nihao"));
                check(answer["candidates"][0]["traditional"]==true,"native evidence contributes when weighted");
            }
            check(stored(directory).at("ni'hao\t倪好")==1,"direct model hit does not teach itself");
            settings["english_weight"]=20;settings["native_weight"]=0;
            settings["model_weight"]=100;settings["user_weight"]=40;
            {
                auto freq=temp/"frequency-tie";
                Dictionary entries(fixture);
                entries.learn("ni'hao","倪好");
                entries.learn("ni'hao","你好");
                entries.learn("ni'hao","你好");
                seedLegacy(freq,entries);
                auto weights=settings;
                weights["user_directory"]=freq.string();
                weights["native_weight"]=0;
                weights["model_weight"]=100;
                weights["user_weight"]=40;
                weights["english_weight"]=60;
                Engine ranked(weights,[](const Request&){
                    Result result;result.ready=true;result.candidates={"倪好","倪好","你好","nihao"};return result;
                });
                Client c{ranked,"frequency"};
                const auto list=wait(c,c.type("nihao")).at("candidates");
                check(list[0]["commit"]=="nihao" && list[1]["commit"]=="你好" && list[2]["commit"]=="倪好",
                    "each source scores once and user frequency breaks ties before beam order");
            }
            put(directory,"ni'hao","nihao");
            {
                Engine overlap(settings,[](const Request&){
                    Result result;result.ready=true;result.candidates={"nihao"};return result;
                });
                Client c{overlap,"all-sources"};
                auto answer=wait(c,c.type("nihao"));
                auto first=answer["candidates"].at(0);
                check(first["model"]==true && first["english"]==true && first["user"]==true &&
                    first["traditional"]==true,"all sources survive a single merged action");
                auto token=answer["candidate_generation"];
                auto after=wait(c,c.request("key","Delete",{{"candidate_generation",token}}));
                const auto& remaining=after["candidates"][row(after,"nihao")];
                check(remaining["model"]==true && remaining["english"]==true && remaining["user"]==false,
                    "only user evidence disappears");
                auto stale=c.request("key","Delete",{{"candidate_generation",token}});
                check(stale["eaten"]==true && stale["preedit"]=="nihao","stale Delete must not reach application");
            }
            check(!stored(directory).contains("ni'hao\tnihao"),"delete the matching reading and surface");
            settings["model_enabled"]=false;settings["input_mode"]="shuangpin";settings["english_min_letters"]=4;
            Engine pairs(settings);Client pair{pairs,"english-pairs"};auto answer=pair.type("nihc");
            check(answer["candidates"][0]["text"]=="倪好" && answer["candidates"][1]["text"]=="nihc","shuangpin English matches original letters");
        }
        auto presentation=presentCandidate("你好",{{2,3,1,"!"}},InvalidInputPolicy::Delete);
        check(presentation.committed=="你好" && presentation.pieces[1].deleted,"invalid text uses struck-out presentation");
        check(utf16Length("你😀a")==4,"UTF-16 supplementary character count");
        check(utf8Tail("你😀好",2)=="😀好","history truncates UTF-8 characters");
        {
            std::mutex mutex; std::condition_variable ready;
            bool entered=false, completed=false;
            Worker worker([&](const Request& request) {
                {std::lock_guard lock(mutex); entered=true;} ready.notify_all();
                while(!request.cancelled->load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                return Result{};
            });
            Request request; request.contextId=1;
            auto cancellation=request.cancelled;
            worker.submit(request,[&](Result){completed=true;});
            {std::unique_lock lock(mutex); ready.wait_for(lock,std::chrono::seconds(2),[&]{return entered;});}
            cancellation->store(true); worker.stop();
            check(entered && !completed,"cancelled model result never completes");
        }
        brokerEngineTests(temp);
        packageTests(temp);
        std::cout<<"Engine tests passed; "<<real.size()<<" libime entries.\n";
        std::filesystem::remove_all(temp);
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        std::filesystem::remove_all(temp);
        return 1;
    }
}
