// 本机字体画不出的字（原 glyph_guard.lua）。
// 清单：用户目录的 glyph_missing.txt，各平台按本机字体生成。每行一个码位或一个区间（十六进制，如 2A6E0-2A6FF），
// # 开头为注释。文件不存在时什么都不拦。文件最多每 10 秒检查一次大小，大小变了才重读。
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace suzu::logic {

class GlyphGuard {
public:
    void set_user_dir(const std::string & dir);
    void refresh(bool force = false);
    // 文字里有画不出的字（或不是合法的 UTF-8）时返回 true；没有清单时恒为 false
    bool bad(const std::string & text) const;
    int count() const;

private:
    bool missing(uint32_t cp) const;
    mutable std::mutex mu_;
    std::string path_;
    std::vector<uint32_t> lo_, hi_;
    long long size_ = -1;
    long long checked_ = 0;
    bool has_checked_ = false;
};

}  // namespace suzu::logic
