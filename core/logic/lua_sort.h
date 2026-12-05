// Lua 5.4 table.sort 的同一算法（ltablib.c 的 auxsort 与 partition）。
// Lua 的排序不稳定：比较函数认为相等的元素，先后由这个算法决定。业务层在原 Lua 用 table.sort 的地方用它，
// 同分时的顺序才与原实现一致。元素少于 128 个时不随机选主元，结果是确定的。
#pragma once
#include <cstddef>
#include <utility>
#include <vector>

namespace suzu::logic {

template <class T, class Less>
void lua_sort(std::vector<T> & v, Less lt) {
    if (v.size() < 2) return;
    // 1 起的下标，与 ltablib.c 一致
    auto at = [&](size_t i) -> T & { return v[i - 1]; };
    auto partition = [&](size_t lo, size_t up) -> size_t {
        const T P = at(up - 1);
        size_t i = lo, j = up - 1;
        for (;;) {
            while (lt(at(++i), P)) {
                if (i == up - 1) return i;   // 比较函数不自洽：Lua 报错，这里停止
            }
            while (lt(P, at(--j))) {
                if (j < i) break;
            }
            if (j < i) {
                std::swap(at(up - 1), at(i));
                return i;
            }
            std::swap(at(i), at(j));
        }
    };
    struct Rec {
        static void sort(std::vector<T> & vv, size_t lo, size_t up, Less & lt_, decltype(partition) & part,
                         decltype(at) & at_) {
            while (lo < up) {
                if (lt_(at_(up), at_(lo))) std::swap(at_(lo), at_(up));
                if (up - lo == 1) break;
                size_t p = (lo + up) / 2;
                if (lt_(at_(p), at_(lo))) {
                    std::swap(at_(p), at_(lo));
                } else if (lt_(at_(up), at_(p))) {
                    std::swap(at_(p), at_(up));
                }
                if (up - lo == 2) break;
                std::swap(at_(p), at_(up - 1));
                p = part(lo, up);
                if (p - lo < up - p) {
                    if (p > lo) sort(vv, lo, p - 1, lt_, part, at_);
                    lo = p + 1;
                } else {
                    sort(vv, p + 1, up, lt_, part, at_);
                    if (p == 0) break;
                    up = p - 1;
                }
            }
        }
    };
    Rec::sort(v, 1, v.size(), lt, partition, at);
}

}  // namespace suzu::logic
