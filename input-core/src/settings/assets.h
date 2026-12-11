// 模型资产定位：同一个文件（按 SHA-256 认定）在本机只存一份，各推理模式引用它的路径，不复制、不建链接。
//
// 用法：先看资产在自己目录里的位置（own_dir/name），大小不符（或要求校验时校验值不符）的不算；没有时，在其他目录里找大小相同且 SHA-256 一致的文件，
// 找到就直接引用那个路径。算过的哈希按 路径+大小+修改时间 记在缓存文件里，同一个文件只算一次。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace suzu::input::assets {

struct Want {
    std::string name;     // 在自己目录里的文件名
    std::string sha256;   // 小写十六进制；为空时只认自己目录里的文件
    uint64_t size = 0;    // 0 表示未知；未知时不在其他目录里找。已知时自己目录里的文件大小也要一致
    bool verify_own = false;  // 自己目录里的文件也按 sha256 校验（小文件用，例如共享词表）；结果同样缓存
};

// 找到资产的本地路径（UTF-8，正斜杠）；找不到返回空串。
// own_dir：资产自己的目录（例如 <用户目录>/pleroma）；other_dirs：可以复用的目录（例如单模型的下载目录），不递归；
// cache_file：哈希缓存文件，可为空串（不缓存）。
std::string locate(const Want & want, const std::string & own_dir, const std::vector<std::string> & other_dirs,
                   const std::string & cache_file);

// path 是否在 dir 里（按规范化后的路径比较；两者都要存在）。
bool inside(const std::string & path, const std::string & dir);

}  // namespace suzu::input::assets
