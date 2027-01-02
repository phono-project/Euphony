#include "common/win_util.h"
#include "settings/model_download.h"
#include "settings/web_message.h"
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using nlohmann::json;

void test_error_response() {
    json reply = {{"id", 42}, {"op", "download_models"},
        {"result", {{"ok", false}, {"error", "无法创建目录：\xB5\xB1"}}}};
    const auto received = json::parse(euphony::utf8(euphony::settings_web_message(reply)));
    reply["result"]["error"] = "无法创建目录：\uFFFD\uFFFD";
    if (received != reply) throw std::runtime_error("Lost a download reply containing non-UTF-8 bytes");
}

void test_cache(const fs::path& profile) {
    if (!SetEnvironmentVariableW(L"EUPHONY_USER_DIR", profile.c_str()) || euphony::user_directory() != profile)
        throw std::runtime_error("Cannot isolate the download test");
    const auto cache = profile / "models" / "test";
    fs::create_directories(profile / "data");
    std::ofstream(profile / "data/dependencies.json")
        << R"({"model":{"revision":"test","download_sources":[{}]}})";
    const json entry = {{"path", "nested/data"}, {"size", 3},
        {"sha256", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}};
    for (const auto* package : {"model", "base"}) {
        const auto dir = cache / package;
        fs::create_directories(dir / "nested");
        std::ofstream(dir / "nested/data") << "abc";
        std::ofstream(dir / "manifest.json") << json{{"kind", dir.filename() == "model" ? "model" : "dictionary"},
            {"files", json::array({entry})}};
    }
    if (!euphony::download_models(profile).value("reused", false))
        throw std::runtime_error("Expected verified packages to be reused offline");

    const auto reject = [&](const json& files, const char* reason) {
        std::ofstream(cache / "model/manifest.json") << json{{"kind", "model"}, {"files", files}};
        try {
            euphony::download_models(profile);
        } catch (const std::runtime_error& error) {
            const std::string message = error.what();
            if (message.find(reason) == std::string::npos || message.find(euphony::utf8(cache.wstring())) == std::string::npos)
                throw;
            return;
        }
        throw std::runtime_error("Reused an invalid cache: " + files.dump());
    };
    reject(json::array(), "no file entries");
    for (const auto* path : {"", "..", "../base/nested/data", "nested/../nested/data", "./nested/data",
                             "/rooted", R"(\rooted)", "D:relative", "C:/absolute", R"(\\host\share\data)"}) {
        auto invalid = entry;
        invalid["path"] = path;
        reject(json::array({invalid}), "unsafe path");
    }
    std::ofstream(cache / "model/nested/data") << "bad";
    reject(json::array({entry}), "SHA-256 mismatch");
}

int main() {
    const auto profile = fs::temp_directory_path() / (L"Euphony model test " +
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    if (!fs::create_directory(profile)) return 1;
    try {
        test_error_response();
        test_cache(profile);
        fs::remove_all(profile);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\nFixture: " << profile << '\n';
        return 1;
    }
}
