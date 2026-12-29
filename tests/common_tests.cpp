#include "common/config.h"
#include "common/ipc.h"
#include <iostream>
#include <fstream>

int main() {
    try {
        const std::string text = "拼音😀ABC";
        if (euphony::utf8(euphony::wide(text)) != text) throw std::runtime_error("Unicode roundtrip failed");
        bool invalid = false;
        try { euphony::wide(std::string("\xff")); } catch (...) { invalid = true; }
        if (!invalid) throw std::runtime_error("Invalid UTF8 accepted");
        auto config = euphony::default_config();
        euphony::validate_config(config);
        if (config["anchor_candidates"]!=true || config["wait_for_model"]!=true || config["model_wait_timeout_ms"]!=80)
            throw std::runtime_error("Unexpected candidate display defaults");
        if (config["user_word_mode"]!="hybrid" || config["pause_user_encoding"]!=false)
            throw std::runtime_error("Unexpected user lexicon defaults");
        if (config.contains("core_library")) throw std::runtime_error("Core library must not be configurable");
        if (config["english_max_distance"]!=1 || config["english_min_letters"]!=6 || config["english_weight"]!=20 || config["native_weight"]!=0 || config["english_candidate_color"]!="#FFF2C6") throw std::runtime_error("English defaults incorrect");
        if (config["full_width_digits"]!=false || config["full_width_symbols"]!=false) throw std::runtime_error("Digits and functional symbols must default to half-width");
        if (config["theme"] != "system" || config["dark_background_color"] != "#282828") throw std::runtime_error("Theme defaults incorrect");
        if (config["show_preedit"] != false) throw std::runtime_error("Preedit must default to hidden");
        if (config["user_candidate_color"] != "#FBE4EC") throw std::runtime_error("Memory color default is not red");
        if (config["page_size"] != 5 || config["candidate_layout"] != "vertical") throw std::runtime_error("Candidate display defaults are incorrect");
        if (config["prefer_unigram_single_syllable"] != true) throw std::runtime_error("Single-syllable unigram default is not enabled");
        if (config["user_words_exact_only"] != true) throw std::runtime_error("Exact-match user priority default is not enabled");
        if (config["user_words_enabled"] != true || config["user_weight"] != 40 || config["model_weight"] != 100) throw std::runtime_error("User-word defaults are not enabled");
        for (const auto& patch : {nlohmann::json{{"full_width_digits", "true"}}, nlohmann::json{{"full_width_symbols", 1}}, nlohmann::json{{"theme", "unknown"}}, nlohmann::json{{"show_preedit", "true"}}, nlohmann::json{{"dark_background_color", "gray"}}, nlohmann::json{{"page_size", 0}}, nlohmann::json{{"english_min_letters", 0}}, nlohmann::json{{"english_max_distance", -1}}, nlohmann::json{{"english_max_distance", 129}}, nlohmann::json{{"english_max_distance", 1.5}}, nlohmann::json{{"english_weight", 10001}}, nlohmann::json{{"english_dictionary_path", "relative.tsv"}}, nlohmann::json{{"native_weight",-1}}, nlohmann::json{{"context_slots", 33}},
             nlohmann::json{{"anchor_candidates",1}}, nlohmann::json{{"wait_for_model","true"}},
             nlohmann::json{{"model_wait_timeout_ms",9}}, nlohmann::json{{"model_wait_timeout_ms",1001}},
             nlohmann::json{{"user_word_mode","unknown"}}, nlohmann::json{{"pause_user_encoding","yes"}},
             nlohmann::json{{"input_mode", "unknown"}}, nlohmann::json{{"candidate_layout", "diagonal"}}, nlohmann::json{{"model_candidate_color", "#GG0000"}}, nlohmann::json{{"user_candidate_color", "red"}}, nlohmann::json{{"model_directory", "relative/path"}},
             nlohmann::json{{"language_model_path", "relative.lm"}}, nlohmann::json{{"prefer_unigram_single_syllable", "true"}}, nlohmann::json{{"user_words_exact_only", "true"}},
             nlohmann::json{{"user_words_enabled", "true"}}, nlohmann::json{{"user_weight", 1.2}}, nlohmann::json{{"dark_model_user_candidate_color","invalid"}}}) {
            auto bad = config;
            bad.merge_patch(patch);
            bool rejected = false;
            try { euphony::validate_config(bad); } catch (...) { rejected = true; }
            if (!rejected) throw std::runtime_error("Invalid configuration accepted");
        }
        const auto test_profile = euphony::module_directory() / L"common-test-profile";
        std::filesystem::create_directories(test_profile);
        SetEnvironmentVariableW(L"EUPHONY_USER_DIR", test_profile.c_str());
        { std::ofstream legacy(test_profile / L"config.json");
          legacy << R"({"model_directory":"C:/old-model","context":{"min_accept_context":5},"page_size":7,"user_words_first":true,"english_words_first":false,"candidate_source_priority":["model","user","english"]})"; }
        euphony::ConfigStore upgraded;
        if (!upgraded.load_error().empty() || upgraded.get()["model_directory"] != "C:/old-model" ||
            upgraded.get()["user_weight"]!=140 || upgraded.get()["english_weight"]!=20 || upgraded.get().contains("candidate_source_priority") || upgraded.get()["page_size"] != 7 || upgraded.get()["context"]["min_accept_context"] != 5 ||
            upgraded.get()["context"]["beam_size"] != 3 || upgraded.get()["engine"]["dictionaries"] != nlohmann::json::array())
            throw std::runtime_error("Legacy settings migration lost preferences");
        auto roots = nlohmann::json::array({"C:/词库/基础", "D:/custom dictionary"});
        upgraded.save(upgraded.prepare({{"engine",{{"dictionaries",roots}}},{"context",{{"beam_size",256}}}}));
        euphony::ConfigStore packages;
        if (packages.get()["engine"]["dictionaries"] != roots || packages.get()["context"]["beam_size"] != 256)
            throw std::runtime_error("Ordered dictionary paths or beam size did not persist");
        { std::ofstream broken(test_profile / L"config.json"); broken << "{broken"; }
        euphony::ConfigStore recovered;
        if (recovered.load_error().empty()) throw std::runtime_error("Damaged config did not report recovery");
        { std::ifstream original(test_profile / L"config.json"); std::string content; original >> content;
          if (content != "{broken") throw std::runtime_error("Recovery overwrote the damaged config"); }
        auto edited = recovered.prepare({{"english_max_distance", 0}, {"full_width_digits", true}, {"full_width_symbols", true}, {"dark_background_color", "#202020"}, {"theme", "dark"}, {"show_preedit", true}, {"page_size", 4}, {"candidate_layout", "horizontal"}, {"prefer_unigram_single_syllable", false},
            {"user_words_exact_only", false}, {"user_words_enabled", false}, {"anchor_candidates",false},{"wait_for_model",false},{"model_wait_timeout_ms",160},{"user_weight", 81}, {"model_user_candidate_color","#FFAABB"}, {"context", {{"max_context_length", 128}}}});
        edited["core_library"] = "C:/obsolete.dll";
        edited = recovered.prepare(edited);
        if (edited.contains("core_library")) throw std::runtime_error("Legacy core path was retained");
        recovered.save(edited);
        edited = recovered.prepare({{"context", {{"max_context_length", nullptr}}}});
        if (edited["context"].contains("max_context_length")) throw std::runtime_error("Automatic window did not clear explicit override");
        recovered.save(edited);
        euphony::ConfigStore restored;
        if (!restored.load_error().empty() || restored.get()["page_size"] != 4) throw std::runtime_error("Config save did not persist");
        if (restored.get()["anchor_candidates"]!=false || restored.get()["wait_for_model"]!=false ||
            restored.get()["model_wait_timeout_ms"]!=160) throw std::runtime_error("Candidate display preferences did not persist");
        if (restored.get()["prefer_unigram_single_syllable"] != false) throw std::runtime_error("Unigram preference did not persist");
        if (restored.get()["user_words_exact_only"] != false) throw std::runtime_error("User-word exact-match preference did not persist");
        if (restored.get()["user_words_enabled"] != false || restored.get()["user_weight"] != 81 || restored.get()["model_user_candidate_color"]!="#FFAABB") throw std::runtime_error("User-word enable and placement preferences did not persist");
        if (restored.get()["dark_background_color"]!="#202020" || restored.get()["background_color"]!="#FAFBFF" || restored.get()["show_preedit"]!=true) throw std::runtime_error("Independent palettes and preedit setting did not persist");
        if (restored.get()["full_width_digits"]!=true || restored.get()["full_width_symbols"]!=true) throw std::runtime_error("Width preferences did not persist");
        if (restored.get()["english_max_distance"]!=0) throw std::runtime_error("English distance did not persist");
        if (restored.get()["candidate_layout"] != "horizontal") throw std::runtime_error("Candidate layout did not persist");
        std::cout << "Unicode and configuration checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
