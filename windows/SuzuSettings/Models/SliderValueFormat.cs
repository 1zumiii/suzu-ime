using System.Globalization;

namespace SuzuSettings.Models;

/// <summary>滑块数值的格式化（按步长保留小数位）与直接输入解析。</summary>
public static class SliderValueFormat
{
    /// <summary>根据步长决定最多保留几位小数：整数步长 0 位，0.5 为 1 位，0.25 为 2 位。</summary>
    public static int DecimalsFor(double step)
    {
        if (step <= 0 || double.IsNaN(step) || double.IsInfinity(step)) return 0;
        double abs = Math.Abs(step);
        if (Math.Abs(abs - Math.Round(abs)) < 1e-9) return 0;
        if (Math.Abs(abs * 10 - Math.Round(abs * 10)) < 1e-9) return 1;
        return 2;
    }

    public static string FormatNumber(double value, double step)
    {
        int decimals = DecimalsFor(step);
        double rounded = Math.Round(value, decimals);
        if (rounded == 0) rounded = 0; // 避免出现 -0
        string fmt = decimals switch { 0 => "0", 1 => "0.#", _ => "0.##" };
        return rounded.ToString(fmt, CultureInfo.InvariantCulture);
    }

    public static string Format(double value, double step, string unit, bool following)
    {
        string number = FormatNumber(value, step);
        string body = string.IsNullOrEmpty(unit) ? number
            : unit is "%" or "×" or "°" ? number + unit
            : number + " " + unit;
        return (following ? "跟随 " : "") + body;
    }

    /// <summary>解析用户直接输入的数字（容忍前后空白和尾部单位），收进 [min, max]。</summary>
    public static bool TryParse(string? text, double min, double max, out double value)
    {
        value = 0;
        if (string.IsNullOrWhiteSpace(text)) return false;
        string s = text.Trim();
        // 去掉常见的单位后缀，方便用户直接修改带单位的文本
        int end = s.Length;
        while (end > 0 && !char.IsAsciiDigit(s[end - 1]) && s[end - 1] != '.') end--;
        if (end == 0) return false;
        string num = s[..end].Trim();
        if (!double.TryParse(num, NumberStyles.Float, CultureInfo.InvariantCulture, out double parsed)
            || double.IsNaN(parsed) || double.IsInfinity(parsed))
        {
            return false;
        }
        value = Math.Clamp(parsed, min, Math.Max(min, max));
        return true;
    }
}
