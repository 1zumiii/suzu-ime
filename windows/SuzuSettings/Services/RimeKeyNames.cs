namespace SuzuSettings.Services;

/// <summary>
/// 按键与 Rime 键名（key_binder 的写法，例如 Control+d、bracketleft）互转。规则与 macOS 设置应用相同：
/// 带 Ctrl 或 Alt 时取不按 Shift 的键名，否则取按 Shift 之后的字符；修饰键按 Control、Alt、Shift 的顺序写。
/// 字符按美式键位换算。按键用 Win32 虚拟键码（值与 Windows.System.VirtualKey 相同），单测不必依赖 WinUI。
/// </summary>
public static class RimeKeyNames
{
    public const int Escape = 0x1B;

    private static readonly Dictionary<int, string> Special = new()
    {
        [0x08] = "BackSpace",
        [0x09] = "Tab",
        [0x0D] = "Return",
        [0x2E] = "Delete",
        [0x24] = "Home",
        [0x23] = "End",
        [0x21] = "Page_Up",
        [0x22] = "Page_Down",
        [0x25] = "Left",
        [0x26] = "Up",
        [0x27] = "Right",
        [0x28] = "Down",
    };

    // 美式键位的 OEM 键：不按 Shift 与按 Shift 时的字符
    private static readonly Dictionary<int, (char Plain, char Shifted)> Oem = new()
    {
        [0xBA] = (';', ':'),
        [0xBB] = ('=', '+'),
        [0xBC] = (',', '<'),
        [0xBD] = ('-', '_'),
        [0xBE] = ('.', '>'),
        [0xBF] = ('/', '?'),
        [0xC0] = ('`', '~'),
        [0xDB] = ('[', '{'),
        [0xDC] = ('\\', '|'),
        [0xDD] = (']', '}'),
        [0xDE] = ('\'', '"'),
    };

    private const string ShiftedDigits = ")!@#$%^&*(";

    private static readonly Dictionary<char, string> AsciiNames = new()
    {
        [' '] = "space", ['!'] = "exclam", ['"'] = "quotedbl", ['#'] = "numbersign", ['$'] = "dollar",
        ['%'] = "percent", ['&'] = "ampersand", ['\''] = "apostrophe", ['('] = "parenleft", [')'] = "parenright",
        ['*'] = "asterisk", ['+'] = "plus", [','] = "comma", ['-'] = "minus", ['.'] = "period", ['/'] = "slash",
        [':'] = "colon", [';'] = "semicolon", ['<'] = "less", ['='] = "equal", ['>'] = "greater", ['?'] = "question",
        ['@'] = "at", ['['] = "bracketleft", ['\\'] = "backslash", [']'] = "bracketright", ['^'] = "asciicircum",
        ['_'] = "underscore", ['`'] = "grave", ['{'] = "braceleft", ['|'] = "bar", ['}'] = "braceright", ['~'] = "asciitilde",
    };

    private static readonly Dictionary<string, char> AsciiByName =
        AsciiNames.ToDictionary(kv => kv.Value, kv => kv.Key);

    private static readonly Dictionary<string, string> DisplayNames = new()
    {
        ["BackSpace"] = "退格", ["Return"] = "回车", ["Escape"] = "Esc", ["space"] = "空格",
        ["Page_Up"] = "Page Up", ["Page_Down"] = "Page Down",
        ["Left"] = "←", ["Right"] = "→", ["Up"] = "↑", ["Down"] = "↓",
    };

    /// <summary>修饰键本身（Shift、Ctrl、Alt、Win、大写锁定），单独按下时不算快捷键。</summary>
    public static bool IsModifier(int vk) => vk is 0x10 or 0x11 or 0x12 or 0x14 or 0x5B or 0x5C
        or (>= 0xA0 and <= 0xA5);

    /// <summary>修饰键的 Rime 名称，不分左右；Win、大写锁定与其他键返回 null。</summary>
    public static string? ModifierName(int vk) => vk switch
    {
        0x10 or 0xA0 or 0xA1 => "Shift",
        0x11 or 0xA2 or 0xA3 => "Control",
        0x12 or 0xA4 or 0xA5 => "Alt",
        _ => null,
    };

    /// <summary>按键换成 Rime 键名；不支持的键返回 null。</summary>
    public static string? FromKey(int vk, bool ctrl, bool alt, bool shift)
    {
        string? name = null;
        if (Special.TryGetValue(vk, out var special))
        {
            name = special;
        }
        else if (vk >= 0x70 && vk <= 0x7B)
        {
            name = "F" + (vk - 0x70 + 1);
        }
        else
        {
            bool useShifted = shift && !ctrl && !alt;
            char? ch = null;
            if (vk >= 'A' && vk <= 'Z')
            {
                char c = (char)('a' + (vk - 'A'));
                ch = useShifted ? char.ToUpperInvariant(c) : c;
            }
            else if (vk >= '0' && vk <= '9')
            {
                int d = vk - '0';
                ch = useShifted ? ShiftedDigits[d] : (char)('0' + d);
            }
            else if (vk == 0x20)
            {
                ch = ' ';
            }
            else if (Oem.TryGetValue(vk, out var oem))
            {
                ch = useShifted ? oem.Shifted : oem.Plain;
            }
            if (ch is char k) name = AsciiNames.TryGetValue(k, out var n) ? n : k.ToString();
        }
        if (name == null) return null;

        var parts = new List<string>();
        if (ctrl) parts.Add("Control");
        if (alt) parts.Add("Alt");
        if (shift) parts.Add("Shift");
        parts.Add(name);
        return string.Join("+", parts);
    }

    /// <summary>Rime 键名换成界面上显示的写法，例如 Control+d 显示为 Ctrl+D，bracketleft 显示为 [。</summary>
    public static string Display(string rimeKey)
    {
        string s = rimeKey.Trim().Trim('{', '}');
        if (s.Length == 0) return "";
        string[] parts = s.Split('+');
        string last = parts[^1];
        if (last.Length == 0 && parts.Length > 1) last = "+";   // 形如 Control++ 的写法不会出现，防御一下
        var shown = new List<string>();
        foreach (string p in parts[..^1])
        {
            shown.Add(p switch
            {
                "Control" => "Ctrl",
                "Super" => "Win",
                _ => p,
            });
        }
        string label;
        if (last == "Control") label = "Ctrl";
        else if (DisplayNames.TryGetValue(last, out var display)) label = display;
        else if (AsciiByName.TryGetValue(last, out var ch)) label = ch.ToString();
        else if (last.Length == 1 && char.IsAsciiLetter(last[0]) && shown.Count > 0) label = last.ToUpperInvariant();
        else label = last;
        shown.Add(label);
        return string.Join("+", shown);
    }
}
