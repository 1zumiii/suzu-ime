#include "logic/ai_backend.h"

#include <mutex>
#include <regex>

namespace suzu::logic {

bool AiBackend::match_code(const std::string & pat, const std::string & code) {
    if (pat.empty()) return true;
    static std::mutex mu;
    static std::string last_pat;
    static std::regex re;
    static bool valid = false;
    std::lock_guard<std::mutex> lk(mu);
    if (last_pat != pat || !valid) {
        last_pat = pat;
        try {
            re = std::regex(pat, std::regex::ECMAScript);
            valid = true;
        } catch (const std::regex_error &) {
            try { re = std::regex(".{4}", std::regex::ECMAScript); valid = true; }
            catch (...) { valid = false; }
        }
    }
    if (!valid) return false;
    try { return std::regex_match(code, re); } catch (...) { return false; }
}

}  // namespace suzu::logic
