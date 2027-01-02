// 部件的分组：只管在编辑器里归类，不影响画面。名字列在 groups 里，部件用 group 指明自己在哪一组

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "scene_editor.h"

namespace suzu::appearance {
namespace {

constexpr std::array<const char*, 6> kPartLists{"lights", "models", "rings", "halos", "sprites", "particles"};
constexpr size_t kMaxGroups = 32;
constexpr int kLightKind = 1;

const Value* Names(const Value& root) {
  const Value* all = root.Find("groups");
  return all != nullptr && all->Is(Value::Kind::kArray) ? all : nullptr;
}

template <class Fn>
void EachMember(Value& root, std::string_view name, Fn&& fn) {
  for (const char* list : kPartLists) {
    Value* all = Find(root, list);
    if (all == nullptr) continue;
    for (Value& p : all->array) if (GroupOf(&p) == name) fn(p);
  }
}

}  // namespace

std::string GroupOf(const Value* part) { return StringOf(part, "group"); }

bool HasGroup(const Value& root, std::string_view name) {
  const Value* all = Names(root);
  return all != nullptr && std::any_of(all->array.begin(), all->array.end(), [&](const Value& v) { return v.string == name; });
}

bool AddGroup(Value& root, std::string_view name) {
  if (name.empty() || HasGroup(root, name)) return false;
  Value* all = Names(root) != nullptr ? Find(root, "groups") : &Set(root, "groups", Array());
  if (all->array.size() >= kMaxGroups) return false;
  all->array.push_back(String(std::string(name)));
  return true;
}

bool RenameGroup(Value& root, std::string_view from, std::string_view to) {
  if (to.empty() || !HasGroup(root, from) || (from != to && HasGroup(root, to))) return false;
  for (Value& v : Find(root, "groups")->array) if (v.string == from) v.string = std::string(to);
  EachMember(root, from, [&](Value& p) { Set(p, "group", String(std::string(to))); });
  return true;
}

// 解散分组，部件留在原处；parts 为真时连部件一起删
bool RemoveGroup(Value& root, std::string_view name, bool parts) {
  if (!HasGroup(root, name)) return false;
  for (const char* list : kPartLists) {
    Value* all = parts ? Find(root, list) : nullptr;
    if (all == nullptr) continue;
    auto& own = all->array;
    own.erase(std::remove_if(own.begin(), own.end(), [&](const Value& p) { return GroupOf(&p) == name; }), own.end());
  }
  EachMember(root, name, [](Value& p) { Remove(p, "group"); });
  auto& names = Find(root, "groups")->array;
  names.erase(std::remove_if(names.begin(), names.end(), [&](const Value& v) { return v.string == name; }), names.end());
  if (names.empty()) Remove(root, "groups");
  return true;
}

// 灯光在上，其余从前到后。一组排在它最前面的部件那里，组里同样灯光在上；空的组排在最上面
Value OutlineView(const Value& root, const std::vector<std::pair<int, int>>& front_to_back) {
  struct Entry {
    int kind = 0, index = 0;
    std::string group;
  };
  std::vector<Entry> all;
  const auto add = [&](int kind, int index) {
    const Value* list = kind > 0 ? root.Find(kPartLists[static_cast<size_t>(kind) - 1]) : nullptr;
    const Value* p = list != nullptr ? &list->array[static_cast<size_t>(index)] : nullptr;
    const std::string group = GroupOf(p);
    all.push_back(Entry{kind, index, HasGroup(root, group) ? group : std::string()});
  };
  if (const Value* lights = root.Find("lights")) for (size_t i = 0; i < lights->array.size(); ++i) add(kLightKind, static_cast<int>(i));
  for (const auto& [kind, index] : front_to_back) add(kind, index);

  Value rows = Array();
  const auto part = [&](const Entry& e) {
    rows.array.push_back(e.kind == 0 ? Object({{"row", String("box")}, {"group", String(std::string())}})
                                     : Object({{"row", String("part")}, {"part", Numbers({static_cast<double>(e.kind), static_cast<double>(e.index)})}, {"group", String(e.group)}}));
  };
  const auto group = [&](const std::string& name) {
    const auto mine = [&](const Entry& e) { return e.group == name; };
    rows.array.push_back(Object({{"row", String("group")}, {"group", String(name)}, {"count", Number(static_cast<double>(std::count_if(all.begin(), all.end(), mine)))}}));
    for (const Entry& e : all) if (mine(e)) part(e);
  };
  const Value* names = Names(root);
  if (names != nullptr) {
    for (const Value& n : names->array) if (std::none_of(all.begin(), all.end(), [&](const Entry& e) { return e.group == n.string; })) group(n.string);
  }
  std::vector<std::string> done;
  for (const Entry& e : all) {
    if (e.group.empty()) {
      part(e);
      continue;
    }
    if (std::find(done.begin(), done.end(), e.group) != done.end()) continue;
    if (e.kind == kLightKind && std::any_of(all.begin(), all.end(), [&](const Entry& o) { return o.group == e.group && o.kind != kLightKind; })) continue;
    done.push_back(e.group);
    group(e.group);
  }
  return rows;
}

}  // namespace suzu::appearance
