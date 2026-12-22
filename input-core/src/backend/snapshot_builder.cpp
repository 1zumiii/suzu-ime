#include "backend/snapshot_builder.h"

#include <cstdlib>
#include <cstring>

namespace suzu::input {

namespace {

constexpr size_t align_up(size_t n, size_t a) { return (n + a - 1) / a * a; }

// 把字符串依次写进尾部的字符区，返回指向副本的指针
class StringArena {
public:
    explicit StringArena(char * p) : p_(p) {}
    const char * put(const std::string & s) {
        char * dst = p_;
        std::memcpy(dst, s.data(), s.size());
        dst[s.size()] = '\0';
        p_ += s.size() + 1;
        return dst;
    }
    const char * put(const std::optional<std::string> & s) { return s ? put(*s) : nullptr; }

private:
    char * p_;
};

size_t str_bytes(const std::string & s) { return s.size() + 1; }
size_t str_bytes(const std::optional<std::string> & s) { return s ? s->size() + 1 : 0; }

}  // namespace

uint32_t diff_changes(const SnapshotData * prev, const SnapshotData & cur) {
    uint32_t c = cur.commit_text ? SUZU_CHANGED_COMMIT : 0u;
    if (!prev) return c | SUZU_CHANGED_PREEDIT | SUZU_CHANGED_CANDIDATES | SUZU_CHANGED_STATUS;
    if (prev->preedit != cur.preedit || prev->preedit_caret != cur.preedit_caret ||
        prev->preedit_sel_start != cur.preedit_sel_start || prev->preedit_sel_end != cur.preedit_sel_end ||
        prev->commit_preview != cur.commit_preview || prev->raw_input != cur.raw_input) {
        c |= SUZU_CHANGED_PREEDIT;
    }
    if (prev->candidates != cur.candidates || prev->highlighted != cur.highlighted ||
        prev->page_size != cur.page_size || prev->page_no != cur.page_no || prev->is_last_page != cur.is_last_page) {
        c |= SUZU_CHANGED_CANDIDATES;
    }
    if (prev->schema_id != cur.schema_id || prev->schema_name != cur.schema_name ||
        prev->composing != cur.composing || prev->ascii_mode != cur.ascii_mode ||
        prev->full_shape != cur.full_shape || prev->simplified != cur.simplified ||
        prev->ascii_punct != cur.ascii_punct || prev->ai_state != cur.ai_state) {
        c |= SUZU_CHANGED_STATUS;
    }
    return c;
}

const SuzuSnapshot * build_snapshot(const SnapshotData & d, uint64_t serial, uint32_t changed) {
    const size_t head = align_up(sizeof(SuzuSnapshot), alignof(SuzuCandidate));
    const size_t cands = d.candidates.size() * sizeof(SuzuCandidate);
    size_t strings = str_bytes(d.commit_text) + str_bytes(d.preedit) + str_bytes(d.commit_preview) +
                     str_bytes(d.schema_id) + str_bytes(d.schema_name) + str_bytes(d.raw_input);
    for (const auto & c : d.candidates) strings += str_bytes(c.text) + str_bytes(c.comment) + str_bytes(c.label);

    auto * block = static_cast<char *>(std::malloc(head + cands + strings));
    if (!block) return nullptr;

    auto * snap = reinterpret_cast<SuzuSnapshot *>(block);
    std::memset(snap, 0, sizeof(SuzuSnapshot));
    auto * cand_out = reinterpret_cast<SuzuCandidate *>(block + head);
    StringArena arena(block + head + cands);

    snap->struct_size = sizeof(SuzuSnapshot);
    snap->serial = serial;
    snap->changed = changed;
    snap->handled = d.handled;
    snap->commit_text = arena.put(d.commit_text);
    snap->preedit = arena.put(d.preedit);
    snap->preedit_caret = d.preedit_caret;
    snap->preedit_sel_start = d.preedit_sel_start;
    snap->preedit_sel_end = d.preedit_sel_end;
    snap->commit_preview = arena.put(d.commit_preview);

    for (size_t i = 0; i < d.candidates.size(); ++i) {
        const auto & c = d.candidates[i];
        cand_out[i].text = arena.put(c.text);
        cand_out[i].comment = arena.put(c.comment);
        cand_out[i].label = arena.put(c.label);
        cand_out[i].flags = c.flags;
    }
    snap->candidates = d.candidates.empty() ? nullptr : cand_out;
    snap->candidate_count = static_cast<uint32_t>(d.candidates.size());
    snap->highlighted = d.candidates.empty() ? -1 : d.highlighted;
    snap->page_size = d.page_size;
    snap->page_no = d.page_no;
    snap->is_last_page = d.is_last_page;

    snap->schema_id = arena.put(d.schema_id);
    snap->schema_name = arena.put(d.schema_name);
    snap->composing = d.composing;
    snap->ascii_mode = d.ascii_mode;
    snap->full_shape = d.full_shape;
    snap->simplified = d.simplified;
    snap->ascii_punct = d.ascii_punct;
    snap->ai_state = d.ai_state;
    snap->raw_input = arena.put(d.raw_input);
    snap->page_token = d.page_token;
    snap->commit_id = d.commit_id;
    return snap;
}

}  // namespace suzu::input
