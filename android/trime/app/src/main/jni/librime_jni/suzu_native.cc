// rime_cxx.h 间接包含 core/logic/json.h（含 Kind::Bool），必须在包含 rime_api.h 的 suzu_native.h 之前引入
#include "native/rime_cxx.h"
#include "suzu_native.h"

#include <rime/key_event.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <unordered_map>

#include "addons/cold_word_drop.h"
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
  release_deleted_words_state();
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

void host_edit(RimeSessionId id, int kind, int count) {
  NativeSession* n = native_for(id);
  if (n) n->host_edit(kind, count);
}

std::string validate_formula_yaml(const std::string& yaml) {
  return suzu::logic::formula_validate_json(yaml);
}

namespace {

struct DeletedDictCache {
  std::string dict;
  std::string tick;
  bool readonly = false;
  bool readable = false;
  std::vector<suzu::input::native::DeletedWordEntry> entries;
};

struct DeletedWordsCacheState {
  std::mutex scan_mu;
  std::unordered_map<std::string, DeletedDictCache> cache;
};

DeletedWordsCacheState& deleted_cache_state() {
  static DeletedWordsCacheState s;
  return s;
}

std::string json_quote(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 2);
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  out.push_back('"');
  return out;
}

std::string ascii_lower_collapse_spaces(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  bool in_space = true;
  for (unsigned char c : s) {
    if (c <= ' ') {
      if (!in_space) {
        out.push_back(' ');
        in_space = true;
      }
    } else if (c >= 'A' && c <= 'Z') {
      out.push_back(static_cast<char>(c - 'A' + 'a'));
      in_space = false;
    } else {
      out.push_back(static_cast<char>(c));
      in_space = false;
    }
  }
  if (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::string ascii_lower_compact(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) {
    if (c <= ' ') continue;
    if (c >= 'A' && c <= 'Z') {
      out.push_back(static_cast<char>(c - 'A' + 'a'));
    } else {
      out.push_back(static_cast<char>(c));
    }
  }
  return out;
}

std::string trim_spaces(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && static_cast<unsigned char>(s[a]) <= ' ') ++a;
  size_t b = s.size();
  while (b > a && static_cast<unsigned char>(s[b - 1]) <= ' ') --b;
  return s.substr(a, b - a);
}

std::vector<std::string> discover_user_dicts(const std::string& user_data_dir) {
  std::vector<std::string> dicts;
  if (user_data_dir.empty()) return dicts;
  std::error_code ec;
  const auto root = std::filesystem::u8path(user_data_dir);
  if (!std::filesystem::is_directory(root, ec) || ec) return dicts;
  constexpr const char* kSuffix = ".userdb";
  constexpr size_t kSuffixLen = 7;
  for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
    if (ec) break;
    if (!entry.is_directory(ec) || ec) continue;
    const std::string fname = entry.path().filename().u8string();
    if (fname.size() <= kSuffixLen || fname[0] == '.') continue;
    if (fname.compare(fname.size() - kSuffixLen, kSuffixLen, kSuffix) != 0) continue;
    const std::string name = fname.substr(0, fname.size() - kSuffixLen);
    if (name.empty() || name[0] == '.') continue;
    dicts.push_back(name);
  }
  std::sort(dicts.begin(), dicts.end());
  dicts.erase(std::unique(dicts.begin(), dicts.end()), dicts.end());
  return dicts;
}

int match_deleted_entry(const suzu::input::native::DeletedWordEntry& e,
                        const std::string& q_trim,
                        const std::string& q_lower,
                        const std::string& q_compact) {
  if (q_trim.empty()) return 0;
  const std::string text_lower = ascii_lower_collapse_spaces(e.text);
  const std::string code_lower = ascii_lower_collapse_spaces(e.code);
  const std::string code_compact = ascii_lower_compact(e.code);
  if (e.text == q_trim || text_lower == q_lower ||
      code_lower == q_lower || (!q_compact.empty() && code_compact == q_compact)) {
    return 0;
  }
  if (e.text.rfind(q_trim, 0) == 0 || text_lower.rfind(q_lower, 0) == 0 ||
      code_lower.rfind(q_lower, 0) == 0 ||
      (!q_compact.empty() && code_compact.rfind(q_compact, 0) == 0)) {
    return 1;
  }
  if (e.text.find(q_trim) != std::string::npos || text_lower.find(q_lower) != std::string::npos ||
      code_lower.find(q_lower) != std::string::npos ||
      (!q_compact.empty() && code_compact.find(q_compact) != std::string::npos)) {
    return 2;
  }
  return -1;
}

}  // namespace

