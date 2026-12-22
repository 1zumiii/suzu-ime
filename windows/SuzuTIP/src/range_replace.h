#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <msctf.h>

#include <functional>
#include <string>

namespace suzu::win::tip {

// 把宿主里已有的一段文字换成 replacement，光标放到新词后面。
//
// 不能选中后直接写入，也不能直接 SetText：没有组字时，Chromium 系宿主只删掉原光标之前的部分，
// 光标之后的原文留着，新词插在它前面（ui/base/ime/win/tsf_text_store.cc 的
// CommitTextAndEndCompositionIfAny）。所以先在原文上开始组字，再用另一次编辑会话替换并结束组字。
// 两步不能并成一次：宿主在编辑会话结束时才把组字告诉页面。
//
// locate 在编辑会话里给出要换掉的范围，返回 nullptr 表示放弃，返回的引用由这里释放。
// 范围里的文字与 original 不同，或宿主不接受组字时，什么也不改，返回 false。
bool ReplaceExistingText(ITfContext* context,
                         TfClientId client_id,
                         const std::function<ITfRange*(TfEditCookie)>& locate,
                         const std::wstring& original,
                         const std::wstring& replacement);

}  // namespace suzu::win::tip
