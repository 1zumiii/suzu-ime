// 会话适配的外壳（从 session.cpp 拆出）：上屏钩子期间的 commit_text() 与个人习惯开关
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "logic/host.h"
#include "logic/runtime_overrides.h"
#include "logic/shared.h"

namespace suzu::session {

using logic::Cand;

// 会话适配的外壳：Suzu 自己上屏时，上屏钩子期间 commit_text() 返回这次上屏的文字
// （Rime 上屏时先发通知、后清组合，钩子里读得到；这里照样提供）
class CommitAwareHost : public logic::SessionHost {
public:
    explicit CommitAwareHost(std::unique_ptr<logic::SessionHost> inner) : in_(std::move(inner)) {}
    std::optional<std::string> commit_override;

    static constexpr const char * kPersonalOffOptions[] = {"suzu_recent_off", "suzu_pairs_off", "suzu_corr_off"};
    static constexpr const char * kPersonalKeys[] = {"suzu_personal/recent", "suzu_personal/pairs", "suzu_personal/corr"};

    std::string schema_id() const override { return in_->schema_id(); }
    const logic::ConfigReader & config() const override { return in_->config(); }
    // 个人习惯三个开关存在设置文件里（suzu_personal/*，三端共用），过滤器和记录仍按“关”的运行时选项判断：
    // 运行时选项开着，或设置里关了，都算关
    bool get_option(const std::string & n) const override {
        if (in_->get_option(n)) return true;
        int i = 0;
        for (const char * opt : kPersonalOffOptions) {
            if (n == opt) return !personal_on(i);
            i++;
        }
        return false;
    }
    void set_option(const std::string & n, bool v) override { in_->set_option(n, v); }
    void set_property(const std::string & n, const std::string & v) override { in_->set_property(n, v); }
    std::string input() const override { return in_->input(); }
    std::vector<logic::CommitRecord> commit_history() const override { return in_->commit_history(); }
    std::optional<std::string> commit_text() const override {
        return commit_override ? commit_override : in_->commit_text();
    }
    std::string confirmed_text() const override { return in_->confirmed_text(); }
    std::string user_dir() const override { return in_->user_dir(); }
    std::string shared_dir() const override { return in_->shared_dir(); }
    bool is_weasel() const override { return in_->is_weasel(); }
    std::optional<std::string> reverse_lookup(const std::string & d, const std::string & ch) override {
        return in_->reverse_lookup(d, ch);
    }
    std::vector<Cand> query(const std::string & input, logic::QuerySegment seg, int max_scan, bool & ok) override {
        return in_->query(input, seg, max_scan, ok);
    }
    std::optional<logic::BaseScore> base_score(const std::string & text) override { return in_->base_score(text); }
    std::vector<std::string> dict_lookup_texts(const std::string & schema,
                                               const std::string & code,
                                               int limit) override {
        return in_->dict_lookup_texts(schema, code, limit);
    }
    std::vector<logic::SessionHost::ExactDictEntry> lookup_exact_phrase(const std::string & syl1,
                                                                        const std::string & syl2,
                                                                        int limit) override {
        return in_->lookup_exact_phrase(syl1, syl2, limit);
    }

private:
    // 设置文件改了（覆盖值版本变了）才重读；按键路径上只比一次版本号
    bool personal_on(int i) const {
        logic::RuntimeOverrides & ov = logic::shared().overrides;
        const uint64_t ver = ov.refresh(in_->user_dir());
        if (!personal_read_ || ver != personal_ver_) {
            logic::OverlayConfigReader cfg(in_->config(), ov.snapshot());
            for (int k = 0; k < 3; k++) personal_[k] = cfg.get_bool(kPersonalKeys[k]).value_or(true);
            personal_ver_ = ver;
            personal_read_ = true;
        }
        return personal_[i];
    }

    std::unique_ptr<logic::SessionHost> in_;
    mutable bool personal_[3] = {true, true, true};
    mutable uint64_t personal_ver_ = 0;
    mutable bool personal_read_ = false;
};

}  // namespace suzu::session
