using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>九宫格里的一格（分块边框编辑器）。</summary>
public sealed record FramePieceCell(string Key, string Title, bool HasImage, string ImagePath, bool IsSelected, bool IsCorner);

/// <summary>外观页“个性装饰”的边缘装饰：整张图九宫格，或八个位置分别导入（Mac 的 FrameSection、SkinStore）。</summary>
public sealed partial class AppearanceViewModel
{
    // ---------------------------------------------------------------- 导入方式

    /// <summary>导入方式：0 整张图，1 分块。</summary>
    public int FrameModeIndex
    {
        get => IsFramePieces ? 1 : 0;
        set
        {
            if (value is < 0 or > 1) return;
            SetX("frame_mode", value == 1 ? "pieces" : "whole");
        }
    }

    public bool IsFramePieces => T("frame_mode") == "pieces";

    public bool IsFrameWhole => !IsFramePieces;

    // ---------------------------------------------------------------- 整张图

    public bool HasFrameImage => T("frame_image").Length > 0;

    public bool HasFrameSource => T("frame_source").Length > 0;

    /// <summary>分割线、铺设方式和缩放：整张图模式下有图时显示。</summary>
    public bool ShowFrameControls => IsFrameWhole && HasFrameImage;

    public bool FramePixelated => F("frame_pixelated");

    public bool FrameNotPixelated => !FramePixelated;

    public string FrameInfo => FramePixelated ? "像素画" : "图片";

    public bool FrameRemoveBackground
    {
        get => F("frame_remove_background");
        set
        {
            if (value == FrameRemoveBackground || SkinBusy || !HasFrameSource) return;
            _ = ReprocessAsync("frame", "frame_remove_background", value);
        }
    }

    public bool FrameRestorePixels
    {
        get => F("frame_restore_pixels");
        set
        {
            if (value == FrameRestorePixels || SkinBusy || !HasFrameSource) return;
            _ = ReprocessAsync("frame", "frame_restore_pixels", value);
        }
    }

    /// <summary>普通图片的缩放：frame_scale × 200，50%～400%，步长 5。</summary>
    public double FrameScalePercent
    {
        get => Math.Round(N("frame_scale") * 200);
        set
        {
            if (double.IsNaN(value)) return;
            SetNumber("frame_scale", Math.Clamp(Math.Round(value / 5) * 5, 50, 400) / 200);
        }
    }

    /// <summary>像素画的缩放：整数倍 1～8，每个像素画成 1～8 px。</summary>
    public double FrameScaleTimes
    {
        get => Math.Round(N("frame_scale"));
        set
        {
            if (double.IsNaN(value)) return;
            SetNumber("frame_scale", Math.Clamp(Math.Round(value), 1, 8));
        }
    }

    public double FrameSliceTop
    {
        get => N("frame_slice_top");
        set => SetSlice("frame_slice_top", value);
    }

    public double FrameSliceRight
    {
        get => N("frame_slice_right");
        set => SetSlice("frame_slice_right", value);
    }

    public double FrameSliceBottom
    {
        get => N("frame_slice_bottom");
        set => SetSlice("frame_slice_bottom", value);
    }

    public double FrameSliceLeft
    {
        get => N("frame_slice_left");
        set => SetSlice("frame_slice_left", value);
    }

    private void SetSlice(string key, double value)
    {
        if (double.IsNaN(value)) return;
        SetNumber(key, Math.Clamp(Math.Round(value), 0, 128));
    }

    /// <summary>铺设方式：0 平铺，1 拉伸。</summary>
    public int FrameEdgeIndex
    {
        get => T("frame_edge") == "stretch" ? 1 : 0;
        set
        {
            if (value is < 0 or > 1) return;
            SetX("frame_edge", value == 1 ? "stretch" : "tile");
        }
    }

    public Task ImportFrameAsync(string path) =>
        ProcessFrameAsync(path, null, F("frame_remove_background"), F("frame_restore_pixels"));

    public Task ClearFrameAsync() => ClearAsync(
        new Dictionary<string, object> { ["frame_image"] = "", ["frame_source"] = "" });

