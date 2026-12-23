using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 分别设置描边的四边和四角。普通样式的候选框、选中框和场景里的底板共用，各自说明怎么读、怎么改。
/// 界面是一排图标：选一个位置，调它的粗细；边还可以调占多长，其余归两头的角。
/// </summary>
public sealed class StrokeModel : ObservableObject
{
    public static readonly StrokeParts Empty = new(false, new double[4], new double[4], new[] { 0.8, 0.8, 0.8, 0.8 }, false);

    private const string Sides = "sides", Corners = "corners", Spans = "spans";

    /// <summary>按所在方位从左到右、从上到下。Side、Corner 是边和角的序号，-1 为不是。</summary>
    public static readonly IReadOnlyList<(string Name, int Side, int Corner)> Cells = new[]
    {
        ("左上角", -1, 0), ("上边", 0, -1), ("右上角", -1, 1),
        ("左边", 3, -1), ("全部", -1, -1), ("右边", 1, -1),
        ("左下角", -1, 3), ("下边", 2, -1), ("右下角", -1, 2),
    };
    public const int All = 4;

    private readonly Func<StrokeParts> _read;
    private readonly Action<bool> _segment, _round;
    private readonly Action<IReadOnlyList<(string Group, int Index)>, double> _set;
    private readonly Action _leftBar;
    private int _selected = All;

    public StrokeModel(Func<StrokeParts> read, Action<bool> segment, Action<IReadOnlyList<(string Group, int Index)>, double> set,
        Action<bool> round, Action leftBar)
    {
        _read = read;
        _segment = segment;
        _set = set;
        _round = round;
        _leftBar = leftBar;
    }

    /// <summary>值变了，界面重读。</summary>
    public void Refresh() => OnPropertyChanged(string.Empty);

    public bool Segmented
    {
        get => _read().Segmented;
        set
        {
            if (value != Segmented) _segment(value);
        }
    }

    public bool Round
    {
        get => _read().Round;
        set
        {
            if (Segmented && value != Round) _round(value);
        }
    }

    /// <summary>选中的位置。只在界面里切换，不保存。</summary>
    public int Selected
    {
        get => _selected;
        set
        {
            if (value < 0 || value >= Cells.Count || value == _selected) return;
            _selected = value;
            Refresh();
        }
    }

    public string SelectedName => Cells[_selected].Name;

    /// <summary>一个位置的粗细；“全部”取最粗的。</summary>
    public double WidthOf(int cell)
    {
        StrokeParts p = _read();
        var (_, side, corner) = Cells[cell];
        return side >= 0 ? p.Sides[side] : corner >= 0 ? p.Corners[corner] : p.Sides.Concat(p.Corners).Max();
    }

    public double Width
    {
        get => WidthOf(_selected);
        set
        {
            if (double.IsNaN(value) || !Segmented || value == Width) return;
            var (_, side, corner) = Cells[_selected];
            _set(side >= 0 ? new[] { (Sides, side) } : corner >= 0 ? new[] { (Corners, corner) }
                : Enumerable.Range(0, 4).SelectMany(i => new[] { (Sides, i), (Corners, i) }).ToList(), value);
        }
    }

    /// <summary>角没有长度可调：它占的就是相邻两边让出来的部分。</summary>
    public bool HasSpan => Cells[_selected].Corner < 0;

    /// <summary>边占的长度，百分比：100 时画到两头圆角的正中。</summary>
    public double Span
    {
        get => HasSpan ? Math.Round((Cells[_selected].Side is >= 0 and int side ? _read().Spans[side] : _read().Spans.Max()) * 100) : 0;
        set
        {
            if (double.IsNaN(value) || !Segmented || !HasSpan || value == Span) return;
            int side = Cells[_selected].Side;
            _set(side >= 0 ? new[] { (Spans, side) } : Enumerable.Range(0, 4).Select(i => (Spans, i)).ToList(), Math.Round(value / 100, 4));
        }
    }

    /// <summary>某条边的长度比例（0～1）；角返回 0。</summary>
    public double SpanOf(int cell)
    {
        int side = Cells[cell].Side;
        return side >= 0 ? _read().Spans[side] : 0;
    }

    /// <summary>只留左侧一段短竖条。</summary>
    public void LeftBar()
    {
        _leftBar();
        _selected = 3;
        Refresh();
    }

    /// <summary>切回四边统一的完整边框；原本全为 0 时给一个可见的默认粗细。</summary>
    public void Whole()
    {
        // 整圈的粗细不在 Sides 里，先展开成边和角，才知道现在有没有描边；旧的“只分四边”也一并收成整圈
        if (!Segmented) _segment(true);
        if (WidthOf(All) <= 0) _set(Enumerable.Range(0, 4).SelectMany(i => new[] { (Sides, i), (Corners, i) }).ToList(), 1.5);
        _segment(false);
        _selected = All;
        Refresh();
    }

    /// <summary>只留底部一条细线。</summary>
    public void BottomLine()
    {
        if (!Segmented) _segment(true);
        _set(new[] { (Sides, 0), (Sides, 1), (Sides, 3), (Corners, 0), (Corners, 1), (Corners, 2), (Corners, 3) }, 0);
        _set(new[] { (Sides, 2) }, 2);
        _set(new[] { (Spans, 2) }, 1);
        if (Round) _round(false);
        _selected = 7;
        Refresh();
    }

    /// <summary>只留四个圆角括弧。</summary>
    public void CornersOnly()
    {
        if (!Segmented) _segment(true);
        _set(Enumerable.Range(0, 4).Select(i => (Sides, i)).ToList(), 0);
        _set(Enumerable.Range(0, 4).Select(i => (Corners, i)).ToList(), 2);
        _set(Enumerable.Range(0, 4).Select(i => (Spans, i)).ToList(), 0.7);
        if (!Round) _round(true);
        _selected = All;
        Refresh();
    }
}
