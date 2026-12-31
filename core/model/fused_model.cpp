#include "model/fused_model.h"

#include <algorithm>

#if defined(__APPLE__)
#include <pthread.h>
#include <sys/qos.h>
#endif

namespace suzu {

std::unique_ptr<FusedModel> FusedModel::create(std::shared_ptr<SuzuModel> a, std::shared_ptr<SuzuModel> b,
                                               bool parallel, std::string * err, const Meanings * meanings) {
    if (!a || !b) {
        if (err) *err = "fusion needs two models";
        return nullptr;
    }
    std::unique_ptr<FusedModel> f(new FusedModel());
    f->a_ = std::move(a);
    f->b_ = std::move(b);
    f->vocab_ = Vocab::make_union(f->a_->vocab(), f->b_->vocab(), &f->map_a_, &f->map_b_);
    auto identity = [](const std::vector<Token> & m) {
        for (size_t i = 0; i < m.size(); i++) if (m[i] != (Token)i) return false;
        return true;
    };
    f->ident_a_ = identity(f->map_a_);
    f->ident_b_ = identity(f->map_b_) && f->map_b_.size() == f->b_->vocab().size();
    const ModelIdentity & ia = f->a_->identity();
    const ModelIdentity & ib = f->b_->identity();
    f->identity_.name = ia.name + " + " + ib.name;
    f->identity_.layers = std::max(ia.layers, ib.layers);
    f->identity_.vocab_size = (int)f->vocab_.size();
    f->identity_.hash = ia.hash;
    if (meanings) f->set_view(*meanings);
    if (parallel) f->helper_ = std::thread([p = f.get()] { p->helper_main(); });
    return f;
}

void FusedModel::set_view(const Meanings & meanings) {
    const auto pg200 = [](const SuzuModel & m) { return m.identity().layers == 6 && m.identity().name.rfind("uer-", 0) == 0; };
    const bool a = pg200(*a_), b = pg200(*b_);
    if (a == b) return;
    const Vocab & v = a ? a_->vocab() : b_->vocab();
    // 按字母序登记：重新加载后同一个词的编号要一样
    std::vector<std::pair<std::string, TokenSeq>> words;
    for (const auto & [word, list] : meanings) {
        for (const auto & text : list) {
            TokenSeq t = v.encode(text);
            // 不长于原词：换过之后上文仍在训练过的位置数以内
            if (t.empty() || t.size() > word.size() || std::any_of(t.begin(), t.end(), [&](Token x) { return v.is_unknown(x); })) continue;
            words.emplace_back(word, std::move(t));
            break;
        }
    }
    std::sort(words.begin(), words.end());
    std::vector<std::string> keys;
    View view;
    for (auto & [word, t] : words) {
        keys.push_back(word);
        view.push_back(std::move(t));
        view.resize(view.size() + word.size() - 1);
    }
    vocab_.set_latin_words(keys);
    ident_a_ = ident_b_ = false;
    (a ? view_a_ : view_b_) = std::move(view);
}

FusedModel::~FusedModel() {
    if (helper_.joinable()) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            stop_ = true;
        }
        cv_.notify_all();
        helper_.join();
    }
}

void FusedModel::helper_main() {
#if defined(__APPLE__)
    // 与调度层的工作线程同级：输入法线程在等两个模型的结果
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    std::unique_lock<std::mutex> lk(mu_);
    while (true) {
        cv_.wait(lk, [&] { return stop_ || task_ != nullptr; });
        if (stop_) return;
        const std::function<void()> * t = task_;
        lk.unlock();
        (*t)();
        lk.lock();
        task_ = nullptr;
        task_done_ = true;
        cv_.notify_all();
    }
}

void FusedModel::run2(const std::function<void()> & fa, const std::function<void()> & fb) {
    if (!helper_.joinable()) {
        fa();
        fb();
        return;
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        task_done_ = false;
        task_ = &fb;
    }
    cv_.notify_all();
    fa();
    std::unique_lock<std::mutex> lk(mu_);
    cv_.wait(lk, [&] { return task_done_; });
}

void FusedModel::set_weight_a(double wa) {
    wa_ = std::min(1.0, std::max(0.0, wa));
    wb_ = 1.0 - wa_;
}

TokenSeq FusedModel::map_seq(const TokenSeq & t, const std::vector<Token> & m, bool ident, const View & view) const {
    if (ident) return t;
    TokenSeq out;
    out.reserve(t.size());
    for (Token x : t) {
        const size_t k = vocab_.is_latin(x) ? (size_t)x - vocab_.size() : view.size();
        if (k < view.size()) out.insert(out.end(), view[k].begin(), view[k].end());
        else out.push_back((x >= 0 && (size_t)x < m.size()) ? m[(size_t)x] : kUnkToken);
    }
    return out;
}

std::vector<TokenSeq> FusedModel::to_a(const std::vector<TokenSeq> & v) const {
    std::vector<TokenSeq> out;
    out.reserve(v.size());
    for (const auto & t : v) out.push_back(to_a(t));
    return out;
}

std::vector<TokenSeq> FusedModel::to_b(const std::vector<TokenSeq> & v) const {
    std::vector<TokenSeq> out;
    out.reserve(v.size());
    for (const auto & t : v) out.push_back(to_b(t));
    return out;
}

