#include "sync/folder_state.h"

#include <cstdlib>
#include <sstream>

namespace suzu::input::sync::folder {

namespace {

constexpr char kHeader[] = "suzu-offline-sync 1";

std::string clean(const std::string & s) {
    std::string o;
    for (char c : s) o += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
    return o;
}

std::string line(const std::vector<std::string> & v) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) s += (i ? "\t" : "") + clean(v[i]);
    return s + "\n";
}

std::vector<std::string> split(const std::string & s, char sep) {
    std::vector<std::string> out;
    for (size_t at = 0;;) {
        const size_t end = s.find(sep, at);
        out.push_back(s.substr(at, end == std::string::npos ? end : end - at));
        if (end == std::string::npos) return out;
        at = end + 1;
    }
}

std::string b(bool v) { return v ? "1" : "0"; }
uint64_t u64(const std::string & s) { return std::strtoull(s.c_str(), nullptr, 10); }

std::string space_lines(const char * role, const Space & s) {
    std::string marks;
    for (const auto & m : s.markers) marks += (marks.empty() ? "" : ",") + m;
    std::string out = line({"space", role, s.code, s.slot, std::to_string(s.seq), s.confirmed, b(s.marked), marks});
    for (const auto & [slot, r] : s.slots) {
        std::vector<std::string> v{"slot", slot, std::to_string(r.seq), r.hash, r.trouble, r.device, r.name, r.platform,
                                   std::to_string(r.time_ms), std::to_string(r.words_tick), b(r.carried)};
        v.insert(v.end(), r.have.begin(), r.have.end());
        v.insert(v.end(), r.merged.begin(), r.merged.end());
        out += line(v);
    }
    return out;
}

}  // namespace

Loaded load_state(const fs::path & file, FolderState * out) {
    std::error_code ec;
    if (!fs::exists(file, ec)) return ec ? Loaded::Broken : Loaded::None;
    std::string text;
    if (!read_file(file, &text)) return Loaded::Broken;
    FolderState s;
    Space * space = nullptr;
    bool head = false, end = false;
    std::istringstream in(text);
    for (std::string l; std::getline(in, l);) {
        if (!head) {
            if (l != kHeader) return Loaded::Broken;
            head = true;
            continue;
        }
        const auto c = split(l, '\t');
        const std::string & k = c[0];
        const auto sums = [&](size_t at, PartSums * to) { for (size_t i = 0; i < kParts; i++) (*to)[i] = c[at + i]; };
        if (k == "end") end = true;
        else if (k == "on" && c.size() == 1 + kParts) for (size_t i = 0; i < kParts; i++) s.on[i] = c[1 + i] == "1";
        else if (k == "base" && c.size() == 1 + kParts) sums(1, &s.base);
        else if (k == "next_base" && c.size() == 1 + kParts) sums(1, &s.next_base);
        else if (k == "status" && c.size() == 9) {
            s.dirty = c[1] == "1";
            s.moved = c[2] == "1";
            s.moved_by = c[3];
            s.uploaded = c[4];
            s.last_check_ms = static_cast<int64_t>(u64(c[5]));
            s.last_upload_ms = static_cast<int64_t>(u64(c[6]));
            s.error = c[7];
            s.next_force = c[8] == "1";
        } else if (k == "space" && c.size() == 8) {
            Space v;
            v.code = c[2];
            v.slot = c[3];
            v.seq = u64(c[4]);
            v.confirmed = c[5];
            v.marked = c[6] == "1";
            if (!c[7].empty()) v.markers = split(c[7], ',');
            if (!derive_space(v.code, &v.key)) return Loaded::Broken;
            if (c[1] == "cur") space = &s.cur.emplace(std::move(v));
            else if (c[1] == "next") space = &s.next.emplace(std::move(v));
            else space = &s.old.emplace_back(std::move(v));
        } else if (k == "slot" && c.size() == 11 + 2 * kParts && space) {
            SlotRecord & r = space->slots[c[1]];
            r.seq = u64(c[2]);
            r.hash = c[3];
            r.trouble = c[4];
            r.device = c[5];
            r.name = c[6];
            r.platform = c[7];
            r.time_ms = static_cast<int64_t>(u64(c[8]));
            r.words_tick = u64(c[9]);
            r.carried = c[10] == "1";
            sums(11, &r.have);
            sums(11 + kParts, &r.merged);
        }
    }
    if (!end) return Loaded::Broken;
    *out = std::move(s);
    return Loaded::Ok;
}

bool save_state(const fs::path & file, const FolderState & s) {
    const auto sums = [](const char * name, const PartSums & v) { return line({name, v[0], v[1], v[2], v[3]}); };
    std::string t = std::string(kHeader) + "\n" + line({"on", b(s.on[0]), b(s.on[1]), b(s.on[2]), b(s.on[3])}) + sums("base", s.base) +
                    sums("next_base", s.next_base) +
                    line({"status", b(s.dirty), b(s.moved), s.moved_by, s.uploaded, std::to_string(s.last_check_ms),
                          std::to_string(s.last_upload_ms), s.error, b(s.next_force)});
    if (s.cur) t += space_lines("cur", *s.cur);
    if (s.next) t += space_lines("next", *s.next);
    for (const auto & o : s.old) t += space_lines("old", o);
    return write_file(file, t + "end\n", true);
}

bool remember_slot(const fs::path & file, const Space & s) {
    constexpr size_t kKept = 8;
    std::string text, marks;
    read_file(file, &text);
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string l; std::getline(in, l);)
        if (split(l, '\t')[0] != s.key.id) lines.push_back(l + "\n");
    for (const auto & m : s.markers) marks += (marks.empty() ? "" : ",") + m;
    lines.push_back(line({s.key.id, s.slot, std::to_string(s.seq), s.confirmed, marks}));
    text.clear();
    for (size_t i = lines.size() > kKept ? lines.size() - kKept : 0; i < lines.size(); i++) text += lines[i];
    return write_file(file, text, true);
}

void recall_slot(const fs::path & file, Space * s) {
    std::string text;
    if (!read_file(file, &text)) return;
    std::istringstream in(text);
    for (std::string l; std::getline(in, l);) {
        const auto c = split(l, '\t');
        if (c.size() != 5 || c[0] != s->key.id || !parse_bundle_name(bundle_name(c[0], c[1]), nullptr, nullptr)) continue;
        s->slot = c[1];
        s->seq = u64(c[2]);
        s->confirmed = c[3];
        s->markers = c[4].empty() ? std::vector<std::string>() : split(c[4], ',');
    }
}

std::string hash(const std::string & data) { return to_hex(blake2b(data, 16)); }

std::string random_id() {
    std::string raw(8, '\0');
    return random_bytes(&raw[0], raw.size()) ? to_hex(raw) : std::string();
}

}  // namespace suzu::input::sync::folder
