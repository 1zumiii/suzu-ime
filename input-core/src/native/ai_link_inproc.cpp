#include "native/ai_link.h"

#include "ai/inproc_backend.h"

namespace suzu::input::native {

logic::AiBackend & ai_backend() { return inproc_backend(); }

void ai_set_log_dir(const std::string & dir) { inproc_set_log_dir(dir); }

}  // namespace suzu::input::native
