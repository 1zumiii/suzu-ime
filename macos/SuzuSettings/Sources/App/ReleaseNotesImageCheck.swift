import Foundation

/// 更新说明的图片与 HTML（ime-227）：与 windows/SuzuSettings.Tests/ReleaseNotesTests.cs 的三项对齐
func checkReleaseNotesImages() throws {
    func fail(_ step: String) -> NSError {
        NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "更新说明图片解析异常：\(step)"])
    }

    // v2.1.0、v2.0.0 开头的居中图片：GitHub 网页用 HTML 写，以前整段当正文原样显示
    let v210 = ReleaseNotes.parse("""
        <p align="center">
          <img width="75%" alt="方寸画廊预览" src="https://github.com/user-attachments/assets/b32f490f-3de9-47e8-824d-bed577740eef" />
        </p>

        Suzu 2.1.0 新增方寸画廊。
        """)
    guard v210 == [
        .image(url: "https://github.com/user-attachments/assets/b32f490f-3de9-47e8-824d-bed577740eef",
               alt: "方寸画廊预览", width: 75, percent: true),
        .paragraph("Suzu 2.1.0 新增方寸画廊。"),
    ] else { throw fail("居中图片 \(v210)") }

    let gif = ReleaseNotes.parse(
        #"<p align="center"><img src="https://raw.githubusercontent.com/1zumiii/suzu-ime/main/docs/fangcun-hero.gif" width="395" alt="樱下小憩 &amp; 星夜"></p>"#)
    guard gif == [.image(url: "https://raw.githubusercontent.com/1zumiii/suzu-ime/main/docs/fangcun-hero.gif",
                         alt: "樱下小憩 & 星夜", width: 395, percent: false)] else { throw fail("像素宽度与实体 \(gif)") }

    // Markdown 图片（含外包链接）；非 GitHub、非 https 只留说明文字，没有说明就不显示
    guard ReleaseNotes.parse("![动图](https://raw.githubusercontent.com/a/b/main/x.gif)")
            == [.image(url: "https://raw.githubusercontent.com/a/b/main/x.gif", alt: "动图", width: nil, percent: false)],
          ReleaseNotes.parse("[![图](https://github.com/user-attachments/assets/1)](https://github.com/1zumiii/suzu-ime)")
            == [.image(url: "https://github.com/user-attachments/assets/1", alt: "图", width: nil, percent: false)],
          ReleaseNotes.parse(#"<img src="https://example.com/a.png" alt="外站图">"#) == [.paragraph("外站图")],
          ReleaseNotes.parse("![](http://raw.githubusercontent.com/a.png)").isEmpty,
          !ReleaseNotes.isAllowedImage("https://raw.githubusercontent.com.evil.com/a.png") else {
        throw fail("Markdown 图片与外站地址")
    }

    // HTML 注释（含跨行）不显示；跨行写的 img 标签照样成为图片
    let multi = ReleaseNotes.parse("""
        <!-- 发版时替换截图 -->
        <img src="https://github.com/user-attachments/assets/2"
             alt="跨行" width="50%">
        <!--
        多行注释
        -->
        正文
        """)
    guard multi == [.image(url: "https://github.com/user-attachments/assets/2", alt: "跨行", width: 50, percent: true),
                    .paragraph("正文")] else { throw fail("注释与跨行标签 \(multi)") }

    // 行内 HTML 去掉，比较符号照常显示
    let inline = String(ReleaseNotes.inline(#"甲<br>乙 <img src="https://x/a.png" alt="图"> <b>粗</b>"#).characters)
    guard inline == "甲\n乙 图 粗" else { throw fail("行内 HTML \(inline.debugDescription)") }
    guard String(ReleaseNotes.inline("延迟 <5 ms，a<b").characters) == "延迟 <5 ms，a<b",
          ReleaseNotes.parse("<5 ms 也算正文") == [.paragraph("<5 ms 也算正文")] else { throw fail("正文里的 <") }

    // GitHub Alert（[!IMPORTANT]、[!NOTE] 等）：剥掉标记行并转成对应提示块
    let alert = ReleaseNotes.parse("> [!IMPORTANT]\n> 升级前请留意")
    guard alert == [.alert(.important, [.paragraph("升级前请留意")])] else { throw fail("GitHub Alert \(alert)") }
    let lowerAlert = ReleaseNotes.parse("> [!note]\n> 补充说明")
    guard lowerAlert == [.alert(.note, [.paragraph("补充说明")])] else { throw fail("GitHub Alert 小写 \(lowerAlert)") }
}
