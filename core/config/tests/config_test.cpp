// YAML 读取与配置合并。预期结果都与 librime 1.18 的部署产物核对过。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "config/loader.h"
#include "config/yaml.h"
#include "session/flat_config.h"

namespace fs = std::filesystem;
using namespace suzu::config;

namespace {

int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("%s:%d: 检查失败：%s\n", __FILE__, __LINE__, #c); g_failed++; } } while (0)

fs::path g_dir;
void put(const std::string & name, const std::string & text) {
    fs::create_directories((g_dir / fs::u8path(name)).parent_path());
    std::ofstream(g_dir / fs::u8path(name), std::ios::binary) << text;
}

std::string show(const YamlPtr & y) {        // 紧凑写法，便于比较
    if (!y) return "错误";
    if (y->kind == Yaml::Null) return "~";
    if (y->kind == Yaml::Scalar) return "'" + y->text + "'";
    std::string s = y->kind == Yaml::List ? "[" : "{";
    for (const auto & i : y->list) s += (s.size() > 1 ? "," : "") + show(i);
    for (const auto & [k, v] : y->map) s += (s.size() > 1 ? "," : "") + k + ":" + show(v);
    return s + (y->kind == Yaml::List ? "]" : "}");
}
std::string yaml(const std::string & t) { return show(parse_yaml(t, nullptr)); }
std::string error(const std::string & t) { std::string e; CHECK(!parse_yaml(t, &e)); return e; }

void test_yaml() {
    CHECK(yaml("") == "~" && yaml("# 只有注释\n") == "~" && yaml("---\n...\n") == "~");
    CHECK(yaml("a: 1\nb:\nc: ~\nd: ''\n") == "{a:'1',b:~,c:~,d:''}");
    CHECK(yaml("\xEF\xBB\xBF" "a: 1\r\nb: 2\r\n") == "{a:'1',b:'2'}");
    CHECK(yaml("a:\n- x\n- y: 1\n  z: 2\n-\n  - n\n- - p\n  - q\nb: 1\n") == "{a:['x',{y:'1',z:'2'},['n'],['p','q']],b:'1'}");
    CHECK(yaml("a: {b: [1, 'x, y', \"q\\u4f60\\n\"], \"/\": z, e: , f}\n") == "{a:{b:['1','x, y','q你\n'],/:'z',e:~,f:~}}");
    CHECK(yaml("a: [1,\n  2, # 注释\n  {k: v}\n]\n") == "{a:['1','2',{k:'v'}]}");
    CHECK(yaml("a: http://x.y/z?p=1#q\nb: x # 注释\nc: a b\n  c\n\n  d\n") == "{a:'http://x.y/z?p=1#q',b:'x',c:'a b c\nd'}");
    CHECK(yaml("a: |\n  x\n    y\n\n  z\n\nb: >-\n  p\n  q\n\n  r\nc: |+\n  t\n\nd: 1\n") == "{a:'x\n  y\n\nz\n',b:'p q\nr',c:'t\n\n',d:'1'}");
    CHECK(yaml("'it''s': \"a\\\n   b\"\n\"x: y\": 1\n") == "{it's:'ab',x: y:'1'}");
    CHECK(yaml("a: &m {k: 1}\nb: *m\nc: !!str 12\n") == "{a:{k:'1'},b:{k:'1'},c:'12'}");
    CHECK(yaml("a: 1\n---\nb: 2\n") == "{a:'1'}");
    CHECK(yaml("- a: 1\n  b:\n    - c\n- d\n") == "[{a:'1',b:['c']},'d']");
    CHECK(error("a: 1\n  b: 2\n").rfind("第 2 行", 0) == 0);
    CHECK(error("a: 1\nb: [1, 2\n").find("括号") != std::string::npos);
    CHECK(error("a: 'x\n").find("引号") != std::string::npos);
    CHECK(error("a: b: c\n").find("冒号") != std::string::npos);
    CHECK(error("a:\n\t- b\n").find("制表符") != std::string::npos);
    CHECK(error("a:\n \tb: 1\n").find("制表符") != std::string::npos);
    CHECK(yaml("a:\t1\n\"b\"\t: 2\t# 注释\nc:\t[1,\t2]\nd:\n  -\tx\n  - y:\t3\n    z:\t\t4\n") ==
          "{a:'1',b:'2',c:['1','2'],d:['x',{y:'3',z:'4'}]}");   // 分隔用的制表符
    CHECK(!error("a: *none\n").empty() && !error("? a\n: b\n").empty() && !error("a: @x\n").empty());
    CHECK(!error(std::string(5000, '[')).empty() && !error("a: \"\\ud800\"\n").empty());
    // 截断、乱改都不能崩
    const std::string sample = "a: &x {b: [1, 'x', \"\\u4f60\"], c: |\n  t\n}\nd:\n  - e: *x\n    f: >-\n     g\n";
    for (size_t i = 0; i <= sample.size(); i++) {
        parse_yaml(sample.substr(0, i), nullptr);
        for (char c : std::string("\n\t:'\"[{}]-*&|>#, ")) { std::string t = sample; if (i < t.size()) t[i] = c; parse_yaml(t, nullptr); }
    }
}

suzu::session::FlatConfig load(const std::string & id, Loader * l = nullptr, std::string * text = nullptr) {
    Loader own({(g_dir / "user").u8string(), (g_dir / "shared").u8string()});
    std::string err;
    const auto f = (l ? *l : own).flat(id, &err, text);
    CHECK(f);
    return suzu::session::FlatConfig::parse(f.value_or(""));
}

void test_merge() {
    put("shared/default.yaml", "menu: {page_size: 5}\npunctuator: {half_shape: {',': '，', '/': '、'}}\n"
                               "key_binder: {bindings: [{accept: a, send: b}]}\nrecognizer: {patterns: {url: '^w'}}\n");
    put("shared/base.yaml", "common: {list: [a, b], map: {x: 1, y: {z: 2}}}\nextra: {__include: /common, map: {x: 9}, more: 1}\n"
                            "p1: {list/+: [p1], map/y/z: 5}\n");
    put("shared/s.schema.yaml", "schema: {schema_id: s, name: 名}\na: {__include: 'base:/common', list/+: [c], map: {y: {q: 7}}}\n"
                                "b:\n  __include: base:/extra\n  __patch: ['base:/p1', 'base:/none?', 'nofile:/x?', {list/@last: L, map/=: {only: me}}]\n"
                                "switches: [{name: s0}, {name: s1}]\npunctuator: {import_preset: default, half_shape: {'/': '÷'}}\n"
                                "key_binder: {import_preset: default, bindings: [{accept: c, send: d}]}\nrecognizer: {import_preset: default}\n"
                                "note: |\n  两行\n  文字\n");
    auto c = load("s.schema");
    CHECK((c.get_list("a/list") == std::vector<std::string>{"a", "b", "c"}));
    CHECK(c.get_int("a/map/y/q") == 7 && c.get_int("a/map/y/z") == 2 && c.get_int("a/map/x") == 1);
    CHECK((c.get_list("b/list") == std::vector<std::string>{"a", "b", "L"}));
    CHECK(c.get_string("b/map/only") == "me" && !c.get_string("b/map/x") && c.get_int("b/more") == 1);
    CHECK(c.get_int("menu/page_size") == 5);
    CHECK(c.get_string("punctuator/half_shape/slash") == "÷" && c.get_string("punctuator/half_shape/,") == "，");
    CHECK(c.get_string("key_binder/bindings/@0/accept") == "a" && c.get_string("key_binder/bindings/@1/accept") == "c");
    CHECK(c.get_string("recognizer/patterns/url") == "^w" && c.get_string("note") == "两行 文字 ");

    put("user/s.custom.yaml", "patch:\n  menu/page_size: 7\n  \"switches/@before 1\": {name: mid}\n  \"switches/@next\": {name: end}\n  new/deep: 1\n  a/list/1+: [i]\n");
    c = load("s.schema");
    CHECK(c.get_int("menu/page_size") == 7 && c.get_int("new/deep") == 1);
    CHECK(c.get_string("switches/@1/name") == "mid" && c.get_string("switches/@2/name") == "s1" && c.get_string("switches/@3/name") == "end");
    CHECK((c.get_list("a/list") == std::vector<std::string>{"a", "i", "b", "c"}));
    CHECK((load("base").get_list("common/list") == std::vector<std::string>{"a", "b"}));   // 改动不影响别处引用的同一份

    // 写出的 YAML 再读一遍得到同样的结果
    std::string text;
    Loader l({(g_dir / "user").u8string(), (g_dir / "shared").u8string()});
    std::string err;
    const auto once = l.flat("s.schema", &err, &text);
    put("round/s.yaml", text);
    Loader r({(g_dir / "round").u8string()});
    CHECK(once && r.flat("s", &err) == once);
    CHECK(text.find("\nschema:\n  name: \"名\"\n  schema_id: s\n") != std::string::npos);   // 设置页按这个写法找双拼方案
}

void test_faults() {
    put("f/ok.yaml", "a: 1\n");
    put("f/ok.custom.yaml", "patch:\n  b: 1\n   c: 2\n");              // 写坏的补丁：指出文件与行，其余照用
    put("f/loop.yaml", "a: {__include: /b}\nb: {__include: /a}\nc: 1\n");
    put("f/bad.yaml", "a: [1\n");
    put("f/miss.yaml", "a: {__include: none:/x, k: 1}\nb: 2\n");
    Loader l({(g_dir / "f").u8string(), ""});
    std::string err;
    const auto ok = l.flat("ok", &err);
    CHECK(ok == "a=1\n" && l.problems().size() == 1 && l.problems()[0].rfind("ok.custom.yaml 第 3 行", 0) == 0);
    CHECK(!l.flat("bad", &err) && err.rfind("bad.yaml 第", 0) == 0);
    CHECK(!l.flat("none", &err) && !err.empty());
    CHECK(l.flat("loop", &err) && l.flat("loop", &err)->find("c=1\n") != std::string::npos);
    CHECK(l.flat("miss", &err)->find("b=2\n") != std::string::npos);
    CHECK(!changed(l.sources()));
    put("f/none.custom.yaml", "patch: {}\n");
    CHECK(!changed(l.sources()));                                    // 主文件都没有，补丁文件不必留意
    put("f/none.yaml", "a: 1\n");                                    // 原来没有的文件出现了
    CHECK(changed(l.sources()));
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    g_dir = fs::u8path(argv[1]);
    std::error_code ec;
    fs::remove_all(g_dir, ec);
    test_yaml();
    test_merge();
    test_faults();
    std::printf("%d 项失败\n", g_failed);
    return g_failed ? 1 : 0;
}