    /// <summary>不再用边框图片，整张的和分块的都算。图片文件留着，撤销时还要用。</summary>
    private void DropFrameImages() => SetAll(AppearanceSchema.Pieces.SelectMany(p => new[] { "frame_piece_" + p.Key, "frame_piece_" + p.Key + "_source" })
        .Append("frame_image").Append("frame_source").Select(k => new KeyValuePair<string, object>(k, "")));

    /// <summary>自动识别分割线（服务端 skin.slices）。</summary>
    public async Task AutoFrameSlicesAsync()
    {
        if (!CanEditSkins || !HasFrameImage) return;
        var (slices, error) = await RunSkinJobAsync(() => _service.ReadSkinSlicesAsync(T("frame_image")));
        if (slices == null)
        {
            ShowSkinError(error);
            return;
        }
        SetSlices(slices);
        ScheduleSave();
    }

    private void SetSlices(SkinSlices s)
    {
        SetX("frame_slice_top", (double)s.Top, save: false);
        SetX("frame_slice_right", (double)s.Right, save: false);
        SetX("frame_slice_bottom", (double)s.Bottom, save: false);
        SetX("frame_slice_left", (double)s.Left, save: false);
    }

    /// <summary>
    /// 处理整张边框图：分割线换成自动识别的结果；第一次导入时缩放按图片种类取初值（像素画 2×，普通图片 100%）。
    /// </summary>
    private async Task ProcessFrameAsync(
        string? path, string? source, bool removeBackground, bool restorePixels, string? flagKey = null, bool flag = false)
    {
        if (!CanEditSkins) return;
        SkinImportResult r = await RunSkinJobAsync(() =>
            _service.ImportSkinAsync(new SkinImportRequest("frame", path, source, removeBackground, restorePixels)));
        if (!r.Ok)
        {
            ShowSkinError(r.Error);
            if (flagKey != null) NotifyKey(flagKey);
            return;
        }
        Remember(r);
        var changes = new Dictionary<string, object>
        {
            ["frame_image"] = r.Image,
            ["frame_source"] = r.Source,
            ["frame_pixelated"] = r.Pixelated,
        };
        if (r.Slices is SkinSlices s)
        {
            changes["frame_slice_top"] = (double)s.Top;
            changes["frame_slice_right"] = (double)s.Right;
            changes["frame_slice_bottom"] = (double)s.Bottom;
            changes["frame_slice_left"] = (double)s.Left;
        }
        if (!HasFrameImage) changes["frame_scale"] = r.Pixelated ? 2.0 : 0.5;
        if (flagKey != null) changes[flagKey] = flag;
        await CommitSkinChangeAsync(changes,
            obsolete: new[] { T("frame_image"), T("frame_source") },
            created: path != null ? new[] { r.Image, r.Source } : new[] { r.Image });
    }

    // ---------------------------------------------------------------- 分块

    private string? _selectedPiece;

    private static readonly Dictionary<string, string> PieceTitles = new()
    {
        ["top_left"] = "左上角", ["top"] = "上边", ["top_right"] = "右上角", ["left"] = "左边",
        ["right"] = "右边", ["bottom_left"] = "左下角", ["bottom"] = "下边", ["bottom_right"] = "右下角",
    };

    private bool HasPieceImage(string piece) => T("frame_piece_" + piece).Length > 0;

    private string? FirstPieceWithImage() =>
        AppearanceSchema.Pieces.Select(p => p.Key).FirstOrDefault(HasPieceImage);

    public int PieceCount => AppearanceSchema.Pieces.Count(p => HasPieceImage(p.Key));

    public string PieceCountText => $"已设置 {PieceCount} / 8 个位置";

    /// <summary>九宫格的八格，按 Pieces 的顺序（左上、上、右上、左、右、左下、下、右下）。</summary>
    public IReadOnlyList<FramePieceCell> PieceCells => AppearanceSchema.Pieces.Select(p => new FramePieceCell(
        p.Key, PieceTitles[p.Key], HasPieceImage(p.Key), SkinPath(T("frame_piece_" + p.Key)),
        p.Key == _selectedPiece, p.Key.Contains('_'))).ToList();

