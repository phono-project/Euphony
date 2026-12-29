// Linux engine tests exercise the broker logic and real libime. Tests needing
// model output inject Worker::Inference; Windows tests load the actual SDK.
#include "engine/worker.h"
#include <stdexcept>
namespace euphony {
struct Core::Impl {};
Core::Core() = default;
Core::~Core() = default;
Result Core::infer(const Request&) { throw std::runtime_error("No Windows model in portable tests"); }
}
