// Adapted from phono-fcitx5-addon; Apache-2.0.
#include "lexicon.h"
#include "sdk.h"
#include <atomic>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <thread>

namespace euphony {
namespace {
using json=nlohmann::json;
std::string bytes(const std::filesystem::path& path) {
    auto s=path.u8string();
    return {reinterpret_cast<const char*>(s.data()),s.size()};
}
void require(phono_status status) {
    if (status!=PHONO_OK) throw std::runtime_error("User lexicon operation failed");
}
std::string reading(std::string value) {
    std::replace(value.begin(),value.end(),'\'',' ');
    return value;
}
bool valid(const std::string& py,const std::string& word) {
    return !word.empty() && word.find_first_of("\t\r\n\0",0,4)==word.npos &&
        !py.empty() && py.front()!=' ' && py.back()!=' ' && py.find("  ")==py.npos &&
        py.find_first_not_of(" abcdefghijklmnopqrstuvwxyz")==py.npos;
}
}

struct Lexicon::Impl {
    std::unique_ptr<Api> api;
    std::unique_ptr<phono_lexicon,decltype(&::phono_lexicon_destroy)> db{nullptr,nullptr};
    std::filesystem::path path;
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::thread encoder;
    std::atomic_bool stopping{false}, paused{false};
    bool pending=false, bound=false;
    json snapshot=json::object();

