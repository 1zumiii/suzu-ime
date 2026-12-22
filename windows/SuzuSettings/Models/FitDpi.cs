namespace SuzuSettings.Models;

/// <summary>
/// 预览图有大小上限。按要求的精细度放不下时逐步降低，直到放得下或降到 96；
/// 同样的内容下次直接用上次找到的，不必每帧重试。
/// </summary>
public sealed class FitDpi<TKey> where TKey : IEquatable<TKey>
{
    public const uint Lowest = 96;

    private TKey? _key;
    private uint _dpi;

    /// <param name="render">按给定的精细度画一张，并说明放不放得下。</param>
    public TResult Find<TResult>(TKey key, uint wanted, Func<uint, (TResult Result, bool Fits)> render)
    {
        uint dpi = _dpi != 0 && key.Equals(_key) ? Math.Min(_dpi, wanted) : wanted;
        while (true)
        {
            var (result, fits) = render(dpi);
            if (fits || dpi <= Lowest)
            {
                (_key, _dpi) = (key, dpi);
                return result;
            }
            dpi = Math.Max(Lowest, dpi * 3 / 4);
        }
    }
}
