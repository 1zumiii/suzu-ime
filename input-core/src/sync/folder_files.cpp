#include "sync/folder_files.h"

#include <fstream>
#include <iterator>

#include "input/flush_file.h"

namespace suzu::input::sync::folder {

bool read_file(const fs::path & p, std::string * out) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), {});
    return !in.bad();
}

bool write_file(const fs::path & p, const std::string & data, bool secret) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        // 写内容之前就收紧权限
        if (secret) fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.close();
        if (!out || !flush_file(tmp)) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, p, ec);
    if (!ec) return true;
    std::error_code ignored;
    fs::remove(tmp, ignored);
    return false;
}

}  // namespace suzu::input::sync::folder
