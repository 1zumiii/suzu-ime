#include "sync/store.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace fs = std::filesystem;

namespace suzu::input::sync {

namespace {

std::mutex & store_mutex() {
    static std::mutex mu;
    return mu;
}

bool read_file(const fs::path & p, std::string * out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::ostringstream o;
    o << in.rdbuf();
    *out = o.str();
    return true;
}

bool write_atomic(const fs::path & p, const std::string & text, bool secret) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        out.flush();
        if (!out) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    if (secret) fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    fs::rename(tmp, p, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

// 名称里不能有 Tab 和换行（存成 TSV）
std::string clean(const std::string & s) {
    std::string o;
    for (char c : s) o += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
    return o;
}

std::vector<std::string> split_tab(const std::string & line) {
    std::vector<std::string> out;
    size_t s = 0;
    while (true) {
        const size_t e = line.find('\t', s);
        out.push_back(line.substr(s, e == std::string::npos ? std::string::npos : e - s));
        if (e == std::string::npos) break;
        s = e + 1;
    }
    return out;
}

constexpr int kColumns = 11;

std::vector<Peer> load(const fs::path & file) {
    std::vector<Peer> out;
    std::string text;
    if (!read_file(file, &text)) return out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto c = split_tab(line);
        if (static_cast<int>(c.size()) < kColumns) continue;
        Peer p;
        p.id = c[0];
        p.name = c[1];
        p.platform = c[2];
        if (c[3].empty()) {
            p.paired = false;
            p.pub = {};
        } else {
            if (!key_from_hex(c[3], &p.pub) || device_id_of(p.pub) != p.id) continue;
            p.paired = true;
        }
        p.userdb = c[4] == "1";
        // 角色：host（主机，同步配置）、host-off（主机，不同步配置）、client（连接方）。旧格式的行要重新配对
        if (c[5] == "host") p.host = true;
        else if (c[5] == "host-off") p.host = true, p.config = false;
        else if (c[5] == "client") p.host = false;
        else continue;
        p.paired_ms = std::atoll(c[6].c_str());
        p.last_ms = std::atoll(c[7].c_str());
        p.last_ok = c[8] == "1";
        p.last_error = c[9];
        p.have = c[10];
        if (c.size() > 11) p.addr = c[11];
        if (c.size() > 12) p.cold = c[12] != "0";
        if (c.size() > 13) p.recent = c[13] != "0";
        if (c.size() > 15) p.mapping = c[15] != "0";
        if (c.size() > 14) p.hostname = c[14];
        out.push_back(std::move(p));
    }
    return out;
}

bool save(const fs::path & file, const std::vector<Peer> & peers) {
    std::string t = "# id\tname\tplatform\tpub\tuserdb\trole\tpaired_ms\tlast_ms\tlast_ok\tlast_error\thave\taddr\tcold\trecent\thostname\tmapping\n";
    for (const Peer & p : peers) {
        t += p.id + "\t" + clean(p.name) + "\t" + clean(p.platform) + "\t" + (p.paired ? to_hex(p.pub) : std::string()) + "\t" +
             (p.userdb ? "1" : "0") + "\t" + (p.host ? (p.config ? "host" : "host-off") : "client") + "\t" + std::to_string(p.paired_ms) + "\t" +
             std::to_string(p.last_ms) + "\t" + (p.last_ok ? "1" : "0") + "\t" + clean(p.last_error) + "\t" + clean(p.have) + "\t" + clean(p.addr) +
             "\t" + (p.cold ? "1" : "0") + "\t" + (p.recent ? "1" : "0") + "\t" + clean(p.hostname) + "\t" + (p.mapping ? "1" : "0") + "\n";
    }
    return write_atomic(file, t, false);
}

}  // namespace


Store::Store(std::string user_dir) : user_dir_(std::move(user_dir)) {}

std::string Store::dir() const { return (fs::u8path(user_dir_) / "suzu_sync").u8string(); }

bool Store::identity(KeyPair * out) {
    std::lock_guard<std::mutex> lk(store_mutex());
    const fs::path file = fs::u8path(dir()) / "identity.key";
    std::string text;
    if (read_file(file, &text)) {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
        if (key_from_hex(text, &out->secret)) {
            out->pub = public_of(out->secret);
            return true;
        }
    }
    KeyPair kp;
    if (!make_keypair(&kp)) return false;
    if (!write_atomic(file, to_hex(kp.secret) + "\n", true)) return false;
    *out = kp;
    wipe(kp.secret.data(), kp.secret.size());
    return true;
}

std::vector<Peer> Store::peers() const {
    std::lock_guard<std::mutex> lk(store_mutex());
    std::vector<Peer> out;
    for (Peer & p : load(fs::u8path(dir()) / "peers.tsv"))
        if (p.paired) out.push_back(std::move(p));
    return out;
}

std::optional<Peer> Store::find(const std::string & id) const {
    for (const Peer & p : peers())
        if (p.id == id) return p;
    return std::nullopt;
}

std::optional<Peer> Store::find_any(const std::string & id) const {
    std::lock_guard<std::mutex> lk(store_mutex());
    for (const Peer & p : load(fs::u8path(dir()) / "peers.tsv"))
        if (p.id == id) return p;
    return std::nullopt;
}

bool Store::put(const Peer & peer) {
    std::lock_guard<std::mutex> lk(store_mutex());
    const fs::path file = fs::u8path(dir()) / "peers.tsv";
    auto all = load(file);
    bool found = false;
    for (Peer & p : all)
        if (p.id == peer.id) {
            p = peer;
            found = true;
        }
    if (!found) all.push_back(peer);
    return save(file, all);
}

bool Store::update(const std::string & id, const std::function<bool(Peer &)> & fn, const Key32 * expect_pub) {
    std::lock_guard<std::mutex> lk(store_mutex());
    const fs::path file = fs::u8path(dir()) / "peers.tsv";
    auto all = load(file);
    for (Peer & p : all) {
        if (p.id != id || !p.paired) continue;
        if (expect_pub && p.pub != *expect_pub) return false;
        if (!fn(p)) return false;
        return save(file, all);
    }
    return false;
}

bool Store::remove(const std::string & id) {
    std::lock_guard<std::mutex> lk(store_mutex());
    const fs::path file = fs::u8path(dir()) / "peers.tsv";
    auto all = load(file);
    bool changed = false;
    for (Peer & p : all) {
        if (p.id == id && p.paired) {
            p.paired = false;
            p.pub = {};
            p.have.clear();   // 对方的快照已随解除配对删掉，重配后要重新收一份
            changed = true;
        }
    }
    if (!changed) return true;
    return save(file, all);
}

}  // namespace suzu::input::sync
