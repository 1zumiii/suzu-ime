#include "config/loader.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>

#include "config/yaml.h"

namespace suzu::config {

namespace fs = std::filesystem;

Source stat_source(const std::string & path) {
    Source s{path, -1, 0};
    std::error_code ec;
    const fs::path p = fs::u8path(path);
    const auto size = fs::file_size(p, ec);
    if (ec) return s;
    const auto t = fs::last_write_time(p, ec);
    s.size = static_cast<int64_t>(size);
    s.time = ec ? 0 : static_cast<int64_t>(t.time_since_epoch().count());
    return s;
}

bool changed(const std::vector<Source> & sources) {
    return std::any_of(sources.begin(), sources.end(), [](const Source & s) { return !(stat_source(s.path) == s); });
}

namespace {

struct Item;
using ItemPtr = std::shared_ptr<Item>;
struct Item {
    enum Kind { Scalar, List, Map } kind = Map;
    std::string text;
    std::vector<ItemPtr> list;
    std::map<std::string, ItemPtr> map;

    bool empty() const { return kind == Scalar ? text.empty() : kind == List ? list.empty() : map.empty(); }
};

ItemPtr make(Item::Kind k) { auto p = std::make_shared<Item>(); p->kind = k; return p; }
ItemPtr as(const ItemPtr & p, Item::Kind k) { return p && p->kind == k ? p : nullptr; }

// 树上的一个位置：可读可写
struct Ref {
    std::function<ItemPtr()> get;
    std::function<void(ItemPtr)> set;
};
using RefPtr = std::shared_ptr<Ref>;

bool ends_with(const std::string & s, const std::string & t) { return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0; }
bool digit(char c) { return c >= '0' && c <= '9'; }

std::vector<std::string> split_path(const std::string & path) {
    std::vector<std::string> keys;
    size_t at = path.find_first_not_of('/');
    if (at == std::string::npos) at = path.size();
    for (;;) {
        const size_t end = path.find('/', at);
        keys.push_back(path.substr(at, end == std::string::npos ? std::string::npos : end - at));
        if (end == std::string::npos) return keys;
        at = end + 1;
    }
}

// 列表位置：@3、@last、@next、@before 2、@after last
bool list_key(const std::string & k) {
    return k.size() > 1 && k[0] == '@' && (digit(k[1]) || (k[1] >= 'a' && k[1] <= 'z') || (k[1] >= 'A' && k[1] <= 'Z'));
}
size_t list_index(Item & list, const std::string & key, bool read_only) {
    size_t at = 1, index = 0;
    bool insert = false;
    if (key.compare(at, 4, "next") == 0) { at += 4; index = list.list.size(); }
    else if (key.compare(at, 6, "before") == 0) { at += 6; insert = true; }
    else if (key.compare(at, 5, "after") == 0) { at += 5; index = 1; insert = true; }
    if (at < key.size() && key[at] == ' ') at++;
    if (key.compare(at, 4, "last") == 0) {
        index += list.list.size();
        if (index) index--;
    } else {
        index += std::strtoul(key.c_str() + at, nullptr, 10);
    }
    if (insert && !read_only) {
        if (list.list.size() < index) list.list.resize(index);
        list.list.insert(list.list.begin() + static_cast<long>(index), nullptr);
    }
    return index;
}
constexpr size_t kMaxList = 1u << 20;
ItemPtr list_get(const Item & l, size_t i) { return i < l.list.size() ? l.list[i] : nullptr; }
void list_set(Item & l, size_t i, ItemPtr v) {
    if (i >= kMaxList) return;
    if (i >= l.list.size()) l.list.resize(i + 1);
    l.list[i] = std::move(v);
}
ItemPtr map_get(const Item & m, const std::string & k) { const auto it = m.map.find(k); return it == m.map.end() ? nullptr : it->second; }

RefPtr entry(ItemPtr map, std::string key) {
    return std::make_shared<Ref>(Ref{[map, key] { return map_get(*map, key); }, [map, key](ItemPtr v) { map->map[key] = std::move(v); }});
}
RefPtr entry(ItemPtr list, size_t i) {
    return std::make_shared<Ref>(Ref{[list, i] { return list_get(*list, i); }, [list, i](ItemPtr v) { list_set(*list, i, std::move(v)); }});
}

// 写入前先复制所在的容器：同一棵子树可能被几处引用，改动只落在这一处
RefPtr cow(RefPtr parent, std::string key) {
    const Item::Kind kind = list_key(key) ? Item::List : Item::Map;
    auto copied = std::make_shared<bool>(false);
    return std::make_shared<Ref>(Ref{
        [parent, key, kind]() -> ItemPtr {
            const ItemPtr c = as(parent->get(), kind);
            return !c ? nullptr : kind == Item::List ? list_get(*c, list_index(*c, key, true)) : map_get(*c, key);
        },
        [parent, key, kind, copied](ItemPtr v) {
            ItemPtr c = as(parent->get(), kind);
            if (!*copied || !c) {
                c = c ? std::make_shared<Item>(*c) : make(kind);
                parent->set(c);
                *copied = true;
            }
            if (kind == Item::List) list_set(*c, list_index(*c, key, false), std::move(v));
            else c->map[key] = std::move(v);
        }});
}
RefPtr checked_cow(const RefPtr & parent, const std::string & key) {
    if (key.empty()) return parent;
    const ItemPtr now = parent->get();
    if (now && now->kind != (list_key(key) ? Item::List : Item::Map)) return nullptr;
    return cow(parent, key);
}
RefPtr walk_cow(RefPtr head, const std::string & path) {
    if (path.empty() || path == "/") return head;
    for (const auto & key : split_path(path))
        if (!(head = checked_cow(head, key))) return nullptr;
    return head;
}

// “12+”：插到第 12 项之前
std::optional<size_t> indexed_append(const std::string & key, size_t * digits) {
    if (key.empty() || key.back() != '+') return std::nullopt;
    size_t from = key.size() - 1;
    while (from > 0 && digit(key[from - 1])) from--;
    if (from == key.size() - 1 || (from > 0 && key[from - 1] != '/')) return std::nullopt;
    *digits = from;
    return static_cast<size_t>(std::strtoull(key.c_str() + from, nullptr, 10));
}

bool edit(const RefPtr & head, const std::string & key, const ItemPtr & value, bool merge_tree);

bool merge_tree_into(const RefPtr & target, const ItemPtr & map) {
    if (!map) return false;
    for (const auto & [k, v] : map->map)
        if (!edit(target, k, v, true)) return false;
    return true;
}

bool append(const RefPtr & target, const ItemPtr & value, std::optional<size_t> at) {
    const ItemPtr now = target->get();
    if (value->kind == Item::Scalar) {
        if (!as(now, Item::Scalar)) return false;
        auto v = make(Item::Scalar);
        v->text = now->text + value->text;
        target->set(v);
        return true;
    }
    if (value->kind != Item::List) return false;
    if (!as(now, Item::List) && !now->empty()) return false;
    auto copy = now->kind == Item::List ? std::make_shared<Item>(*now) : make(Item::List);
    if (at && !value->list.empty() && *at > copy->list.size()) return false;
    copy->list.insert(at ? copy->list.begin() + static_cast<long>(std::min(*at, copy->list.size())) : copy->list.end(), value->list.begin(), value->list.end());
    target->set(copy);
    return true;
}

bool edit(const RefPtr & head, const std::string & key, const ItemPtr & value, bool merge_tree) {
    size_t digits = 0;
    const auto at = indexed_append(key, &digits);
    const bool plus = ends_with(key, "/+");
    const bool appending = key == "__append" || plus || at;
    const bool merging = key == "__merge" || (plus && !at) || (merge_tree && (!value || value->kind == Item::Map) && !ends_with(key, "/="));
    std::string path = key;
    if (key == "__append" || key == "__merge") path.clear();
    else if (at) path = key.substr(0, digits ? digits - 1 : 0);
    else {
        const std::string op = appending || merging ? "/+" : "/=";
        const size_t i = path.rfind(op);
        if (i != std::string::npos) path.erase(i, op.size());
    }
    const RefPtr target = merge_tree ? checked_cow(head, path) : walk_cow(head, path);
    if (!target) return false;
    if ((appending || merging) && target->get())
        return !value || (appending && append(target, value, at)) || (merging && merge_tree_into(target, as(value, Item::Map)));
    target->set(value);
    return true;
}

}  // namespace

// 一次合并：各文件的树，以及还没处理的引用与补丁
class Compiler {
public:
    explicit Compiler(Loader & l) : l_(l) {}