    /// <summary>选中的位置（键名），没选时为 null。</summary>
    public string? SelectedPiece
    {
        get => _selectedPiece;
        set
        {
            if (value != null && !PieceTitles.ContainsKey(value)) return;
            if (value == _selectedPiece) return;
            _selectedPiece = value;
            NotifyPieces();
        }
    }

    public bool HasSelectedPiece => _selectedPiece != null;

    public string SelectedPieceTitle => _selectedPiece == null ? "选择一条边或一个角" : PieceTitles[_selectedPiece];

    public bool SelectedPieceExists => _selectedPiece != null && HasPieceImage(_selectedPiece);

    public string SelectedPieceButtonText => SelectedPieceExists ? "更换…" : "选择图片…";

    /// <summary>四边才有铺设方式，四角没有。</summary>
    public bool ShowPieceEdge => SelectedPieceExists && !_selectedPiece!.Contains('_');

    private string Part(string field) => "frame_part_" + _selectedPiece + "_" + field;

    private bool PiecePixelated => _selectedPiece != null && F(Part("pixelated"));

    /// <summary>铺设方式：0 平铺，1 拉伸。</summary>
    public int PieceEdgeIndex
    {
        get => _selectedPiece != null && T(Part("edge")) == "tile" ? 0 : 1;
        set
        {
            if (value is < 0 or > 1 || !SelectedPieceExists) return;
            SetX(Part("edge"), value == 0 ? "tile" : "stretch");
        }
    }

    /// <summary>缩放滑块：像素画按整数倍 1～8×，普通图片按 scale × 200 的百分比 50～400%。</summary>
    public double PieceScale
    {
        get => _selectedPiece == null ? 100 : Math.Round(N(Part("scale")) * (PiecePixelated ? 1 : 200));
        set
        {
            if (double.IsNaN(value) || !SelectedPieceExists) return;
            double scale = PiecePixelated
                ? Math.Clamp(Math.Round(value), 1, 8)
                : Math.Clamp(Math.Round(value / 5) * 5, 50, 400) / 200;
            SetNumber(Part("scale"), scale);
        }
    }

    public double PieceScaleMin => PiecePixelated ? 1 : 50;
    public double PieceScaleMax => PiecePixelated ? 8 : 400;
    public double PieceScaleStep => PiecePixelated ? 1 : 5;
    public string PieceScaleUnit => PiecePixelated ? "×" : "%";

    public double PieceX
    {
        get => _selectedPiece == null ? 0 : N(Part("x"));
        set
        {
            if (SelectedPieceExists) SetNumber(Part("x"), Math.Round(value * 2) / 2);
        }
    }

    public double PieceY
    {
        get => _selectedPiece == null ? 0 : N(Part("y"));
        set
        {
            if (SelectedPieceExists) SetNumber(Part("y"), Math.Round(value * 2) / 2);
        }
    }

    public bool PieceRemoveBackground
    {
        get => _selectedPiece != null && F(Part("remove_background"));
        set
        {
            if (value == PieceRemoveBackground || !SelectedPieceExists) return;
            _ = ReprocessPieceAsync(_selectedPiece!, new Dictionary<string, object> { ["remove_background"] = value });
        }
    }

    public bool PieceRestorePixels
    {
        get => _selectedPiece != null && F(Part("restore_pixels"));
        set
        {
            if (value == PieceRestorePixels || !SelectedPieceExists) return;
            _ = ReprocessPieceAsync(_selectedPiece!, new Dictionary<string, object> { ["restore_pixels"] = value });
        }
    }

    /// <summary>位置或分块参数变了，重读编辑器里的所有绑定。仅图片或选中项变化时才通知九宫格缩略图重绘（C9）。</summary>
    private void NotifyPieces(bool cellsChanged = true)
    {
        if (_loading) return;
        if (cellsChanged) OnPropertyChanged(nameof(PieceCells));
        foreach (string name in PieceProperties) OnPropertyChanged(name);
    }

