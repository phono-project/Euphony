#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ET_ABI 1u
#define ET_MAX_KEYS 128u
typedef struct et_engine et_engine;
typedef struct et_context et_context;
enum et_result { ET_OK, ET_INVALID, ET_STALE, ET_RESOURCE, ET_FAILED };
enum et_scheme { ET_PINYIN, ET_ZIRANMA, ET_MS, ET_ZIGUANG, ET_ABC,
                 ET_ZHONGWENZHIXING, ET_PINYINJIAJIA, ET_XIAOHE };
enum et_edit { ET_CLEAR, ET_CURSOR, ET_BACKSPACE, ET_DELETE, ET_UNSELECT };

typedef struct et_candidate {
    const char *text;
    const char *reading;
    uint32_t consumed; /* relative to the unselected input */
    float unigram;
} et_candidate;

typedef struct et_view {
    uint64_t revision;
    const char *input;
    const char *selected;
    const char *selected_reading;
    uint32_t cursor;
    uint32_t selected_bytes;
    uint32_t count;
    const et_candidate *candidates;
} et_view;

/* Serialized by the caller. All strings are NUL-terminated UTF-8. Input positions
 * are ASCII byte offsets (128 keys maximum). View fields are borrowed until
 * the next call on that context, including another view or destroy. Revisions
 * are local to that context. Engine changes invalidate all selection tokens.
 * close releases the engine handle only. Existing contexts remain usable.
 * Release each handle once, before unloading the DLL and its API table. */
typedef struct et_api {
    int (*open)(const char *dictionary, const char *lm, int scheme, et_engine **out);
    void (*close)(et_engine *);
    int (*create)(et_engine *, et_context **out);
    void (*destroy)(et_context *);
    int (*type)(et_context *, const char *keys);
    int (*edit)(et_context *, int action, uint32_t position);
    int (*history)(et_context *, const char *const *words, uint32_t count);
    int (*view)(et_context *, et_view *out);
    int (*select)(et_context *, uint64_t revision, uint32_t index);
    int (*user_word)(et_engine *, const char *reading, const char *text, int add);
    int (*enable_user_words)(et_engine *, int enabled);
    /* Null-terminated list borrowed until the next lookup or engine close.
     * A single key checks validity. A pair returns exact full syllables only. */
    int (*readings)(et_engine *, const char *keys, const char *const **out);
} et_api;

typedef const et_api *(*et_get_api_fn)(uint32_t abi);
#ifdef ET_BUILD
#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
#endif
const et_api *euphony_traditional_get_api(uint32_t abi);
#ifdef __cplusplus
}
#endif
