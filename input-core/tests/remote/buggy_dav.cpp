#include "remote/buggy_dav.h"

#include <algorithm>

#include "sync/remote/webdav.h"

namespace suzu::input::sync::remote::testing {

namespace {

class Buggy final : public Store {
public:
    Buggy(Http http, Bug bug) : bug_(bug) {
        inner_ = open_webdav([this, http = std::move(http)](const HttpRequest & r) { return spoil(http, r); });
    }

    Result list(std::vector<Entry> * out) override {
        const Result r = inner_->list(out);
        if (bug_ == Bug::IgnoresPartial && r.detail == "partial_list") return {};
        if (bug_ == Bug::ListsSelf && !out->empty()) out->push_back({"Suzu", ""});
        if (bug_ == Bug::TrustsHref && body_.find("/outside.bin") != std::string::npos) out->push_back({"outside.bin", ""});
        if (bug_ == Bug::ConstantVersion) for (auto & e : *out) e.version = "1";
        return told(r);
    }
    Result get(const std::string & name, std::string * data) override { return told(inner_->get(name, data)); }
    Result put(const std::string & name, const std::string & data) override { return told(inner_->put(name, data)); }
    Result remove(const std::string & name) override { return told(inner_->remove(name)); }

private:
    Result told(Result r) const {
        if (bug_ == Bug::LeaksBody && r.error != Error::None) r.detail = body_;
        return r;
    }

    HttpResponse spoil(const Http & http, HttpRequest q) {
        if (q.method == "MKCOL" && bug_ == Bug::NoMkcol) return {403, Error::None, {}, {}};
        if (q.method == "MKCOL" && bug_ == Bug::NoDirectoryFlag) q.directory = false;
        HttpResponse r = http(q);
        if (bug_ == Bug::Retries && r.status >= 500) r = http(q);
        const auto instead = [&](Bug bug, const char * method, int from, int to) {
            if (bug_ != bug || q.method != method || r.status != from) return;
            r.status = to;
            r.body.clear();
        };
        instead(Bug::RemoveMissing, "DELETE", 404, 400);
        instead(Bug::MissingIsEmpty, "GET", 404, 200);
        instead(Bug::HidesPutError, "PUT", 500, 201);
        instead(Bug::OnlyConflict, "PUT", 404, 400);
        if (bug_ == Bug::NeedsLoginHeader && r.status == 401 && r.headers.empty()) r.headers.push_back({"WWW-Authenticate", "none"});
        if (bug_ == Bug::TextBody && q.method == "GET") r.body.erase(std::remove(r.body.begin(), r.body.end(), '\r'), r.body.end());
        if (bug_ == Bug::FixedPrefix && r.status == 207 && r.body.find("<d:") == std::string::npos) r.body.clear();
        if (bug_ == Bug::ExactPrefix && r.status == 207 && r.body.find("/</") == std::string::npos) r.body.clear();   // 没有一个 href 以斜杠结尾
        body_ = r.body;
        return r;
    }

    const Bug bug_;
    std::unique_ptr<Store> inner_;
    std::string body_;
};

}  // namespace

std::unique_ptr<Store> open_buggy(Http http, Bug bug) { return std::make_unique<Buggy>(std::move(http), bug); }

}  // namespace suzu::input::sync::remote::testing
