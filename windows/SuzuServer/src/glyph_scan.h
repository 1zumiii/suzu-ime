#pragma once

#include <string>

namespace suzu::win::server {

// 找出本机字体画不出的字，写成用户目录的 glyph_missing.txt（input-core 的字形守卫读取，含这些字的候选不再显示）。
// 判断方法与候选窗相同：以 Microsoft YaHei UI 为基础字体，让 DirectWrite 的系统字体回退选字体，
// 选不到字体或选到的字体没有这个字就算画不出。扫描范围与 macOS 的 GlyphScanner.swift 相同。
// 清单不存在，或者系统版本、系统字体数变了才扫；在后台低优先级线程里跑，不阻塞启动。
void StartGlyphScanIfNeeded(const std::wstring& user_dir);

}  // namespace suzu::win::server
