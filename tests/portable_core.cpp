// Only used for local Linux builds without PHONO_CORE_SDK_DIR. CI uses the real SDK.
#include "engine/worker.h"
#include <stdexcept>
namespace euphony {
struct Core::Impl {};
Core::Core() = default;
Core::~Core() = default;
Result Core::infer(const Request&) { throw std::runtime_error("Configure PHONO_CORE_SDK_DIR for real model tests"); }
}
