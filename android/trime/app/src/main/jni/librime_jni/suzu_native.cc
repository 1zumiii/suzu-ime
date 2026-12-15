#include "suzu_native.h"

#include <rime/key_event.h>

#include "frontend.h"
#include "logic/formula_variants.h"
#include "native/session.h"

namespace suzu_jni {
namespace {

using suzu::input::SnapshotData;
using suzu::input::native::NativeSession;

RimeApi* api() { return rime_get_api(); }

struct State {
  RimeSessionId id = 0;
  std::string schema;
  bool checked = false;
  std::unique_ptr<NativeSession> native;
  // 只取组合、没取上屏文字时，Suzu 这次上屏的文字先存在这里，下次取上屏文字时一起交出
  std::string stashed_commit;
};

State& state() {
  static State s;
  return s;
}

int utf16_length(const std::string& s) {
  int n = 0;
  for (unsigned char b : s) {
    if ((b & 0xC0) == 0x80) continue;
    n += b >= 0xF0 ? 2 : 1;
  }
  return n;
}

// 本会话的原生管线。Rime 会话换了或换了方案时重新创建
NativeSession* native_for(RimeSessionId id) {
  State& s = state();
  if (id == 0) return nullptr;
  char schema[128] = {0};
  if (!api()->get_current_schema(id, schema, sizeof schema)) schema[0] = 0;
  if (!s.checked || s.id != id || s.schema != schema) {
    s.native.reset();
    s.stashed_commit.clear();
    s.native = NativeSession::create(static_cast<uintptr_t>(id));
    s.id = id;
    s.schema = schema;
    s.checked = true;
  }
  return s.native.get();
}

// 读一次 Rime 的输出，再按 Suzu 的列表改写。want_commit 为假时不取走 Rime 的上屏文字
void capture(RimeSessionId id, bool want_commit, bool include_menu, CommitProto* out_commit,
             ContextProto* out_context) {
  State& st = state();
  NativeSession* n = native_for(id);
  if (n) n->after_rime();

  std::optional<std::string> rime_commit;
  if (want_commit) {
    RIME_STRUCT(RimeCommit, c)
    if (api()->get_commit(id, &c)) {
      if (c.text) rime_commit = c.text;
      api()->free_commit(&c);
    }
  }

  ContextProto ctx;
  {
    RIME_STRUCT(RimeContext, data)
    if (api()->get_context(id, &data)) {
      const char* input = api()->get_input(id);
      ctx = ContextProto(&data, input ? input : "", static_cast<int>(api()->get_caret_pos(id)), include_menu);
      api()->free_context(&data);
    }
  }

  if (!n) {
    if (out_commit) out_commit->text = rime_commit;
    if (out_context) *out_context = std::move(ctx);
    return;
  }

  SnapshotData d;
  d.commit_text = rime_commit;
  {
    RIME_STRUCT(RimeStatus, status)
    if (api()->get_status(id, &status)) {
      d.composing = status.is_composing;
      api()->free_status(&status);
    }
  }
  auto& comp = ctx.composition;
  d.preedit = comp.preedit.value_or("");
  d.preedit_caret = comp.cursorPos;
  d.preedit_sel_start = comp.selStart;
  d.preedit_sel_end = comp.selEnd;
  d.commit_preview = comp.commitTextPreview;
  n->fill_snapshot(d);

  if (d.commit_text) {
    if (want_commit) {
      d.commit_text = st.stashed_commit + *d.commit_text;
      st.stashed_commit.clear();
    } else {
      st.stashed_commit += *d.commit_text;
    }
  } else if (want_commit && !st.stashed_commit.empty()) {
    d.commit_text = std::move(st.stashed_commit);
    st.stashed_commit.clear();
  }
  if (out_commit) out_commit->text = d.commit_text;

  if (!out_context) return;
  if (!d.preedit.empty() || comp.preedit) {
    comp.preedit = d.preedit;
    comp.length = utf16_length(d.preedit);
    comp.cursorPos = d.preedit_caret;
    comp.selStart = d.preedit_sel_start;
    comp.selEnd = d.preedit_sel_end;
    comp.commitTextPreview = d.commit_preview;
  }
  if (!d.composing) {
    comp = CompositionProto();
    ctx.menu = MenuProto();
  } else if (include_menu && n->active()) {
    MenuProto m;
    m.pageSize = static_cast<int>(d.page_size);
    m.pageNumber = static_cast<int>(d.page_no);
    m.isLastPage = d.is_last_page;
    m.highlightedCandidateIndex = d.highlighted < 0 ? 0 : d.highlighted;
    m.selectKeys = ctx.menu.selectKeys;
    for (auto& c : d.candidates) {
      CandidateProto p;
      p.text = c.text;
      p.comment = c.comment.value_or("");
      p.label = c.label.value_or("");
      m.selectLabels.push_back(p.label);
      m.candidates.push_back(std::move(p));
    }
    ctx.menu = std::move(m);
  }
  *out_context = std::move(ctx);
}

bool process_key_inner(RimeSessionId id, int keycode, int mask) {
  NativeSession* n = native_for(id);
  if (!n) return api()->process_key(id, keycode, mask);
  n->after_rime();  // 会话刚建或上次之后 Rime 有变化时先对齐列表，拦截的键要按它选
  const std::optional<bool> pre = n->before_key(keycode, mask);
  return pre ? *pre : api()->process_key(id, keycode, mask) != False;
}

}  // namespace

void register_components() { suzu::input::native::register_rime_components(); }

void global_init(const std::string& user_dir) { suzu::input::native::native_global_init(user_dir); }

void drop() {
  State& s = state();
  s.native.reset();
  s.checked = false;
  s.id = 0;
  s.stashed_commit.clear();
}

bool process_key(RimeSessionId id, int keycode, int mask) { return process_key_inner(id, keycode, mask); }

// 与 librime 的 RimeSimulateKeySequence 相同，只是每个键都走 Suzu 的按键路由
bool simulate_key_sequence(RimeSessionId id, const std::string& sequence) {
  if (!native_for(id)) return api()->simulate_key_sequence(id, sequence.c_str());
  rime::KeySequence keys;
  if (!keys.Parse(sequence)) return false;
  for (const rime::KeyEvent& key : keys) process_key_inner(id, key.keycode(), key.modifier());
  return true;
}

bool select_candidate(RimeSessionId id, size_t index, bool global) {
  NativeSession* n = native_for(id);
  if (!n) {
    return global ? api()->select_candidate(id, index) : api()->select_candidate_on_current_page(id, index);
  }
  n->after_rime();
  return global ? n->select_at(index) : n->select_on_page(index);
}

bool delete_candidate(RimeSessionId id, size_t index, bool global) {
  NativeSession* n = native_for(id);
  if (!n) {
    return global ? api()->delete_candidate(id, index) : api()->delete_candidate_on_current_page(id, index);
  }
  n->after_rime();
  return global ? n->forget_at(index) : n->forget_on_page(index);
}

bool candidate_action(RimeSessionId id, size_t index, const std::string& action) {
  NativeSession* n = native_for(id);
  if (!n) return false;
  n->after_rime();
  return n->act_at(index, action);
}

bool change_page(RimeSessionId id, bool backward) {
  NativeSession* n = native_for(id);
  if (!n) return api()->change_page(id, backward);
  n->after_rime();
  return n->change_page(backward);
}

std::unique_ptr<CommitProto> commit(RimeSessionId id) {
  auto p = std::make_unique<CommitProto>();
  capture(id, true, false, p.get(), nullptr);
  return p;
}

std::unique_ptr<ContextProto> context(RimeSessionId id, bool include_menu) {
  auto p = std::make_unique<ContextProto>();
  capture(id, false, include_menu, nullptr, p.get());
  return p;
}

std::vector<CandidateProto> candidates(RimeSessionId id, int start, int limit) {
  std::vector<CandidateProto> result;
  if (start < 0 || limit <= 0) return result;
  NativeSession* n = native_for(id);
  if (n) {
    n->after_rime();
    if (n->active()) {
      for (auto& c : n->candidates(static_cast<size_t>(start), static_cast<size_t>(limit))) {
        CandidateProto p;
        p.text = std::move(c.text);
        p.comment = std::move(c.comment);
        result.push_back(std::move(p));
      }
      return result;
    }
  }
  result.reserve(limit);
  RimeCandidateListIterator iter{};
  if (api()->candidate_list_from_index(id, &iter, start)) {
    int count = 0;
    while (api()->candidate_list_next(&iter)) {
      if (count >= limit) break;
      result.emplace_back(iter.candidate);
      ++count;
    }
    api()->candidate_list_end(&iter);
  }
  return result;
}

std::tuple<int, int, std::vector<CandidateProto>> bulk_candidates(RimeSessionId id, int limit) {
  auto list = candidates(id, 0, limit);
  // -1 表示还不知道一共有多少个候选
  const int size = static_cast<int>(list.size()) < limit ? static_cast<int>(list.size()) : -1;
  NativeSession* n = native_for(id);
  const int highlighted = n && n->active() ? static_cast<int>(n->highlighted())
                                           : static_cast<int>(rime_get_highlighted_candidate_index(id));
  return std::make_tuple(size, highlighted, std::move(list));
}

bool untouched(RimeSessionId id) {
  NativeSession* n = native_for(id);
  return !n || n->untouched();
}

int64_t compose_generation(RimeSessionId id) {
  NativeSession* n = native_for(id);
  return n ? static_cast<int64_t>(n->compose_generation()) : 0;
}

std::string validate_formula_yaml(const std::string& yaml) {
  return suzu::logic::formula_validate_json(yaml);
}

}  // namespace suzu_jni