    struct Resource { std::string id; ItemPtr root; bool loaded = false; std::string err; RefPtr ref; };

    Resource & compile(const std::string & id) {
        auto & r = resources_[id];
        r = std::make_unique<Resource>();
        Resource & res = *r;
        res.id = id;
        Resource * raw = &res;
        res.ref = std::make_shared<Ref>(Ref{[raw] { return raw->root; }, [raw](ItemPtr v) { raw->root = std::move(v); }});
        nodes_.push_back(res.ref);
        keys_.push_back(id + ":");
        load(res);
        // 每个文件自动套用同名的 .custom.yaml，除非根上已经明写了 __patch
        if (!ends_with(id, ".custom")) {
            const auto & deps = deps_[id + ":"];
            if (deps.empty() || deps.back().priority < kPatch) {
                const std::string base = ends_with(id, ".schema") ? id.substr(0, id.size() - 7) : id;
                add(patch_ref({base + ".custom", "patch", true}));
            }
        }
        nodes_.pop_back();
        keys_.pop_back();
        return res;
    }

    void link(Resource & r) {
        if (!resolve(r.id + ":")) problem(r.id + "：有引用或补丁没有套上");
        if (!ends_with(r.id, ".schema")) return;
        for (const char * part : {"menu", "navigator", "selector"}) include(cow(r.ref, part), {"default", part, true});
        const auto preset = [&](const char * part) -> std::string {
            const ItemPtr m = as(r.root ? map_get(*r.root, part) : nullptr, Item::Map);
            const ItemPtr v = m ? as(map_get(*m, "import_preset"), Item::Scalar) : nullptr;
            return v ? v->text : "";
        };
        if (const std::string from = preset("key_binder"); !from.empty()) {
            const RefPtr target = cow(r.ref, "key_binder");
            if (const ItemPtr map = as(target->get(), Item::Map); map && map_get(*map, "bindings")) {
                const ItemPtr own = map_get(*map, "bindings");
                cow(target, "bindings/+")->set(own);             // 接在预设的后面，不是换掉
                target->get()->map["bindings"] = nullptr;
            }
            include(target, {from, "key_binder", false});
        }
        for (const char * part : {"punctuator", "recognizer"})
            if (const std::string from = preset(part); !from.empty()) include(cow(r.ref, part), {from, part, false});
    }

private:
    enum Priority { kChild, kInclude, kPatch };
    struct Where { std::string id, path; bool optional; };
    struct Dep { Priority priority; RefPtr target; std::function<bool(const RefPtr &)> run; };

