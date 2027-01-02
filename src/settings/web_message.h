#pragma once

#include "common/win_util.h"
#include <nlohmann/json.hpp>

namespace euphony {

inline std::wstring settings_web_message(const nlohmann::json& response) {
    // Native error messages can contain non-UTF-8 bytes. Still deliver the
    // request ID and result so the page can finish the pending operation.
    return wide(response.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

}
