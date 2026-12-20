#include "logic/ab_question.h"

#include <algorithm>
#include <set>
#include <sstream>
#include <unordered_set>

#include "logic/shuangpin.h"
#include "logic/t9.h"
#include "logic/utf8.h"

namespace suzu::logic {

namespace {
constexpr size_t kMaxCandidates = 2;
constexpr int kMaxScan = 32;

const std::unordered_set<std::string> & predicates() {
    static const std::unordered_set<std::string> s = [] {
        const char * words = R"(
    安排 安装 保存 保留 报告 报名 帮助 搬家 备份 比较 毕业 表达 表示 播放 补充 参加 测试 查询
    查找 撤回 成功 成立 吃饭 出发 出门 处理 传播 创建 打包 打开 打算 打印 达到 达成 答应 担心
    到达 登录 登记 删除 导出 导入 得到 调整 调用 掉线 订阅 定位 断开 对齐 读取 发送 发现
    发货 发言 发布 放弃 放行 放心 方便 反馈 返回 反对 分析 分享 复制 复习 复核 改变 改进
    改善 改正 感觉 感谢 干净 告诉 更换 更新 工作 沟通 购买 关闭 关机 关注 观察 管理
    过来 过去 验证 验收 合并 合适 合作 好看 好听 好吃 好用 恢复 回来 回去 回答 回应
    活动 获取 检查 检测 解决 解除 接受 接收 接触 接入 介绍 解释 结束 结婚 结算 记录
    记得 建设 建立 建议 见过 见面 健康 简单 减少 坚持 讲清 交付 交换 校对 矫正 叫醒
    继续 计划 计算 进步 进来 进去 进行 决定 开启 开始 开发 开通 开心 看见 看到 考虑
    考试 控制 困难 开会 快速 理解 连接 联系 领取 留下 浏览 满意 明白 明确 免费
    美化 弥补 能用 挪动 拍照 判断 批准 匹配 平衡 评价 启动 签字 签署 清除 清理 清楚
    确定 确认 请求 取消 区分 取出 取得 去过 热闹 认真 认识 认同 容易 融合 审核 审批
    上报 上班 上课 上传 设置 申请 生效 生成 失败 失效 使用 实现 适合 收到 收集 收拾
    熟悉 说明 睡觉 输入 输出 送达 搜索 存储 随意 提出 提交 提供 提高 提醒 添加 填写
    通知 通过 同意 同步 讨论 退出 退回 完成 完善 忘记 维护 问好 稳定 喜欢 洗澡 下载
    下班 下课 选中 选择 显示 相信 相同 想到 想起 想念 写入 写完 修改 修复 休息
    学会 学习 需要 允许 询问 压缩 延迟 严重 演示 邀请 要求 移动 移除 应用 影响 优化
    预约 预测 阅读 运行 赞成 粘贴 咨询 支持 执行 知道 指出 指定 指导 制作 制定
    重要 重启 重试 重置 注册 注意 准备 准时 转发 转交 转换 转移 组织 做完
)";
        std::unordered_set<std::string> out;
        std::istringstream in(words);
        std::string w;
        while (in >> w) out.insert(w);
        return out;
    }();
    return s;
}

const std::pair<const char *, const char *> kNegations[] = {{"mei", "没"}, {"bu", "不"}};
}  // namespace

AbQuestion::AbQuestion(SessionHost & host) : host_(host) {}

void AbQuestion::init() {
    const ConfigReader & sc = host_.config();
    const std::string id = host_.schema_id();
    auto q = sc.get_bool("ab_question/enabled");
    question_ = q ? *q : (id == "rime_ice" || id == "suzu" || id == "luna_pinyin");
    negated_ = sc.get_bool("ab_question/negated_word").value_or(false);
    auto dict = sc.get_string("translator/dictionary");
    // 正反问按全拼匹配读音，双拼下不做
    ready_ = (question_ || negated_) && dict && shuangpin::active_scheme(id, sc).empty() && !t9::active(sc);
    if (ready_) dict_ = *dict;
}

