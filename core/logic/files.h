// 记录文件的小工具：追加、整体替换、归档（原 corpus_archive.lua 与各模块里的 replace_file）。
#pragma once
#include <string>
#include <vector>

namespace suzu::logic {

bool file_exists(const std::string & path);
// 追加文字；文件打不开返回 false。size_before 给出追加前的文件大小（打不开时为 -1）
bool append_text(const std::string & path, const std::string & text, long long * size_before = nullptr);
long long file_size(const std::string & path);
// 改名；目标已存在且改名失败时（Windows）先删目标再改
bool replace_file(const std::string & src, const std::string & dst);
// 按行读，去掉行尾的 \n 与 \r（Windows 上旧版本按文本模式追加，记录行是 \r\n 结尾）；文件打不开返回 false
bool read_lines(const std::string & path, std::vector<std::string> & out);
// 撤回刚追加的一条记录：在文件最后 64 行里找最后一个与 line 相同的行，删掉后整体写回（统一写成 \n 结尾）。
// 找不到或写回失败返回 false
bool remove_recent_line(const std::string & path, const std::string & line);
std::string dir_of(const std::string & path);   // 最后一个 / 或 \ 之前；没有分隔符时为 "."
std::string local_stamp();                      // os.date("%Y%m%d-%H%M%S")

// 归档（原 corpus_archive.lua）：活动文件挤出的旧记录追加到同目录的 <名字>.archive.tsv，
// 超过 512 KB 改名成带时间的分卷并尽力 gzip。同目录没有 select_corpus.enabled 时不写，直接视为成功。
// 返回 false 表示写失败，调用方此时不应删除活动文件里的旧记录。
bool archive_append(const std::string & path, const std::vector<std::string> & lines);
// 把整个文件改名成带时间的分卷并尽力压缩，返回分卷名（压缩成功时实际文件名为它加 .gz）；失败返回空串
std::string archive_rotate(const std::string & path);

}  // namespace suzu::logic
