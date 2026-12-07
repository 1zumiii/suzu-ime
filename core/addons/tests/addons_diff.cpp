// 方案工具 Lua 差分比对器：从 stdin 读取 addons_diff.lua 输出，用 C++ 原生工具重放并逐条比对。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "harness.h"

namespace {

std::string unhex(const std::string & s) {
    std::string out;
    out.reserve(s.size() / 2);
    auto hv = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return 0;
    };
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        out.push_back(static_cast<char>((hv(s[i]) << 4) | hv(s[i + 1])));
    }
    return out;
}

std::vector<std::string> split_tab(const std::string & line) {
    std::vector<std::string> res;
    size_t start = 0;
    while (true) {
        auto p = line.find('\t', start);
        if (p == std::string::npos) {
            res.push_back(line.substr(start));
            break;
        }
        res.push_back(line.substr(start, p - start));
        start = p + 1;
    }
    return res;
}

int run_cold_word_drop_diff(const std::string & scratch_dir) {
    std::string line;
    int total = 0, failed = 0, seed = 0;
    int tc = 0, idx = 4;
    std::string raw_in;
    std::string tsv_rules;
    std::vector<t::Item> cands;
    std::vector<std::pair<std::string, std::string>> expected;

    auto flush_case = [&]() {
        if (tc == 0) return;
        ++total;
        t::FakeToolHost h;
        std::string ud = scratch_dir + "/cwd_" + std::to_string(tc);
        std::filesystem::remove_all(ud);
        std::filesystem::create_directories(ud + "/suzu");
        {
            std::ofstream ofs(ud + "/suzu/cold_word_drop.tsv", std::ios::binary | std::ios::trunc);
            ofs << tsv_rules;
        }
        h.s.ud = ud;
        h.s.cfg.v["cold_word_reduce/idx"] = std::to_string(idx);

        auto f = suzu::addons::make_filter("cold_word_drop.filter");
        f->configure(h);
        auto out = t::run_filter(*f, t::Input(raw_in), std::move(cands), 1000);

        bool ok = (out.size() == expected.size());
        if (ok) {
            for (size_t i = 0; i < out.size(); ++i) {
                if (out[i].cand.text != expected[i].first || out[i].cand.comment != expected[i].second) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) {
            ++failed;
            if (failed <= 5) {
                std::fprintf(stderr, "DIFF FAIL [cold_word_drop] seed=%d case=%d: got=%zu exp=%zu\n",
                             seed, tc, out.size(), expected.size());
            }
        }
        std::filesystem::remove_all(ud);
    };

    while (std::getline(std::cin, line)) {
        auto f = split_tab(line);
        if (f.empty()) continue;
        if (f[0] == "META" && f.size() >= 4) {
            seed = std::stoi(f[3]);
        } else if (f[0] == "CASE" && f.size() >= 4) {
            tc = std::stoi(f[1]);
            raw_in = unhex(f[2]);
            idx = std::stoi(f[3].substr(4));
            tsv_rules.clear();
            cands.clear();
            expected.clear();
        } else if (f[0] == "RULE") {
            if (f[1] == "drop" && f.size() >= 3) {
                tsv_rules += "drop\t" + unhex(f[2]) + "\n";
            } else if ((f[1] == "hide" || f[1] == "reduce") && f.size() >= 4) {
                tsv_rules += f[1] + "\t" + unhex(f[2]) + "\t" + unhex(f[3]) + "\n";
            }
        } else if (f[0] == "CAND" && f.size() >= 5) {
            auto it = t::item(unhex(f[1]), unhex(f[2]), unhex(f[4]));
            it.cand.comment = unhex(f[3]);
            cands.push_back(std::move(it));
        } else if (f[0] == "OUT" && f.size() >= 3) {
            expected.emplace_back(unhex(f[1]), unhex(f[2]));
        } else if (f[0] == "END") {
            flush_case();
            tc = 0;
        }
    }
    std::printf("[diff] cold_word_drop: %d cases, %d failed (seed=%d)\n", total, failed, seed);
    return failed == 0 ? 0 : 1;
}

int run_corrector_diff() {
    std::string line;
    int total = 0, failed = 0, seed = 0, tc = 0;
    std::string raw_in, delim, style;
    bool keep = false;
    std::vector<t::Item> cands;
    std::vector<std::pair<std::string, std::string>> expected;

    auto flush_case = [&]() {
        if (tc == 0) return;
        ++total;
        t::FakeToolHost h;
        h.s.cfg.v["translator/keep_comments"] = keep ? "true" : "false";
        h.s.cfg.v["speller/delimiter"] = delim;
        h.s.cfg.v["corrector"] = style;
        auto f = suzu::addons::make_filter("corrector");
        f->configure(h);
        auto out = t::run_filter(*f, t::Input(raw_in), std::move(cands), 1000);
        bool ok = (out.size() == expected.size());
        if (ok) {
            for (size_t i = 0; i < out.size(); ++i) {
                if (out[i].cand.text != expected[i].first || out[i].cand.comment != expected[i].second) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) {
            ++failed;
            if (failed <= 5) {
                std::fprintf(stderr, "DIFF FAIL [corrector] seed=%d case=%d\n", seed, tc);
            }
        }
    };

    while (std::getline(std::cin, line)) {
        auto f = split_tab(line);
        if (f.empty()) continue;
        if (f[0] == "META" && f.size() >= 4) seed = std::stoi(f[3]);
        else if (f[0] == "CASE" && f.size() >= 6) {
            tc = std::stoi(f[1]);
            raw_in = unhex(f[2]);
            keep = (f[3] == "keep=1");
            delim = unhex(f[4].substr(6));
            style = unhex(f[5].substr(6));
            cands.clear();
            expected.clear();
        } else if (f[0] == "CAND" && f.size() >= 5) {
            auto it = t::item(unhex(f[1]), unhex(f[2]), unhex(f[4]));
            it.cand.comment = unhex(f[3]);
            cands.push_back(std::move(it));
        } else if (f[0] == "OUT" && f.size() >= 3) {
            expected.emplace_back(unhex(f[1]), unhex(f[2]));
        } else if (f[0] == "END") {
            flush_case();
            tc = 0;
        }
    }
    std::printf("[diff] corrector: %d cases, %d failed (seed=%d)\n", total, failed, seed);
    return failed == 0 ? 0 : 1;
}

int run_simple_filter_diff(const std::string & tool_name) {
    std::string line;
    int total = 0, failed = 0, seed = 0, tc = 0;
    std::string raw_in;
    std::vector<t::Item> cands;
    std::vector<std::pair<std::string, std::string>> expected;

    auto flush_case = [&]() {
        if (tc == 0) return;
        ++total;
        t::FakeToolHost h;
        auto f = suzu::addons::make_filter(tool_name);
        f->configure(h);
        auto out = t::run_filter(*f, t::Input(raw_in), std::move(cands), 1000);
        bool ok = (out.size() == expected.size());
        if (ok) {
            for (size_t i = 0; i < out.size(); ++i) {
                if (out[i].cand.text != expected[i].first || out[i].cand.comment != expected[i].second) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) {
            ++failed;
            if (failed <= 5) {
                std::fprintf(stderr, "DIFF FAIL [%s] seed=%d case=%d (in=%s): got=%zu exp=%zu\n",
                             tool_name.c_str(), seed, tc, raw_in.c_str(), out.size(), expected.size());
            }
        }
    };

    while (std::getline(std::cin, line)) {
        auto f = split_tab(line);
        if (f.empty()) continue;
        if (f[0] == "META" && f.size() >= 4) seed = std::stoi(f[3]);
        else if (f[0] == "CASE" && f.size() >= 3) {
            tc = std::stoi(f[1]);
            raw_in = unhex(f[2]);
            cands.clear();
            expected.clear();
        } else if (f[0] == "CAND" && f.size() >= 5) {
            auto it = t::item(unhex(f[1]), unhex(f[2]), unhex(f[4]));
            it.cand.comment = unhex(f[3]);
            cands.push_back(std::move(it));
        } else if (f[0] == "OUT" && f.size() >= 3) {
            expected.emplace_back(unhex(f[1]), unhex(f[2]));
        } else if (f[0] == "END") {
            flush_case();
            tc = 0;
        }
    }
    std::printf("[diff] %s: %d cases, %d failed (seed=%d)\n", tool_name.c_str(), total, failed, seed);
    return failed == 0 ? 0 : 1;
}

int run_pin_cand_diff() {
    std::string line;
    int total = 0, failed = 0, seed = 0, tc = 0;
    std::string raw_in;
    std::vector<t::Item> cands;
    std::vector<std::pair<std::string, std::string>> expected;

    t::FakeToolHost h;
    h.s.cfg.lists["pin_cand_filter"] = {
        "ta\t他 她 它",
        "hao\t好 号",
        "ni hao\t你好 拟好",
        "da zhuan\t大专",
        "da z\t打字",
        "l\t了 > 啦 喽",
    };
    auto f = suzu::addons::make_filter("pin_cand_filter");
    f->configure(h);

    auto flush_case = [&]() {
        if (tc == 0) return;
        ++total;
        auto out = t::run_filter(*f, t::Input(raw_in), std::move(cands), 1000);
        bool ok = (out.size() == expected.size());
        if (ok) {
            for (size_t i = 0; i < out.size(); ++i) {
                if (out[i].cand.text != expected[i].first) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) {
            ++failed;
            if (failed <= 5) {
                std::fprintf(stderr, "DIFF FAIL [pin_cand_filter] seed=%d case=%d (in=%s): got=%zu exp=%zu\n",
                             seed, tc, raw_in.c_str(), out.size(), expected.size());
            }
        }
    };

    while (std::getline(std::cin, line)) {
        auto fs = split_tab(line);
        if (fs.empty()) continue;
        if (fs[0] == "META" && fs.size() >= 4) seed = std::stoi(fs[3]);
        else if (fs[0] == "CASE" && fs.size() >= 3) {
            tc = std::stoi(fs[1]);
            raw_in = unhex(fs[2]);
            cands.clear();
            expected.clear();
        } else if (fs[0] == "CAND" && fs.size() >= 5) {
            auto it = t::item(unhex(fs[1]), unhex(fs[2]), unhex(fs[4]));
            it.cand.comment = unhex(fs[3]);
            cands.push_back(std::move(it));
        } else if (fs[0] == "OUT" && fs.size() >= 3) {
            expected.emplace_back(unhex(fs[1]), unhex(fs[2]));
        } else if (fs[0] == "END") {
            flush_case();
            tc = 0;
        }
    }
    std::printf("[diff] pin_cand_filter: %d cases, %d failed (seed=%d)\n", total, failed, seed);
    return failed == 0 ? 0 : 1;
}

int run_model_badge_diff(const std::string & scratch) {
    std::string line;
    int total = 0, failed = 0, seed = 0, tc = 0;
    bool enabled = false;
    std::string raw_in, badge;
    std::vector<t::Item> cands;
    std::vector<std::pair<std::string, std::string>> expected;

    std::string dir_on = scratch + "/mb_on";
    std::string dir_off = scratch + "/mb_off";
    std::filesystem::create_directories(dir_on);
    std::filesystem::create_directories(dir_off);
    {
        std::ofstream ofs(dir_on + "/wanxiang-lts-zh-hans.gram");
        ofs << "x";
    }

    auto flush_case = [&]() {
        if (tc == 0) return;
        ++total;
        t::FakeToolHost h;
        h.s.ud = enabled ? dir_on : dir_off;
        h.s.cfg.v["model_badge_filter/badge"] = badge;
        auto f = suzu::addons::make_filter("model_badge_filter");
        f->configure(h);
        auto out = t::run_filter(*f, t::Input(raw_in), std::move(cands), 1000);
        bool ok = (out.size() == expected.size());
        if (ok) {
            for (size_t i = 0; i < out.size(); ++i) {
                if (out[i].cand.text != expected[i].first || out[i].cand.comment != expected[i].second) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) ++failed;
    };

    while (std::getline(std::cin, line)) {
        auto fs = split_tab(line);
        if (fs.empty()) continue;
        if (fs[0] == "META" && fs.size() >= 4) seed = std::stoi(fs[3]);
        else if (fs[0] == "CASE" && fs.size() >= 5) {
            tc = std::stoi(fs[1]);
            raw_in = unhex(fs[2]);
            enabled = (fs[3] == "enabled=1");
            badge = unhex(fs[4].substr(6));
            cands.clear();
            expected.clear();
        } else if (fs[0] == "CAND" && fs.size() >= 5) {
            auto it = t::item(unhex(fs[1]), unhex(fs[2]), unhex(fs[4]));
            it.cand.comment = unhex(fs[3]);
            cands.push_back(std::move(it));
        } else if (fs[0] == "OUT" && fs.size() >= 3) {
            expected.emplace_back(unhex(fs[1]), unhex(fs[2]));
        } else if (fs[0] == "END") {
            flush_case();
            tc = 0;
        }
    }
    std::printf("[diff] model_badge_filter: %d cases, %d failed (seed=%d)\n", total, failed, seed);
    return failed == 0 ? 0 : 1;
}

int run_emoji_defer_diff() {
    std::string line;
    int total = 0, failed = 0, seed = 0, tc = 0, ps = 5;
    std::string raw_in;
    std::vector<t::Item> cands;
    std::vector<std::pair<std::string, std::string>> expected;

    auto flush_case = [&]() {
        if (tc == 0) return;
        ++total;
        t::FakeToolHost h;
        h.s.cfg.v["menu/page_size"] = std::to_string(ps);
        auto f = suzu::addons::make_filter("emoji_defer_filter");
        f->configure(h);
        auto out = t::run_filter(*f, t::Input(raw_in), std::move(cands), 1000);
        bool ok = (out.size() == expected.size());
        if (ok) {
            for (size_t i = 0; i < out.size(); ++i) {
                if (out[i].cand.text != expected[i].first) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) {
            ++failed;
            if (failed <= 5) {
                std::fprintf(stderr, "DIFF FAIL [emoji_defer_filter] seed=%d case=%d\n", seed, tc);
            }
        }
    };

    while (std::getline(std::cin, line)) {
        auto fs = split_tab(line);
        if (fs.empty()) continue;
        if (fs[0] == "META" && fs.size() >= 4) seed = std::stoi(fs[3]);
        else if (fs[0] == "CASE" && fs.size() >= 4) {
            tc = std::stoi(fs[1]);
            raw_in = unhex(fs[2]);
            ps = std::stoi(fs[3].substr(3));
            cands.clear();
            expected.clear();
        } else if (fs[0] == "CAND" && fs.size() >= 5) {
            auto it = t::item(unhex(fs[1]), unhex(fs[2]), unhex(fs[4]));
            it.cand.comment = unhex(fs[3]);
            cands.push_back(std::move(it));
        } else if (fs[0] == "OUT" && fs.size() >= 3) {
            expected.emplace_back(unhex(fs[1]), unhex(fs[2]));
        } else if (fs[0] == "END") {
            flush_case();
            tc = 0;
        }
    }
    std::printf("[diff] emoji_defer_filter: %d cases, %d failed (seed=%d)\n", total, failed, seed);
    return failed == 0 ? 0 : 1;
}

int run_long_word_diff() {
    std::string line;
    int total = 0, failed = 0, seed = 0, tc = 0, cnt = 2, idx = 4;
    std::string raw_in;
    std::vector<t::Item> cands;
    std::vector<std::pair<std::string, std::string>> expected;

    auto flush_case = [&]() {
        if (tc == 0) return;
        ++total;
        t::FakeToolHost h;
        h.s.cfg.v["long_word_filter/count"] = std::to_string(cnt);
        h.s.cfg.v["long_word_filter/idx"] = std::to_string(idx);
        auto f = suzu::addons::make_filter("long_word_filter");
        f->configure(h);
        auto out = t::run_filter(*f, t::Input(raw_in), std::move(cands), 1000);
        bool ok = (out.size() == expected.size());
        if (ok) {
            for (size_t i = 0; i < out.size(); ++i) {
                if (out[i].cand.text != expected[i].first) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) {
            ++failed;
            if (failed <= 5) std::fprintf(stderr, "DIFF FAIL [long_word_filter] seed=%d case=%d\n", seed, tc);
        }
    };

    while (std::getline(std::cin, line)) {
        auto fs = split_tab(line);
        if (fs.empty()) continue;
        if (fs[0] == "META" && fs.size() >= 4) seed = std::stoi(fs[3]);
        else if (fs[0] == "CASE" && fs.size() >= 5) {
            tc = std::stoi(fs[1]);
            raw_in = unhex(fs[2]);
            cnt = std::stoi(fs[3].substr(4));
            idx = std::stoi(fs[4].substr(4));
            cands.clear();
            expected.clear();
        } else if (fs[0] == "CAND" && fs.size() >= 5) {
            auto it = t::item(unhex(fs[1]), unhex(fs[2]), unhex(fs[4]));
            it.cand.comment = unhex(fs[3]);
            cands.push_back(std::move(it));
        } else if (fs[0] == "OUT" && fs.size() >= 3) {
            expected.emplace_back(unhex(fs[1]), unhex(fs[2]));
        } else if (fs[0] == "END") {
            flush_case();
            tc = 0;
        }
    }
    std::printf("[diff] long_word_filter: %d cases, %d failed (seed=%d)\n", total, failed, seed);
    return failed == 0 ? 0 : 1;
}

int run_reduce_english_diff() {
    std::string line;
    int total = 0, failed = 0, seed = 0, tc = 0, idx = 2;
    std::string raw_in, mode;
    std::vector<t::Item> cands;
    std::vector<std::pair<std::string, std::string>> expected;

    auto flush_case = [&]() {
        if (tc == 0) return;
        ++total;
        t::FakeToolHost h;
        h.s.cfg.v["reduce_english_filter/idx"] = std::to_string(idx);
        h.s.cfg.v["reduce_english_filter/mode"] = mode;
        h.s.cfg.lists["reduce_english_filter/words"] = {"foo"};
        auto f = suzu::addons::make_filter("reduce_english_filter");
        f->configure(h);
        auto out = t::run_filter(*f, t::Input(raw_in), std::move(cands), 1000);
        bool ok = (out.size() == expected.size());
        if (ok) {
            for (size_t i = 0; i < out.size(); ++i) {
                if (out[i].cand.text != expected[i].first) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) {
            ++failed;
            if (failed <= 5) std::fprintf(stderr, "DIFF FAIL [reduce_english_filter] seed=%d case=%d\n", seed, tc);
        }
    };

    while (std::getline(std::cin, line)) {
        auto fs = split_tab(line);
        if (fs.empty()) continue;
        if (fs[0] == "META" && fs.size() >= 4) seed = std::stoi(fs[3]);
        else if (fs[0] == "CASE" && fs.size() >= 5) {
            tc = std::stoi(fs[1]);
            raw_in = unhex(fs[2]);
            idx = std::stoi(fs[3].substr(4));
            mode = fs[4].substr(5);
            cands.clear();
            expected.clear();
        } else if (fs[0] == "CAND" && fs.size() >= 5) {
            auto it = t::item(unhex(fs[1]), unhex(fs[2]), unhex(fs[4]));
            it.cand.comment = unhex(fs[3]);
            cands.push_back(std::move(it));
        } else if (fs[0] == "OUT" && fs.size() >= 3) {
            expected.emplace_back(unhex(fs[1]), unhex(fs[2]));
        } else if (fs[0] == "END") {
            flush_case();
            tc = 0;
        }
    }
    std::printf("[diff] reduce_english_filter: %d cases, %d failed (seed=%d)\n", total, failed, seed);
    return failed == 0 ? 0 : 1;
}

int run_number_translator_diff() {
    std::string line;
    int total = 0, failed = 0, seed = 0, tc = 0;
    std::string raw_in;
    std::vector<std::pair<std::string, std::string>> expected;

    t::FakeToolHost h;
    h.s.cfg.v["recognizer/patterns/number"] = "^R[0-9]+[.]?[0-9]*";
    auto tr = suzu::addons::make_translator("number_translator");
    tr->configure(h);

    auto flush_case = [&]() {
        if (tc == 0) return;
        ++total;
        std::vector<t::Item> out;
        auto in = t::Input(raw_in);
        if (tr->accepts(in.view())) tr->translate(in.view(), out);
        bool ok = (out.size() == expected.size());
        if (ok) {
            for (size_t i = 0; i < out.size(); ++i) {
                if (out[i].cand.text != expected[i].first || out[i].cand.comment != expected[i].second) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) {
            ++failed;
            std::fprintf(stderr, "DIFF FAIL [number_translator] case=%d (in=%s)\n", tc, raw_in.c_str());
            for (size_t i = 0; i < std::max(out.size(), expected.size()); ++i) {
                std::fprintf(stderr, "  [%zu] got='%s' exp='%s'\n", i,
                             i < out.size() ? out[i].cand.text.c_str() : "<none>",
                             i < expected.size() ? expected[i].first.c_str() : "<none>");
            }
        }
    };

    while (std::getline(std::cin, line)) {
        auto fs = split_tab(line);
        if (fs.empty()) continue;
        if (fs[0] == "META" && fs.size() >= 4) seed = std::stoi(fs[3]);
        else if (fs[0] == "CASE" && fs.size() >= 3) {
            tc = std::stoi(fs[1]);
            raw_in = unhex(fs[2]);
            expected.clear();
        } else if (fs[0] == "OUT" && fs.size() >= 3) {
            expected.emplace_back(unhex(fs[1]), unhex(fs[2]));
        } else if (fs[0] == "END") {
            flush_case();
            tc = 0;
        }
    }
    std::printf("[diff] number_translator: %d cases, %d failed (seed=%d)\n", total, failed, seed);
    return failed == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: addons_diff <tool> <scratch_dir>\n");
        return 2;
    }
    std::string tool = argv[1];
    std::string scratch = argv[2];
    std::filesystem::create_directories(scratch);
    if (tool == "cold_word_drop") return run_cold_word_drop_diff(scratch);
    if (tool == "corrector") return run_corrector_diff();
    if (tool == "autocap_filter" || tool == "v_filter" || tool == "cn_en_spacer") return run_simple_filter_diff(tool);
    if (tool == "pin_cand_filter") return run_pin_cand_diff();
    if (tool == "model_badge_filter") return run_model_badge_diff(scratch);
    if (tool == "emoji_defer_filter") return run_emoji_defer_diff();
    if (tool == "long_word_filter") return run_long_word_diff();
    if (tool == "reduce_english_filter") return run_reduce_english_diff();
    if (tool == "number_translator") return run_number_translator_diff();
    std::fprintf(stderr, "Unknown tool: %s\n", tool.c_str());
    return 2;
}