bool AbQuestion::matches_spelling(const std::string & text, const std::string & input, const std::string * first) {
    std::set<size_t> positions{0};
    int count = 0;
    std::vector<uint32_t> cps;
    if (!utf8_decode(text, cps)) return false;
    for (uint32_t cp : cps) {
        if (cp < 0x4e00 || cp > 0x9fff) return false;
        count++;
        std::set<size_t> next;
        const std::string rd = host_.reverse_lookup(dict_, utf8_char(cp)).value_or("");
        std::string cur;
        auto consider = [&](const std::string & reading) {
            if (count != 1 || !first || reading == *first) {
                for (size_t start : positions) {
                    if (input.compare(start, reading.size(), reading) == 0 && start + reading.size() <= input.size())
                        next.insert(start + reading.size());
                }
            }
        };
        for (char c : rd + " ") {
            if (c >= 'a' && c <= 'z') { cur += c; continue; }
            if (!cur.empty()) { consider(cur); cur.clear(); }
        }
        if (next.empty()) return false;
        positions = std::move(next);
    }
    return count >= (first ? 2 : 1) && positions.count(input.size()) > 0;
}

void AbQuestion::lookup(const std::string & input, const std::string * first, const std::string & negation,
                        std::vector<std::string> & out, std::vector<std::pair<std::string, bool>> & seen) {
    bool ok = false;
    auto res = host_.query(input, QuerySegment::Abc, kMaxScan + 1, ok);
    if (!ok) return;
    int scanned = 0;
    for (const auto & cand : res) {
        scanned++;
        if (cand.end < input.size() || scanned > kMaxScan) break;
        if (cand.end == input.size() && (cand.type == "phrase" || cand.type == "user_phrase") &&
            predicates().count(cand.text) && matches_spelling(cand.text, input, first)) {
            std::string head;
            if (first) {
                auto ch = utf8_chars(cand.text);
                if (!ch.empty()) head = ch[0];
            }
            const std::string text = head + negation + cand.text;
            auto it = std::find_if(seen.begin(), seen.end(), [&](auto & p) { return p.first == text; });
            if (it == seen.end()) {
                out.push_back(text);
                seen.emplace_back(text, true);
                if (out.size() == kMaxCandidates) return;
            }
        }
    }
}

std::vector<Cand> AbQuestion::translate(const std::string & input, size_t seg_start, size_t seg_end) {
    if (!ready_ || input.size() > 30 || !is_lower_alpha(input)) return {};
    std::vector<std::string> out;
    std::vector<std::pair<std::string, bool>> seen;
    for (const auto & [spelling, word] : kNegations) {
        const std::string sp = spelling;
        if (question_) {
            size_t at = input.find(sp, 1);
            while (at != std::string::npos && at + 1 <= 7) {
                const std::string first = input.substr(0, at);
                const std::string rest = input.substr(at + sp.size());
                if (rest.size() > first.size() && rest.compare(0, first.size(), first) == 0) {
                    lookup(rest, &first, word, out, seen);
                    if (out.size() == kMaxCandidates) break;
                }
                at = input.find(sp, at + 1);
            }
        }
        if (out.size() == kMaxCandidates) break;
        if (negated_ && input.compare(0, sp.size(), sp) == 0 && input.size() > sp.size()) {
            lookup(input.substr(sp.size()), nullptr, word, out, seen);
            if (out.size() == kMaxCandidates) break;
        }
    }
    if (out.empty()) return {};
    bool ok = false;
    auto normal = host_.query(input, QuerySegment::Abc, 11, ok);
    if (!ok) return {};
    std::optional<double> quality;
    int scanned = 0;
    for (const auto & cand : normal) {
        if (cand.end != input.size() || scanned >= 10) break;
        if (!quality) quality = cand.quality;
        for (auto & p : seen) if (p.first == cand.text) p.second = false;
        scanned++;
    }
    if (!quality) return {};
    std::vector<Cand> res;
    for (const auto & text : out) {
        auto it = std::find_if(seen.begin(), seen.end(), [&](auto & p) { return p.first == text; });
        if (it != seen.end() && it->second) {
            Cand c;
            c.type = "ab_question";
            c.start = seg_start;
            c.end = seg_end;
            c.text = text;
            c.quality = *quality - 0.000001;
            res.push_back(c);
        }
    }
    return res;
}

}  // namespace suzu::logic
