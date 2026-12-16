// Windows 专用：官方 librime 1.18.0 Windows 发布包（rime.dll）只按方法导出 C++ 符号（RIME_DLL），
// rime_cxx.cpp 用到的下列方法没有导出。这些方法在头文件里没有 dllimport 修饰，在本 DLL 里照 librime 1.18.0
// 源码（提交 1c0a468）原样实现一份。实现只调用 rime.dll 已导出的方法或头文件里的内联代码。
// 换 librime 版本时要对照新源码检查这里的每个函数。macOS 发布包导出全部符号，不编这个文件。
#include <cfloat>
#include <cstdlib>
#include <cstring>

#include <boost/algorithm/string.hpp>
#include <rime_api.h>
#include <rime/candidate.h>
#include <rime/commit_history.h>
#include <rime/composition.h>
#include <rime/config/config_types.h>
#include <rime/context.h>
#include <rime/dict/prism.h>
#include <rime/dict/reverse_lookup_dictionary.h>
#include <rime/engine.h>
#include <rime/key_event.h>
#include <rime/key_table.h>
#include <rime/menu.h>
#include <rime/schema.h>
#include <rime/segmentation.h>
#include <rime/service.h>
#include <rime/ticket.h>
#include <rime/translation.h>

namespace rime {

// service.cc
Context * Session::context() const {
    return engine_ ? engine_->active_engine()->context() : NULL;
}

Schema * Session::schema() const {
    return engine_ ? engine_->active_engine()->schema() : NULL;
}

// menu.cc
an<Candidate> Menu::GetCandidateAt(size_t index) {
    if (index >= candidates_.size() && index >= Prepare(index + 1)) {
        return nullptr;
    }
    return candidates_[index];
}

// segmentation.cc
an<Candidate> Segment::GetCandidateAt(size_t index) const {
    if (!menu) return nullptr;
    return menu->GetCandidateAt(index);
}

an<Candidate> Segment::GetSelectedCandidate() const {
    return GetCandidateAt(selected_index);
}

// commit_history.cc
void CommitHistory::Push(const CommitRecord & record) {
    push_back(record);
    if (!empty() && size() > kMaxRecords) pop_front();
}

void CommitHistory::Push(const KeyEvent & key_event) {
    if (key_event.modifier() == 0) {
        if (key_event.keycode() == XK_BackSpace || key_event.keycode() == XK_Return) {
            clear();
        } else if (key_event.keycode() >= 0x20 && key_event.keycode() <= 0x7e) {
            Push(CommitRecord(key_event.keycode()));
        }
    }
}

// composition.cc
string Composition::GetTextBefore(size_t pos) const {
    if (empty()) return string();
    for (auto it = rbegin(); it != rend(); ++it) {
        if (it->end <= pos) {
            if (auto cand = it->GetSelectedCandidate()) return cand->text();
        }
    }
    return string();
}

// schema.cc
Schema::Schema(const string & schema_id) : schema_id_(schema_id) {
    config_.reset(boost::starts_with(schema_id_, ".")
                      ? Config::Require("config")->Create(schema_id.substr(1))
                      : Config::Require("schema")->Create(schema_id));
    FetchUsefulConfigItems();
}

void Schema::FetchUsefulConfigItems() {
    if (!config_) {
        schema_name_ = schema_id_ + "?";
        return;
    }
    if (!config_->GetString("schema/name", &schema_name_)) schema_name_ = schema_id_;
    config_->GetInt("menu/page_size", &page_size_);
    if (page_size_ < 1) page_size_ = 5;
    config_->GetString("menu/alternative_select_keys", &select_keys_);
    config_->GetBool("menu/page_down_cycle", &page_down_cycle_);
}

// ticket.cc
Ticket::Ticket(Schema * s, const string & ns) : schema(s), name_space(ns) {}

// config_types.cc
ConfigMap::Iterator ConfigMap::begin() { return map_.begin(); }
ConfigMap::Iterator ConfigMap::end() { return map_.end(); }

// dict/reverse_lookup_dictionary.cc（只读部分，省去日志）
namespace {
const double kReverseFormatCompatible = 3.0;
const char kReverseFormatPrefix[] = "Rime::Reverse/";
const size_t kReverseFormatPrefixLen = sizeof(kReverseFormatPrefix) - 1;
}  // namespace

ReverseDb::ReverseDb(const path & file_path) : MappedFile(file_path) {}

bool ReverseDb::Load() {
    if (IsOpen()) Close();
    if (!OpenReadOnly()) return false;
    metadata_ = Find<reverse::Metadata>(0);
    if (!metadata_) {
        Close();
        return false;
    }
    if (strncmp(metadata_->format, kReverseFormatPrefix, kReverseFormatPrefixLen)) {
        Close();
        return false;
    }
    double format = std::atof(&metadata_->format[kReverseFormatPrefixLen]);
    if (format - kReverseFormatCompatible < 0.0 - DBL_EPSILON ||
        format - kReverseFormatCompatible > 1.0 + DBL_EPSILON) {
        Close();
        return false;
    }
    key_trie_.reset(new StringTable(metadata_->key_trie.get(), metadata_->key_trie_size));
    value_trie_.reset(new StringTable(metadata_->value_trie.get(), metadata_->value_trie_size));
    return true;
}

bool ReverseDb::Lookup(const string & text, string * result) {
    if (!key_trie_ || !value_trie_ || !metadata_->index.size) return false;
    StringId key_id = key_trie_->Lookup(text);
    if (key_id == kInvalidStringId) return false;
    StringId value_id = metadata_->index.at[key_id];
    *result = value_trie_->GetString(value_id);
    return !result->empty();
}

// prism.cc（造词工坊精确二字词查音节，rime_cxx.cpp 的 lookup_exact_phrase）
namespace {
// prism.cc 里的文件内常量
const int32_t kTypeIsCorrectionMask = 1 << 30;
const int32_t kSpellingTypeMask = ~kTypeIsCorrectionMask;
}  // namespace

SpellingAccessor::SpellingAccessor(prism::SpellingMap * spelling_map, SyllableId spelling_id)
    : spelling_id_(spelling_id), iter_(NULL), end_(NULL) {
    if (spelling_map && spelling_id < static_cast<SyllableId>(spelling_map->size)) {
        iter_ = spelling_map->at[spelling_id].begin();
        end_ = spelling_map->at[spelling_id].end();
    }
}

bool SpellingAccessor::Next() {
    if (exhausted()) return false;
    if (!iter_ || ++iter_ >= end_) spelling_id_ = -1;
    return exhausted();
}

bool SpellingAccessor::exhausted() const {
    return spelling_id_ == -1;
}

SyllableId SpellingAccessor::syllable_id() const {
    if (iter_ && iter_ < end_) return iter_->syllable_id;
    return spelling_id_;
}

SpellingProperties SpellingAccessor::properties() const {
    SpellingProperties props;
    if (iter_ && iter_ < end_) {
        int32_t packed_type = iter_->type;
        props.type = static_cast<SpellingType>(packed_type & kSpellingTypeMask);
        props.is_correction = (packed_type & kTypeIsCorrectionMask) != 0;
        props.credibility = iter_->credibility;
        if (!iter_->tips.empty()) props.tips = iter_->tips.c_str();
    }
    return props;
}

SpellingAccessor Prism::QuerySpelling(SyllableId spelling_id) {
    return SpellingAccessor(spelling_map_, spelling_id);
}

}  // namespace rime
