#include "pipeline/runner.h"

#include <algorithm>

namespace suzu::pipeline {

void Pipeline::clear_tools() {
    filters_.clear();
    translators_.clear();
    active_.clear();
    links_.clear();
    configured_ = false;
    done_ = true;
    src_ = nullptr;
}

void Pipeline::reconfigure(ToolHost & host, uint32_t gen) {
    if (configured_ && gen == gen_) return;
    for (auto & f : filters_) f->configure(host);
    for (auto & t : translators_) t->configure(host);
    gen_ = gen;
    configured_ = true;
}

void Pipeline::Link::push(Item && it) { p->push_from(next, std::move(it)); }

void Pipeline::push_from(size_t stage, Item && it) {
    if (stage >= active_.size()) {
        out_.push_back(std::move(it));
        return;
    }
    active_[stage]->push(std::move(it), links_[stage]);
}

void Pipeline::push_upstream(Item && it) { push_from(0, std::move(it)); }

void Pipeline::emit_translated(int upto) {
    while (pending_pos_ < pending_.size() && pending_[pending_pos_].order <= upto) {
        push_upstream(std::move(pending_[pending_pos_].item));
        ++pending_pos_;
    }
}

void Pipeline::begin(const InputView & in, Source & src) {
    src_ = &src;
    out_.clear();
    pulled_ = 0;
    rime_seen_ = 0;
    done_ = false;

    active_.clear();
    for (auto & f : filters_) {
        if (!f->active(in)) continue;
        f->reset(in);
        active_.push_back(f.get());
    }
    links_.resize(active_.size());
    for (size_t i = 0; i < links_.size(); ++i) {
        links_[i].p = this;
        links_[i].next = i + 1;
    }

    pending_.clear();
    pending_pos_ = 0;
    for (auto & t : translators_) {
        if (!t->accepts(in)) continue;
        scratch_.clear();
        t->translate(in, scratch_);
        int order = t->order();
        for (auto & it : scratch_) pending_.push_back({order, std::move(it)});
    }
    if (pending_.size() > 1)
        std::stable_sort(pending_.begin(), pending_.end(),
                         [](const Pending & a, const Pending & b) { return a.order < b.order; });
}

size_t Pipeline::fill(size_t n) {
    if (done_ || !src_) return out_.size();
    Item it;
    while (out_.size() < n) {
        // 翻译器候选排在第 rime_seen_ 个 Rime 候选之前（order <= rime_seen_）
        emit_translated(rime_seen_);
        if (out_.size() >= n) break;
        if (!src_->next(it)) {
            emit_translated(INT32_MAX);
            for (size_t i = 0; i < active_.size(); ++i) active_[i]->flush(links_[i]);
            done_ = true;
            break;
        }
        ++pulled_;
        ++rime_seen_;
        push_upstream(std::move(it));
        it = Item{};
    }
    return out_.size();
}

}  // namespace suzu::pipeline