void release_deleted_words_state() {
  suzu::input::native::release_idle_user_dict_handles(/*force=*/true);
  deleted_cache_state().cache.clear();
}

std::string deleted_words_list_json(const std::string& user_dir, const std::string& query, int offset, int limit) {
  if (api() && api()->is_maintenance_mode() != False) {
    return "{\"status\":3,\"error\":\"词库正在部署或同步中，请稍后再试\"}";
  }
  const int safe_offset = offset < 0 ? 0 : offset;
  const int safe_limit = limit <= 0 ? 200 : (limit > 1000 ? 1000 : limit);
  const std::vector<std::string> dict_names = discover_user_dicts(user_dir);

  auto& cache_state = deleted_cache_state();
  std::unordered_map<std::string, DeletedDictCache> next_cache;
  std::vector<DeletedDictCache> snapshots;
  snapshots.reserve(dict_names.size() + 1);

  auto maintaining = [] {
    RimeApi* a = api();
    return a && a->is_maintenance_mode() != False;
  };

  for (const std::string& dict : dict_names) {
    if (maintaining()) return "{\"status\":3,\"error\":\"词库正在部署或同步中，请稍后再试\"}";
    suzu::input::native::release_idle_user_dict_handles(/*force=*/false);
    const auto peek = suzu::input::native::peek_user_dict(user_dir, dict);
    if (!peek.exists) continue;
    auto it = cache_state.cache.find(dict);
    const bool reuse = it != cache_state.cache.end() && it->second.readable &&
                       (!peek.loaded || (it->second.tick == peek.tick && it->second.readonly == peek.readonly));
    if (reuse) {
      snapshots.push_back(it->second);
      next_cache[dict] = it->second;
      continue;
    }
    auto raw = suzu::input::native::scan_deleted_words_in_dict(user_dir, dict, cache_state.scan_mu, maintaining);
    if (raw.aborted) return "{\"status\":3,\"error\":\"词库正在部署或同步中，请稍后再试\"}";
    DeletedDictCache scanned;
    scanned.dict = std::move(raw.dict);
    scanned.tick = std::move(raw.tick);
    scanned.readonly = raw.readonly;
    scanned.readable = raw.readable;
    scanned.entries = std::move(raw.entries);
    snapshots.push_back(scanned);
    if (!scanned.tick.empty()) next_cache[dict] = std::move(scanned);
  }
  cache_state.cache = std::move(next_cache);

  // 合并强制删词（suzu/cold_word_drop.tsv 的 drop 行）
  {
    constexpr const char* kColdDropDict = "强制删词";
    constexpr const char* kColdDropRawCode = "__cold_drop__";
    const auto dropped = suzu::addons::list_cold_dropped_words(user_dir);
    if (!dropped.empty()) {
      DeletedDictCache cold;
      cold.dict = kColdDropDict;
      cold.readonly = false;
      cold.readable = true;
      cold.entries.reserve(dropped.size());
      for (const std::string& word : dropped) {
        cold.entries.push_back({kColdDropDict, "全局屏蔽", kColdDropRawCode, word});
      }
      snapshots.push_back(std::move(cold));
    }
  }

  const std::string q_trim = trim_spaces(query);
  const std::string q_lower = ascii_lower_collapse_spaces(q_trim);
  const std::string q_compact = ascii_lower_compact(q_trim);

  struct RankedItem {
    int rank = 0;
    const suzu::input::native::DeletedWordEntry* entry = nullptr;
    bool readonly = false;
  };
  std::vector<RankedItem> matched;
  size_t all_total = 0;
  bool any_readonly = false;
  bool any_writable = false;

  for (const auto& s : snapshots) {
    if (s.readonly || !s.readable) any_readonly = true;
    else any_writable = true;
    all_total += s.entries.size();
    for (const auto& e : s.entries) {
      const int r = match_deleted_entry(e, q_trim, q_lower, q_compact);
      if (r >= 0) matched.push_back({r, &e, s.readonly || !s.readable});
    }
  }

  std::sort(matched.begin(), matched.end(), [](const RankedItem& a, const RankedItem& b) {
    if (a.rank != b.rank) return a.rank < b.rank;
    if (a.entry->dict != b.entry->dict) return a.entry->dict < b.entry->dict;
    if (a.entry->code != b.entry->code) return a.entry->code < b.entry->code;
    return a.entry->text < b.entry->text;
  });

  const size_t total = matched.size();
  const size_t start = static_cast<size_t>(safe_offset) < total ? static_cast<size_t>(safe_offset) : total;
  const size_t end = std::min(total, start + static_cast<size_t>(safe_limit));
  const bool all_readonly = !snapshots.empty() && any_readonly && !any_writable;

  std::string out;
  out.reserve(256 + (end - start) * 96);
  out += "{\"status\":0,\"entries\":[";
  for (size_t i = start; i < end; ++i) {
    if (i > start) out += ',';
    const auto& e = *matched[i].entry;
    out += "{\"dict\":";
    out += json_quote(e.dict);
    out += ",\"code\":";
    out += json_quote(e.code);
    out += ",\"raw_code\":";
    out += json_quote(e.raw_code);
    out += ",\"text\":";
    out += json_quote(e.text);
    out += ",\"readonly\":";
    out += matched[i].readonly ? "true" : "false";
    out += '}';
  }
  out += "],\"total\":";
  out += std::to_string(total);
  out += ",\"all_total\":";
  out += std::to_string(all_total);
  out += ",\"offset\":";
  out += std::to_string(safe_offset);
  out += ",\"limit\":";
  out += std::to_string(safe_limit);
  out += ",\"readonly\":";
  out += all_readonly ? "true" : "false";
  out += ",\"any_readonly\":";
  out += any_readonly ? "true" : "false";
  out += ",\"dicts\":[";
  for (size_t i = 0; i < snapshots.size(); ++i) {
    if (i > 0) out += ',';
    const auto& s = snapshots[i];
    out += "{\"name\":";
    out += json_quote(s.dict);
    out += ",\"readonly\":";
    out += (s.readonly || !s.readable) ? "true" : "false";
    out += ",\"readable\":";
    out += s.readable ? "true" : "false";
    out += ",\"deleted_count\":";
    out += std::to_string(s.entries.size());
    out += '}';
  }
  out += "]}";
  return out;
}

