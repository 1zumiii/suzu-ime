#include "logic/clock.h"

#include <chrono>
#include <ctime>
#include <mutex>
#include <random>

namespace suzu::logic {

namespace {
std::function<int64_t()> g_sec;
std::function<double()> g_unit;
std::mutex g_rng_mu;
std::mt19937_64 & rng() {
    static std::mt19937_64 r{std::random_device{}()};
    return r;
}
}  // namespace

int64_t now_sec() {
    if (g_sec) return g_sec();
    return static_cast<int64_t>(std::time(nullptr));
}

double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

double random_unit() {
    if (g_unit) return g_unit();
    std::lock_guard<std::mutex> lk(g_rng_mu);
    return std::uniform_real_distribution<double>(0.0, 1.0)(rng());
}

uint32_t random_u16() {
    std::lock_guard<std::mutex> lk(g_rng_mu);
    return static_cast<uint32_t>(rng()() & 0xffff);
}

void set_clock_for_test(std::function<int64_t()> sec) { g_sec = std::move(sec); }
void set_random_for_test(std::function<double()> unit) { g_unit = std::move(unit); }

}  // namespace suzu::logic