    void problem(std::string s) { if (l_.problems_.size() < 50) l_.problems_.push_back(std::move(s)); }

    void load(Resource & res) {
        fs::path found;
        for (const auto & dir : l_.dirs_) {
            const std::string path = (fs::u8path(dir) / fs::u8path(res.id + ".yaml")).u8string();
            const Source s = stat_source(path);
            if (std::none_of(l_.sources_.begin(), l_.sources_.end(), [&](const Source & o) { return o.path == path; })) l_.sources_.push_back(s);
            if (s.size >= 0) { found = fs::u8path(path); break; }
        }
        if (found.empty()) { res.err = "找不到 " + res.id + ".yaml"; return; }
        std::ifstream in(found, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        std::string err;
        const YamlPtr doc = parse_yaml(text, &err);
        if (!doc) { res.err = found.filename().u8string() + " " + err; problem(res.err); return; }
        res.root = convert(*doc);
        res.loaded = true;
    }

    ItemPtr convert(const Yaml & y) {
        if (y.kind == Yaml::Null) return nullptr;
        if (y.kind == Yaml::Scalar) { auto v = make(Item::Scalar); v->text = y.text; return v; }
        auto v = make(y.kind == Yaml::List ? Item::List : Item::Map);
        if (y.kind == Yaml::List) {
            for (size_t i = 0; i < y.list.size(); i++) {
                push(entry(v, i), "@" + std::to_string(i));
                ItemPtr c = convert(*y.list[i]);
                pop();
                v->list.push_back(std::move(c));
            }
            return v;
        }
        for (const auto & [key, value] : y.map) {
            push(entry(v, key), key);
            ItemPtr c = convert(*value);
            pop();
            if (!directive(key, c)) v->map[key] = std::move(c);
        }
        return v;
    }

    void push(RefPtr r, std::string key) { nodes_.push_back(std::move(r)); keys_.push_back(std::move(key)); }
    void pop() { nodes_.pop_back(); keys_.pop_back(); }

    bool directive(const std::string & key, const ItemPtr & v) {
        if (key == "__include" && as(v, Item::Scalar)) { add(include_ref(reference(v->text))); return true; }
        if (key != "__patch" || !v) return false;
        if (v->kind != Item::List) return patch_item(v);
        for (const auto & i : v->list) if (!patch_item(i)) return false;
        return true;
    }
    bool patch_item(const ItemPtr & v) {
        if (!v || v->kind == Item::List) return false;
        if (v->kind == Item::Scalar) add(patch_ref(reference(v->text)));
        else add({kPatch, nullptr, [this, v](const RefPtr & t) { return apply(t, v); }});
        return true;
    }

    // “文件:/路径?”、“/本文件的路径”
    Where reference(const std::string & s) const {
        const size_t end = s.find_last_of('?'), colon = s.find(':');
        Where w;
        w.optional = end != std::string::npos;
        w.id = colon == std::string::npos || colon == 0 ? keys_.front().substr(0, keys_.front().size() - 1) : s.substr(0, colon);
        if (ends_with(w.id, ".yaml")) w.id.resize(w.id.size() - 5);
        const size_t from = colon == std::string::npos ? 0 : colon + 1;
        w.path = s.substr(from, w.optional && end >= from ? end - from : std::string::npos);
        return w;
    }

    Dep include_ref(Where w) { return {kInclude, nullptr, [this, w](const RefPtr & t) { return include(t, w); }}; }
    Dep patch_ref(Where w) {
        return {kPatch, nullptr, [this, w](const RefPtr & t) {
                    const ItemPtr v = lookup(w);
                    if (!v) return w.optional;
                    return v->kind == Item::Map && apply(t, v);
                }};
    }
    bool include(const RefPtr & target, const Where & w) {
        const ItemPtr v = lookup(w);
        if (!v) return w.optional;
        const ItemPtr own = as(target->get(), Item::Map);        // 写在旁边的键盖在引入的内容上
        target->set(v);
        return !own || own->map.empty() || merge_tree_into(target, own);
    }
    bool apply(const RefPtr & target, const ItemPtr & patch) {
        bool ok = true;
        for (const auto & [k, v] : patch->map)
            if (!edit(target, k, v, false)) { problem("补丁套不上：" + k); ok = false; }
        return ok;
    }

    static void insert(std::vector<Dep> & v, Dep d) {
        v.insert(std::upper_bound(v.begin(), v.end(), d, [](const Dep & a, const Dep & b) { return a.priority < b.priority; }), std::move(d));
    }
    std::string joined(size_t n) const {
        std::string s;
        for (size_t i = 0; i < n; i++) s += (i ? "/" : "") + keys_[i];
        return s;
    }
    void add(Dep d) {
        d.target = nodes_.back();
        auto & own = deps_[joined(keys_.size())];
        const bool pending = !own.empty();
        insert(own, std::move(d));
        if (pending) return;
        // 有待处理内容的节点要先于上级的引用与补丁处理完
        for (size_t n = keys_.size() - 1; n > 0; n--) {
            const std::string child = joined(n + 1);
            auto & up = deps_[joined(n)];
            const bool was = !up.empty();
            insert(up, {kChild, nodes_[n], [this, child](const RefPtr &) { return resolve(child); }});
            if (was) return;
        }
    }

    bool resolve(const std::string & path) {
        const auto it = deps_.find(path);
        if (it == deps_.end() || it->second.empty()) return true;
        for (const auto & c : chain_)
            if (c.compare(0, path.size(), path) == 0 && (c.size() == path.size() || c[path.size()] == '/')) return false;   // 循环引用
        chain_.push_back(path);
        auto & deps = it->second;
        bool ok = true;
        while (ok && !deps.empty()) {
            const Dep d = deps.front();
            ok = d.run(d.target);
            if (ok) deps.erase(deps.begin());
        }
        chain_.pop_back();
        return ok;
    }
    bool blocked(const std::string & path) const {
        const auto it = deps_.find(path);
        return it != deps_.end() && !it->second.empty() && it->second.back().priority > kChild;
    }

    ItemPtr lookup(const Where & w) {
        const auto found = resources_.find(w.id);
        Resource & r = found != resources_.end() ? *found->second : compile(w.id);
        if (!r.loaded) {
            if (!w.optional && r.err.rfind("找不到", 0) == 0) problem(r.err);
            return nullptr;
        }
        std::string at = r.id + ":";
        RefPtr node = r.ref;
        if (!w.path.empty() && w.path != "/") {
            for (const auto & key : split_path(w.path)) {
                if (blocked(at)) resolve(at);
                const ItemPtr item = node->get();
                if (as(item, Item::List) && list_key(key)) {
                    const size_t i = list_index(*item, key, true);
                    at += "/@" + std::to_string(i);
                    node = entry(item, i);
                } else if (as(item, Item::Map)) {
                    at += "/" + key;
                    node = entry(item, key);
                } else {
                    return nullptr;
                }
            }
        }
        return resolve(at) ? node->get() : nullptr;
    }

    Loader & l_;
    std::map<std::string, std::unique_ptr<Resource>> resources_;
    std::map<std::string, std::vector<Dep>> deps_;
    std::vector<RefPtr> nodes_;
    std::vector<std::string> keys_, chain_;
};

namespace {

void flatten(const ItemPtr & item, const std::string & path, std::string & out, int depth) {
    if (!item || depth > 64) return;
    if (item->kind == Item::Map) {
        // “/”在路径里是分隔符，标点表的这个键写成 slash
        for (const auto & [k, v] : item->map) flatten(v, path.empty() ? (k == "/" ? "slash" : k) : path + "/" + (k == "/" ? "slash" : k), out, depth + 1);
    } else if (item->kind == Item::List) {
        for (size_t i = 0; i < item->list.size(); i++) flatten(item->list[i], path + "/@" + std::to_string(i), out, depth + 1);
    } else {
        out += path + "=";
        for (char c : item->text) out += c == '\n' || c == '\r' ? ' ' : c;
        out += "\n";
    }
}

void emit_scalar(const std::string & s, std::string & out) {
    const bool bare = !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.'; });
    if (bare && s != "null" && s != "Null" && s != "NULL") { out += s; return; }
    out += '"';
    for (char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out += c;
    }
    out += '"';
}
// 接在“键:”或“-”后面：标量写在本行，其余另起一行
void emit(const ItemPtr & item, int indent, std::string & out) {
    if (indent > 128) return;
    if (item->kind == Item::Scalar) { out += ' '; emit_scalar(item->text, out); out += '\n'; return; }
    const std::string pad(static_cast<size_t>(indent), ' ');
    if (item->empty()) { out += item->kind == Item::List ? " []\n" : " {}\n"; return; }
    if (indent) out += '\n';
    if (item->kind == Item::List) {
        for (const auto & i : item->list) { out += pad + "-"; if (i) emit(i, indent + 2, out); else out += " ~\n"; }
    } else {
        for (const auto & [k, v] : item->map) if (v) { out += pad; emit_scalar(k, out); out += ':'; emit(v, indent + 2, out); }
    }
}

}  // namespace

Loader::Loader(std::vector<std::string> dirs) : dirs_(std::move(dirs)) {
    dirs_.erase(std::remove(dirs_.begin(), dirs_.end(), std::string()), dirs_.end());
}
Loader::~Loader() = default;

std::optional<std::string> Loader::flat(const std::string & id, std::string * err, std::string * yaml) {
    Compiler c(*this);
    auto & r = c.compile(id);
    if (!r.loaded) {
        if (err) *err = r.err;
        return std::nullopt;
    }
    c.link(r);
    std::string out;
    flatten(r.root, "", out, 0);
    if (yaml) { yaml->clear(); if (r.root) emit(r.root, 0, *yaml); }
    return out;
}

}  // namespace suzu::config