    private static readonly string[] PieceProperties =
    {
        nameof(PieceCount), nameof(PieceCountText), nameof(SelectedPiece), nameof(HasSelectedPiece),
        nameof(SelectedPieceTitle), nameof(SelectedPieceExists), nameof(SelectedPieceButtonText), nameof(ShowPieceEdge),
        nameof(PieceEdgeIndex), nameof(PieceScale), nameof(PieceScaleMin), nameof(PieceScaleMax), nameof(PieceScaleStep),
        nameof(PieceScaleUnit), nameof(PieceX), nameof(PieceY), nameof(PieceRemoveBackground), nameof(PieceRestorePixels),
    };

    /// <summary>给选中的位置导入图片，处理参数沿用这个位置现有的设置。</summary>
    public Task ImportPieceAsync(string path)
    {
        if (_selectedPiece == null) return Task.CompletedTask;
        return ProcessPieceAsync(_selectedPiece, path, null, CurrentPart(_selectedPiece));
    }

    /// <summary>移除选中位置的图片和它的分块参数。</summary>
    public Task ClearPieceAsync()
    {
        if (_selectedPiece == null || !SelectedPieceExists) return Task.CompletedTask;
        string piece = _selectedPiece;
        var changes = new Dictionary<string, object>
        {
            ["frame_piece_" + piece] = "",
            ["frame_piece_" + piece + "_source"] = "",
        };
        foreach (var (field, value) in DefaultPart(piece)) changes["frame_part_" + piece + "_" + field] = value;
        return ClearAsync(changes);
    }

    /// <summary>恢复选中位置的默认设置：分块参数回到默认，从原图重新处理。</summary>
    public Task ResetPieceAsync()
    {
        if (_selectedPiece == null || !SelectedPieceExists) return Task.CompletedTask;
        return ReprocessPieceAsync(_selectedPiece, DefaultPart(_selectedPiece), replaceAll: true);
    }

    private static readonly string[] PartFields = { "scale", "x", "y", "edge", "pixelated", "remove_background", "restore_pixels" };

    private Dictionary<string, object> CurrentPart(string piece) =>
        PartFields.ToDictionary(f => f, f => X("frame_part_" + piece + "_" + f));

    private static Dictionary<string, object> DefaultPart(string piece) =>
        PartFields.ToDictionary(f => f, f => AppearanceExtras.DefaultOf("frame_part_" + piece + "_" + f));

    private Task ReprocessPieceAsync(string piece, IReadOnlyDictionary<string, object> edit, bool replaceAll = false)
    {
        string source = T("frame_piece_" + piece + "_source");
        if (source.Length == 0 || !CanEditSkins)
        {
            NotifyPieces();   // 开关弹回去
            return Task.CompletedTask;
        }
        Dictionary<string, object> part = replaceAll ? DefaultPart(piece) : CurrentPart(piece);
        foreach (var (k, v) in edit) part[k] = v;
        return ProcessPieceAsync(piece, null, source, part);
    }

    /// <summary>
    /// 处理一块边框图。图片种类变了（像素画或普通图片）时，缩放按新种类回到初值（像素画 2×，普通图片 100%）。
    /// </summary>
    private async Task ProcessPieceAsync(string piece, string? path, string? source, Dictionary<string, object> part)
    {
        if (!CanEditSkins) return;
        SkinImportResult r = await RunSkinJobAsync(() => _service.ImportSkinAsync(new SkinImportRequest(
            "piece", path, source, part["remove_background"] is true, part["restore_pixels"] is true)));
        if (!r.Ok)
        {
            ShowSkinError(r.Error);
            NotifyPieces();
            return;
        }
        Remember(r);
        if (part["pixelated"] is bool px && px != r.Pixelated)
        {
            part["pixelated"] = r.Pixelated;
            part["scale"] = r.Pixelated ? 2.0 : 0.5;
        }
        string imageKey = "frame_piece_" + piece, sourceKey = imageKey + "_source";
        var changes = new Dictionary<string, object> { [imageKey] = r.Image, [sourceKey] = r.Source };
        foreach (var (field, value) in part) changes["frame_part_" + piece + "_" + field] = value;
        await CommitSkinChangeAsync(changes,
            obsolete: new[] { T(imageKey), T(sourceKey) },
            created: path != null ? new[] { r.Image, r.Source } : new[] { r.Image });
        NotifyPieces();
    }
}