    void openFile(const std::filesystem::path& file) {
        phono_lexicon* handle=nullptr;
        require(api->phono_lexicon_open(bytes(file).c_str(),&handle));
        db.reset(handle);
    }
    void migrate(const std::filesystem::path& legacy) {
        std::ifstream input(legacy);
        auto doc=json::parse(input);
        if (doc.value("schema_version","1.0")!="1.0" || !doc.at("selections").is_object())
            throw std::runtime_error("Invalid learning.json");
        const auto& rows=doc.at("selections");
        std::vector<std::pair<std::string,std::string>> keys;
        std::vector<phono_lexicon_change> batch;
        keys.reserve(rows.size());
        for (const auto& [key,value]:rows.items()) {
            const auto sep=key.find('\t');
            if (sep==key.npos || !value.is_number_integer() || value<=0 || value>UINT32_MAX) continue;
            auto& [py,word]=keys.emplace_back(reading(key.substr(0,sep)),key.substr(sep+1));
            if (valid(py,word)) batch.push_back({word.c_str(),py.c_str(),PHONO_LEXICON_SET,value.get<int64_t>()});
        }
        if (batch.empty() && !rows.empty()) throw std::runtime_error("No valid legacy entries");
        // Close SQLite before publishing. A previous interrupted import cannot
        // make an empty final database shadow the original learning.json.
        auto temporary=path;
        temporary+=".import";
        std::filesystem::remove(temporary);
        openFile(temporary);
        if (!batch.empty()) require(api->phono_lexicon_apply(db.get(),batch.data(),batch.size()));
        db.reset();
        std::filesystem::rename(temporary,path);
        snapshot["skipped"]=rows.size()-batch.size();
    }
    Frequencies list() {
        Frequencies result;
        int64_t cursor=0;
        for (;;) {
            char* raw=nullptr;
            require(api->phono_lexicon_list_json(db.get(),cursor,512,&raw));
            std::unique_ptr<char,decltype(api->phono_free)> buffer(raw,api->phono_free);
            auto page=json::parse(raw);
            for (const auto& row:page) {
                cursor=row.at("id");
                auto py=row.at("reading").get<std::string>();
                std::replace(py.begin(),py.end(),' ','\'');
                result.emplace(py+"\t"+row.at("surface").get<std::string>(),
                    std::min<int64_t>(UINT32_MAX,row.at("frequency").get<int64_t>()));
            }
            if (page.size()<512) return result;
        }
    }
    // Serialize status reads without holding the progress callback's lock across SDK calls.
    std::mutex refreshMutex;
    void refresh() {
        std::lock_guard read(refreshMutex);
        char* raw=nullptr;
        if (api->phono_lexicon_info_json(db.get(),&raw)!=PHONO_OK) return;
        std::unique_ptr<char,decltype(api->phono_free)> buffer(raw,api->phono_free);
        auto info=json::parse(raw,nullptr,false);
        if (!info.is_object()) return;
        std::lock_guard lock(mutex);
        snapshot.update(info);
        snapshot["available"]=true;
    }
    void signal() {
        std::lock_guard lock(mutex);
        pending=true;
        wake.notify_one();
    }
    void stop() {
        if (!encoder.joinable()) return;
        stopping=true;
        signal();
        encoder.join();
    }
    ~Impl() { stop(); }
    void run() {
        auto progress=[](const phono_lexicon_progress* p, void* data) {
            auto& self=*static_cast<Impl*>(data);
            std::lock_guard lock(self.mutex);
            self.snapshot["total"]=p->total;
            self.snapshot["encoded"]=p->encoded;
            self.snapshot["unsupported"]=p->unsupported;
            self.snapshot["pending"]=p->pending;
            self.snapshot["running"]=true;
        };
        auto cancel=[](void* data)->int {
            auto& self=*static_cast<Impl*>(data);
            return self.stopping || self.paused;
        };
        std::unique_lock lock(mutex);
        for (;;) {
            wake.wait(lock,[&]{return stopping || (pending && !paused);});
            if (stopping) return;
            pending=false;
            lock.unlock();
            auto rc=api->phono_lexicon_encode_pending(db.get(),64,progress,cancel,this);
            refresh();
            lock.lock();
            snapshot["encoding_failed"]=rc!=PHONO_OK && rc!=PHONO_CANCELLED;
        }
    }
};

Lexicon::Lexicon():impl_(std::make_unique<Impl>()) {}
Lexicon::~Lexicon()=default;

Frequencies Lexicon::open(const std::filesystem::path& directory) {
    auto& self=*impl_;
    if (directory.empty()) return {};
    self.path=directory/"user.sqlite3";
    try {
        std::filesystem::create_directories(directory);
#ifdef _WIN32
        self.api=std::make_unique<Api>(bytes(module_directory()/"phono_core.dll"));
#else
        self.api=std::make_unique<Api>(bytes(std::filesystem::current_path()/"libphono_core.so"));
#endif
        self.db.get_deleter()=self.api->phono_lexicon_destroy;
        const auto legacy=directory/"learning.json";
        if (!std::filesystem::exists(self.path) && std::filesystem::exists(legacy)) self.migrate(legacy);
        self.openFile(self.path);
        auto result=self.list();
        self.refresh();
        return result;
    } catch (const std::exception&) {
        self.db.reset();
        self.snapshot["available"]=false;
        return {};
    }
}

bool Lexicon::change(const std::string& pinyin,const std::string& word,uint32_t count) {
    auto& self=*impl_;
    const auto py=reading(pinyin);
    if (!self.db || !valid(py,word)) return false;
    phono_lexicon_change change{word.c_str(),py.c_str(),count?PHONO_LEXICON_SET:PHONO_LEXICON_REMOVE,count};
    if (self.api->phono_lexicon_apply(self.db.get(),&change,1)!=PHONO_OK) return false;
    self.refresh();
    self.signal();
    return true;
}

void Lexicon::detach() {
    auto& self=*impl_;
    if (!self.bound) return;
    self.stop();
    // SDK 0.2 keeps a shared model reference in a bound lexicon and has no
    // unbind operation. Reopen on this same worker before loading another model.
    self.db.reset();
    self.bound=false;
    try {
        self.openFile(self.path);
        self.refresh();
        std::lock_guard lock(self.mutex);
        self.snapshot["encoding_failed"]=false;
    } catch (const std::exception&) {
        std::lock_guard lock(self.mutex);
        self.snapshot["available"]=false;
    }
}
void Lexicon::attach(phono_engine* engine,phono_session* session) {
    auto& self=*impl_;
    if (!self.db) return;
    try {
        if (!self.bound) {
            require(self.api->phono_lexicon_bind_model(self.db.get(),engine));
            self.bound=true;
            {
                std::lock_guard lock(self.mutex);
                self.snapshot["encoding_failed"]=false;
            }
            self.refresh();
            self.stopping=false;
            self.encoder=std::thread([&self]{self.run();});
            self.signal();
        }
        require(self.api->phono_session_set_lexicon(session,self.db.get()));
    } catch (const std::exception&) {
        detach();
        std::lock_guard lock(self.mutex);
        self.snapshot["encoding_failed"]=true;
    }
}
void Lexicon::pause(bool value) {
    impl_->paused=value;
    if (!value) impl_->signal();
}
json Lexicon::status() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->snapshot;
}
}
