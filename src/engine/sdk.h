#pragma once
#include <phono_api.h>
#ifdef _WIN32
#include "common/win_util.h"
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <filesystem>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace euphony {
struct Api {
#ifdef _WIN32
    HMODULE library = nullptr;
    void close() { FreeLibrary(library); }
#else
    void* library = nullptr;
    void close() { dlclose(library); }
#endif
    decltype(&::phono_engine_create) phono_engine_create = nullptr;
    decltype(&::phono_engine_destroy) phono_engine_destroy = nullptr;
    decltype(&::phono_session_beam_size) phono_session_beam_size = nullptr;
    decltype(&::phono_engine_segment_pinyin) phono_engine_segment_pinyin = nullptr;
    decltype(&::phono_tokenizer_find_pinyin_id_exact) phono_tokenizer_find_pinyin_id_exact = nullptr;
    decltype(&::phono_tokenizer_encode_context) phono_tokenizer_encode_context = nullptr;
    decltype(&::phono_context_manager_create) phono_context_manager_create = nullptr;
    decltype(&::phono_context_manager_destroy) phono_context_manager_destroy = nullptr;
    decltype(&::phono_context_manager_get_auto) phono_context_manager_get_auto = nullptr;
    decltype(&::phono_session_create) phono_session_create = nullptr;
    decltype(&::phono_session_destroy) phono_session_destroy = nullptr;
    decltype(&::phono_session_replace_context) phono_session_replace_context = nullptr;
    decltype(&::phono_session_generate) phono_session_generate = nullptr;
    decltype(&::phono_generate_result_free) phono_generate_result_free = nullptr;
    decltype(&::phono_candidates_rank) phono_candidates_rank = nullptr;
    decltype(&::phono_free) phono_free = nullptr;
    decltype(&::phono_error_name) phono_error_name = nullptr;
    decltype(&::phono_last_error_message) phono_last_error_message = nullptr;
    decltype(&::phono_lexicon_open) phono_lexicon_open = nullptr;
    decltype(&::phono_lexicon_destroy) phono_lexicon_destroy = nullptr;
    decltype(&::phono_lexicon_apply) phono_lexicon_apply = nullptr;
    decltype(&::phono_lexicon_list_json) phono_lexicon_list_json = nullptr;
    decltype(&::phono_lexicon_info_json) phono_lexicon_info_json = nullptr;
    decltype(&::phono_lexicon_bind_model) phono_lexicon_bind_model = nullptr;
    decltype(&::phono_lexicon_encode_pending) phono_lexicon_encode_pending = nullptr;
    decltype(&::phono_session_set_lexicon) phono_session_set_lexicon = nullptr;
    Api(const Api&) = delete;
    Api& operator=(const Api&) = delete;
    explicit Api(const std::string& filename) {
#ifdef _WIN32
        auto path = std::filesystem::absolute(std::filesystem::path(wide(filename)));
        library = LoadLibraryExW(path.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!library) throw std::runtime_error("Cannot load phono-core library (Windows error " + std::to_string(GetLastError()) + "): " + filename);
#else
        // The SDK's cpuinfo tables live for the process lifetime. Unmapping
        // the DSO loses their only roots and reinitializes them on next load.
        library = dlopen(filename.c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
        if (!library) throw std::runtime_error(dlerror());
#endif
        try {
            phono_lexicon_open = symbol<decltype(phono_lexicon_open)>("phono_lexicon_open");
            phono_lexicon_destroy = symbol<decltype(phono_lexicon_destroy)>("phono_lexicon_destroy");
            phono_lexicon_apply = symbol<decltype(phono_lexicon_apply)>("phono_lexicon_apply");
            phono_lexicon_list_json = symbol<decltype(phono_lexicon_list_json)>("phono_lexicon_list_json");
            phono_lexicon_info_json = symbol<decltype(phono_lexicon_info_json)>("phono_lexicon_info_json");
            phono_lexicon_bind_model = symbol<decltype(phono_lexicon_bind_model)>("phono_lexicon_bind_model");
            phono_lexicon_encode_pending = symbol<decltype(phono_lexicon_encode_pending)>("phono_lexicon_encode_pending");
            phono_session_set_lexicon = symbol<decltype(phono_session_set_lexicon)>("phono_session_set_lexicon");
            phono_engine_create = symbol<decltype(phono_engine_create)>("phono_engine_create");
            phono_engine_destroy = symbol<decltype(phono_engine_destroy)>("phono_engine_destroy");
            phono_session_beam_size = symbol<decltype(phono_session_beam_size)>("phono_session_beam_size");
            phono_engine_segment_pinyin = symbol<decltype(phono_engine_segment_pinyin)>("phono_engine_segment_pinyin");
            phono_tokenizer_find_pinyin_id_exact = symbol<decltype(phono_tokenizer_find_pinyin_id_exact)>("phono_tokenizer_find_pinyin_id_exact");
            phono_tokenizer_encode_context = symbol<decltype(phono_tokenizer_encode_context)>("phono_tokenizer_encode_context");
            phono_context_manager_create = symbol<decltype(phono_context_manager_create)>("phono_context_manager_create");
            phono_context_manager_destroy = symbol<decltype(phono_context_manager_destroy)>("phono_context_manager_destroy");
            phono_context_manager_get_auto = symbol<decltype(phono_context_manager_get_auto)>("phono_context_manager_get_auto");
            phono_session_create = symbol<decltype(phono_session_create)>("phono_session_create");
            phono_session_destroy = symbol<decltype(phono_session_destroy)>("phono_session_destroy");
            phono_session_replace_context = symbol<decltype(phono_session_replace_context)>("phono_session_replace_context");
            phono_session_generate = symbol<decltype(phono_session_generate)>("phono_session_generate");
            phono_generate_result_free = symbol<decltype(phono_generate_result_free)>("phono_generate_result_free");
            phono_candidates_rank = symbol<decltype(phono_candidates_rank)>("phono_candidates_rank");
            phono_free = symbol<decltype(phono_free)>("phono_free");
            phono_error_name = symbol<decltype(phono_error_name)>("phono_error_name");
            phono_last_error_message = symbol<decltype(phono_last_error_message)>("phono_last_error_message");
        } catch (...) { close(); throw; }
    }
    ~Api() { close(); }
    template<class T> T symbol(const char* name) {
#ifdef _WIN32
        auto address = GetProcAddress(library, name);
#else
        auto address = dlsym(library, name);
#endif
        if (!address) throw std::runtime_error(std::string("phono-core ABI symbol missing: ") + name);
        return reinterpret_cast<T>(address);
    }
};
} // namespace euphony
