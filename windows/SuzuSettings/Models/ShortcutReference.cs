namespace SuzuSettings.Models;

public sealed record ShortcutRef(string Label, string Keys, string Help)
{
    public bool HasHelp => Help.Length > 0;
}

public sealed record ShortcutRefGroup(string Title, IReadOnlyList<ShortcutRef> Items);

/// <summary>“快捷键”页下半部分的只读说明，内容与 macOS 设置应用的 ShortcutsView 相同，按键写成 Windows 的叫法。</summary>
public static class ShortcutReference
{
    public static IReadOnlyList<ShortcutRefGroup> Groups { get; } = new[]
    {
        new ShortcutRefGroup("选词与翻页", new[]
        {
            new ShortcutRef("选词", "1–9  0", "选当前页对应位置的候选。"),
            new ShortcutRef("上屏高亮的候选", "空格", ""),
            new ShortcutRef("翻页", "-  =  Page Up  Page Down", "- 与 Page Up 向前，= 与 Page Down 向后。"),
            new ShortcutRef("移动高亮", "↑  ↓", ""),
            new ShortcutRef("上屏原始输入", "回车", "上屏打出的字母，不转换。"),
            new ShortcutRef("删除一个音节", "Ctrl+退格", ""),
            new ShortcutRef("取消输入", "Esc", ""),
            new ShortcutRef("删除学到的词", "Ctrl+Delete", "从用户词库删除高亮的候选，或降低它的词频。"),
            new ShortcutRef("撤销刚学的词", "退格", "上屏后紧接着按退格，这次上屏不计入用户词库。"),
        }),
        new ShortcutRefGroup("光标换词", new[]
        {
            new ShortcutRef("换成同音词", "1–9  0", "光标停在已输入的文字上时，按数字键换成对应的候选。"),
            new ShortcutRef("收起替换候选", "Esc", ""),
        }),
        new ShortcutRefGroup("开关", new[]
        {
            new ShortcutRef("中英切换", "Shift", "输入中按 Shift 会把已打的字母上屏。"),
            new ShortcutRef("方案菜单", "F4  Ctrl+`", "切换中英、全半角、简繁等。"),
            new ShortcutRef("AI 排序开关", "Ctrl+Shift+5", "只对当前输入框临时开关。"),
            new ShortcutRef("中英标点", "Ctrl+Shift+3", ""),
            new ShortcutRef("简繁切换", "Ctrl+Shift+4", ""),
        }),
        new ShortcutRefGroup("输入工具", new[]
        {
            new ShortcutRef("日期与时间", "rq  sj  xq  dt  ts",
                "日期、时间、星期、ISO 8601 时间、时间戳。rqzh 为中文日期，rqen 为英文日期，这两个和同拼音的词一起排。"),
            new ShortcutRef("农历", "nl", "今天的农历。和同拼音的词一起排，可能要翻页。"),
            new ShortcutRef("公历转农历", "N20261207", "N 后接 8 位日期。"),
            new ShortcutRef("计算器", "cC1+2*3", "cC 后接算式。"),
            new ShortcutRef("金额大写", "R1234.5", "R 后接数字，给出数字与金额的大小写。"),
            new ShortcutRef("Unicode", "U62fc", "U 后接十六进制码位。"),
            new ShortcutRef("UUID", "uuid", ""),
            new ShortcutRef("符号", "v1  vjt", "v 后接数字或拼音缩写，例如 vjt 是箭头。"),
            new ShortcutRef("部件拆字", "uUmumu", "uU 后接各部件的拼音，例如 uUmumu 的候选里有“林”和“相”。"),
            new ShortcutRef("部件辅码", "lin`m", "拼音后加 ` 和部件拼音的首字母，筛出含这个部件的字。"),
        }),
    };
}