// 计时按“用户等了多久”合并：依次算时两份相加，同时算时取较慢的一份。
// 解码次数与词元数取两者中大的（两个模型解码的是同一棵树），调度层据此估算的每次解码耗时才是组合的真实耗时
void FusedModel::merge_stats(const DecodeStats & sa, const DecodeStats & sb, DecodeStats * st) const {
    if (!st) return;
    const bool par = helper_.joinable();
    st->ctx_ms += par ? std::max(sa.ctx_ms, sb.ctx_ms) : sa.ctx_ms + sb.ctx_ms;
    st->cand_ms += par ? std::max(sa.cand_ms, sb.cand_ms) : sa.cand_ms + sb.cand_ms;
    st->ctx_tokens += std::max(sa.ctx_tokens, sb.ctx_tokens);
    st->cand_tokens += std::max(sa.cand_tokens, sb.cand_tokens);
    st->decode_calls += std::max(sa.decode_calls, sb.decode_calls);
    st->ctx_hit = sa.ctx_hit && sb.ctx_hit;
    st->ctx_partial = !st->ctx_hit && (sa.ctx_hit || sa.ctx_partial) && (sb.ctx_hit || sb.ctx_partial);
}

bool FusedModel::prepare(const TokenSeq & ctx, DecodeStats * st) {
    const TokenSeq ca = to_a(ctx), cb = to_b(ctx);
    bool oa = false, ob = false;
    DecodeStats sa, sb;
    run2([&] { oa = a_->prepare(ca, &sa); }, [&] { ob = b_->prepare(cb, &sb); });
    merge_stats(sa, sb, st);
    return oa && ob;
}

bool FusedModel::has_context(const TokenSeq & ctx) const {
    return a_->has_context(to_a(ctx)) && b_->has_context(to_b(ctx));
}

// 只有能读完整个候选的模型才投票，不能把两边各自缺字的词拼成有效分。
static double blend_word(const TokenSeq & a, const TokenSeq & b, double sa, double sb, double wa, double wb) {
    const bool has_a = std::find(a.begin(), a.end(), kUnkToken) == a.end();
    const bool has_b = std::find(b.begin(), b.end(), kUnkToken) == b.end();
    if (!has_a) return has_b ? sb : kOovScore;
    if (!has_b) return sa;
    return wa * sa + wb * sb;
}

bool FusedModel::score(const TokenSeq & ctx, const std::vector<TokenSeq> & cands, std::vector<double> * out,
                       DecodeStats * st) {
    const TokenSeq ca = to_a(ctx), cb = to_b(ctx);
    const std::vector<TokenSeq> va = to_a(cands), vb = to_b(cands);
    std::vector<double> sa, sb;
    bool oa = false, ob = false;
    DecodeStats ta, tb;
    run2([&] { oa = a_->score(ca, va, &sa, &ta); }, [&] { ob = b_->score(cb, vb, &sb, &tb); });
    merge_stats(ta, tb, st);
    if (!oa || !ob || sa.size() != sb.size()) return false;
    out->resize(sa.size());
    for (size_t i = 0; i < sa.size(); i++) (*out)[i] = blend_word(va[i], vb[i], sa[i], sb[i], wa_, wb_);
    return true;
}

bool FusedModel::generate(const TokenSeq & ctx, const std::vector<TokenSeq> & words, int beam, std::vector<double> * out,
                          DecodeStats * st) {
    return SuzuModel::generate_pair(*a_, *b_, to_a(ctx), to_b(ctx), words, map_a_, map_b_, beam, wa_, wb_,
                                    [this](const std::function<void()> & fa, const std::function<void()> & fb) { run2(fa, fb); },
                                    out, st);
}

bool FusedModel::score_generate(const TokenSeq & ctx, const std::vector<TokenSeq> & cands,
                                const std::vector<TokenSeq> & words, int beam, std::vector<double> * score_out,
                                std::vector<double> * gen_out, DecodeStats * st) {
    // 单模型把两者合进一棵树共用解码；组合时分开做（打分在前），结果与分别调用相同
    return score(ctx, cands, score_out, st) && generate(ctx, words, beam, gen_out, st);
}

bool FusedModel::score_groups(const std::vector<ScoreGroup> & groups, std::vector<std::vector<double>> * out,
                              DecodeStats * st) {
    // 映射后的前文与词要活到两边都算完
    std::vector<TokenSeq> pa, pb;
    std::vector<std::vector<TokenSeq>> wa, wb;
    pa.reserve(groups.size()); pb.reserve(groups.size());
    wa.reserve(groups.size()); wb.reserve(groups.size());
    for (const auto & g : groups) {
        pa.push_back(to_a(*g.prefix));
        pb.push_back(to_b(*g.prefix));
        wa.push_back(to_a(*g.words));
        wb.push_back(to_b(*g.words));
    }
    std::vector<ScoreGroup> ga, gb;
    for (size_t i = 0; i < groups.size(); i++) {
        ga.push_back({&pa[i], &wa[i]});
        gb.push_back({&pb[i], &wb[i]});
    }
    std::vector<std::vector<double>> sa, sb;
    bool oa = false, ob = false;
    DecodeStats ta, tb;
    run2([&] { oa = a_->score_groups(ga, &sa, &ta); }, [&] { ob = b_->score_groups(gb, &sb, &tb); });
    merge_stats(ta, tb, st);
    if (!oa || !ob || sa.size() != sb.size()) return false;
    out->assign(sa.size(), {});
    for (size_t g = 0; g < sa.size(); g++) {
        if (sa[g].size() != sb[g].size()) return false;
        (*out)[g].resize(sa[g].size());
        for (size_t i = 0; i < sa[g].size(); i++)
            (*out)[g][i] = blend_word(wa[g][i], wb[g][i], sa[g][i], sb[g][i], wa_, wb_);
    }
    return true;
}

void FusedModel::reset() {
    a_->reset();
    b_->reset();
}

void FusedModel::set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats) {
    a_->set_abort(flag, beats);
    b_->set_abort(flag, beats);
}

}  // namespace suzu
