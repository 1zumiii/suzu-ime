#include "dicts/install.h"

#include "dicts/user_dicts.h"

namespace suzu::input::dicts {

bool prepare(const std::string & user_dir) {
    recover(user_dir);
    return install_next(user_dir, nullptr);
}

}  // namespace suzu::input::dicts
