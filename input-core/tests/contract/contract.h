// 输入会话契约：同一份场景可以跑在不同的输入引擎上（现有 C ABI、不依赖 Rime 的新引擎）。
// 场景只描述用户与宿主做了什么、应当看到什么，不涉及引擎内部。写法见 scenarios.txt 开头。
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace suzu::contract {

struct Word {
    std::string text, code;   // code：音节以空格分隔
    int weight = 0;
    bool tool = false;        // 工具候选（日期等）：只要求整段输入触发，文字由引擎决定
};

// 引擎一次调用后的完整结果
struct View {
    bool handled = false;
    std::string commit;                // 要上屏的文字，没有时为空
    uint64_t commit_id = 0;            // 提交号，回执时带回；引擎没有这个概念时为 0
    std::string composition;           // 预编辑（已选文字加未选编码）
    std::vector<std::string> cands;    // 当前页
    uint64_t page_token = 0;           // 本页的身份；引擎没有这个概念时为 0
};

constexpr int kShift = 1 << 0, kRelease = 1 << 30;
constexpr int kKeySpace = 0x20, kKeyBackspace = 0xff08, kKeyEnter = 0xff0d, kKeyEsc = 0xff1b, kKeyPageUp = 0xff55,
              kKeyPageDown = 0xff56, kKeyShift = 0xffe1, kKeyHome = 0xff50, kKeyLeft = 0xff51, kKeyRight = 0xff53, kKeyEnd = 0xff57,
              kKeyDelete = 0xffff;

class Engine {
public:
    virtual ~Engine() = default;
    virtual View press(int session, int key, int mods) = 0;
    // token 是用户当时看到的那一页，index 是页内下标
    virtual View select(int session, uint64_t token, int index) = 0;
    virtual View forget(int session, uint64_t token, int index) = 0;
    virtual View blur(int session) = 0;
    virtual View peek(int session) = 0;    // 重取快照，不改变状态
    virtual void receipt(int session, uint64_t commit_id, bool ok) = 0;
    // 模型为 input 算出的结果现在才回来，想把 text 排到第一
    virtual View late_result(int session, const std::string & input, const std::string & text) = 0;
    virtual int learned(const std::string & text) = 0;   // 用户词典里的次数，没有或已删除为 0
    virtual bool restore(const std::string & text, const std::string & code) = 0;
    virtual void restart() = 0;            // 正常退出后重新启动，全部会话重建
};

using EngineFactory = std::unique_ptr<Engine> (*)(const std::vector<Word> & words, void * arg);

struct Scenario {
    std::string name;
    std::string known;                     // 现有引擎的已知偏差；空串表示必须通过
    struct Step { int line; std::string cmd, arg; };
    std::vector<Step> steps;
};
struct Suite {
    std::vector<Word> words;
    std::vector<Scenario> scenarios;
};

// 读场景文件，格式错误时返回 false 并写明行号
bool load_suite(const std::string & path, Suite * out, std::string * err);
// 跑一个场景，返回第一处不符合预期的说明；全部符合返回空串
std::string run_scenario(const Scenario & s, Engine & e);

}  // namespace suzu::contract
