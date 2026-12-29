namespace SuzuSettings.Models;

public sealed record ShortcutRef(string Label, string Keys, string Help)
{
    public bool HasHelp => Help.Length > 0;
    public IReadOnlyList<string> KeyTokens =>
        Keys.Split("  ", StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
}

public sealed record ShortcutRefGroup(string Title, IReadOnlyList<ShortcutRef> Items);

/// <summary>“快捷键”页下半部分的只读说明，内容与 macOS 设置应用的 ShortcutsView 相同，按键写成 Windows 的叫法。输入工具有开关，来自核心字段表，不在这里。</summary>
public static class ShortcutReference
{
    public static IReadOnlyList<ShortcutRefGroup> Groups { get; } = new[]
    {
        new ShortcutRefGroup("选词与翻页", new[]
        {
            new ShortcutRef("选词", "1–9  0", ""),
            new ShortcutRef("上屏高亮的候选", "空格", ""),
            new ShortcutRef("翻页", "-  =  Page Up  Page Down", "- 与 Page Up 向前，= 与 Page Down 向后。"),
            new ShortcutRef("移动高亮", "↑  ↓", ""),
            new ShortcutRef("上屏原始输入", "回车", ""),
            new ShortcutRef("删除一个音节", "Ctrl+退格", ""),
            new ShortcutRef("取消输入", "Esc", ""),
            new ShortcutRef("撤销刚学的词", "退格", "上屏后马上按，这次上屏不计入用户词库。"),
        }),
        new ShortcutRefGroup("光标换词", new[]
        {
            new ShortcutRef("换成同音词", "1–9  0", "光标停在已输入的文字上时可用。"),
            new ShortcutRef("收起替换候选", "Esc", ""),
        }),
        new ShortcutRefGroup("开关", new[]
        {
            new ShortcutRef("方案菜单", "F4", "切换中英、全半角、简繁等。另一个快捷键可在上方修改。"),
        }),
    };
}