std::string deleted_word_restore_json(const std::string& user_dir, const std::string& dict_name,
                                      const std::string& raw_code, const std::string& text) {
  if (dict_name.empty() || raw_code.empty() || text.empty()) {
    return "{\"status\":1,\"restored\":false,\"readonly\":false,\"error\":\"参数不完整\"}";
  }

  if (dict_name == "强制删词" && raw_code == "__cold_drop__") {
    const auto cr = suzu::addons::restore_cold_dropped_word(user_dir, text);
    if (cr == suzu::addons::ColdDropRestoreStatus::IoError) {
      return "{\"status\":5,\"restored\":false,\"readonly\":false,\"error\":\"写入强制删词表失败，已保留原记录\"}";
    }
    std::string j = "{\"status\":0,\"restored\":true,\"already_restored\":";
    j += (cr == suzu::addons::ColdDropRestoreStatus::AlreadyRestored) ? "true" : "false";
    j += ",\"dict\":\"强制删词\",\"code\":\"全局屏蔽\",\"text\":";
    j += json_quote(text);
    j += '}';
    return j;
  }

  if (api() && api()->is_maintenance_mode() != False) {
    return "{\"status\":3,\"restored\":false,\"readonly\":false,\"error\":\"词库正在部署或同步中，请稍后再试\"}";
  }

  suzu::input::native::release_idle_user_dict_handles(/*force=*/false);
  const auto r = suzu::input::native::restore_deleted_word(user_dir, dict_name, raw_code, text);
  deleted_cache_state().cache.erase(dict_name);

  auto make_err = [](int status, bool readonly, const std::string& msg) {
    std::string j = "{\"status\":";
    j += std::to_string(status);
    j += ",\"restored\":false,\"readonly\":";
    j += readonly ? "true" : "false";
    j += ",\"error\":";
    j += json_quote(msg);
    j += '}';
    return j;
  };

  switch (r.code) {
    case suzu::input::native::RestoreWordResult::Code::Ok:
    case suzu::input::native::RestoreWordResult::Code::AlreadyRestored: {
      std::string j = "{\"status\":0,\"restored\":true,\"already_restored\":";
      j += (r.code == suzu::input::native::RestoreWordResult::Code::AlreadyRestored) ? "true" : "false";
      j += ",\"dict\":";
      j += json_quote(dict_name);
      j += ",\"code\":";
      j += json_quote(r.normalized_code);
      j += ",\"text\":";
      j += json_quote(text);
      j += '}';
      return j;
    }
    case suzu::input::native::RestoreWordResult::Code::NotFound:
      return make_err(4, false, r.error.empty() ? "未找到该词条记录" : r.error);
    case suzu::input::native::RestoreWordResult::Code::ReadOnly:
      return make_err(5, true, r.error.empty() ? "用户词库为只读，无法恢复" : r.error);
    case suzu::input::native::RestoreWordResult::Code::IoError:
    default:
      return make_err(5, false, r.error.empty() ? "恢复词条失败" : r.error);
  }
}

}  // namespace suzu_jni
