using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.Services.ThemeKit;

namespace SuzuSettings.ViewModels;

/// <summary>预览里的一块边框装饰，坐标相对候选框（左上角为原点，向下为正）。四边的宽或高为 null 时跟随候选框。</summary>
public sealed record FramePiecePreview(
    string Piece, string ImagePath, double Width, double Height, double OffsetX, double OffsetY, bool Stretch, bool Pixelated);

/// <summary>
/// 设置页预览里的个性装饰。图片路径是 skins 目录下的完整路径，没有时为空串。
/// 视图据此叠加背景、蒙版、边框和挂件；装饰关闭时 Enabled 为 false，其余字段照常给出。
/// </summary>
public sealed record DecorPreview(
    bool Enabled,
    string BackgroundPath,
    string BackgroundFit,
    double BackgroundAlign,
    bool BackgroundRepeat,
    bool BackgroundPixelated,
    string MaskColor,
    double MaskOpacity,
    string WidgetPath,
    double WidgetHeight,
    double WidgetAnchor,
    double WidgetX,
    double WidgetY,
    bool WidgetPixelated,
    string FramePath,
    double FrameScale,
    double SliceTop,
    double SliceRight,
    double SliceBottom,
    double SliceLeft,
    bool FrameStretch,
    bool FramePixelated,
    IReadOnlyList<FramePiecePreview> Pieces,
    SkinImageInfo? BackgroundSize = null,
    SkinImageInfo? WidgetSize = null,
    SkinImageInfo? FrameSize = null,
    bool BackgroundScroll = false,
    double BackgroundScrollSpeed = 12,
    bool WidgetFlipped = false)
{
    public static readonly DecorPreview None = new(false, "", "height", 0, false, false, "#000000", 0, "", 40, 0, 8, 0, false,
        "", 1, 0, 0, 0, 0, false, false, Array.Empty<FramePiecePreview>());

    public bool HasBackground => BackgroundPath.Length > 0;
    public bool HasWidget => WidgetPath.Length > 0;
    public bool HasWholeFrame => FramePath.Length > 0;

    /// <summary>挂件的显示宽度：高 WidgetHeight，宽按图片比例取整（与候选框的 WidgetWidth 相同）。</summary>
    public double WidgetWidth =>
        WidgetSize is { Width: > 0, Height: > 0 } s ? Math.Round(WidgetHeight * s.Width / s.Height) : WidgetHeight;
}

/// <summary>外观页的外观包（导入、导出、恢复上一次）、用户目录和装饰预览。</summary>
public sealed partial class AppearanceViewModel
{
    /// <summary>用户数据目录（suzu_appearance.json 所在处）。读不到服务状态时用默认位置。</summary>
    private string? _userDir;

    /// <summary>用户数据目录；页面还没读到时为 null。方寸画廊据此找 gallery\ 目录。</summary>
    public string? UserDir => string.IsNullOrEmpty(_userDir) ? null : _userDir;

    /// <summary>skins 目录（与服务端、候选框的 SkinsDir 相同）。</summary>
    public string? SkinsDir => string.IsNullOrEmpty(_userDir) ? null : Path.Combine(_userDir, "skins");

    private string SkinPath(string name) => name.Length == 0 || SkinsDir is not string dir ? "" : Path.Combine(dir, name);

    private async Task<string> ReadUserDirAsync()
    {
        try
        {
            var (status, info) = await _service.GetStatusAsync();
            if (status == ControlStatus.Ok && !string.IsNullOrWhiteSpace(info?.UserDir)) return info.UserDir;
        }
        catch (Exception ex) when (ex is IOException or TimeoutException or InvalidOperationException)
        {
        }
        return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "rime");
    }

    // ---------------------------------------------------------------- 装饰预览

    [ObservableProperty]
    private DecorPreview _decor = DecorPreview.None;

    private DecorPreview BuildDecorPreview()
    {
        var pieces = new List<FramePiecePreview>();
        bool piecesMode = IsFramePieces;
        if (piecesMode)
        {
            foreach (var (piece, _) in AppearanceSchema.Pieces)
            {
                string image = T("frame_piece_" + piece);
                if (image.Length == 0 || LookupImageInfo(image) is not SkinImageInfo info) continue;
                string p = "frame_part_" + piece + "_";
                double scale = N(p + "scale");
                pieces.Add(new FramePiecePreview(piece, SkinPath(image), info.Width * scale, info.Height * scale,
                    N(p + "x"), -N(p + "y"), T(p + "edge") != "tile", F(p + "pixelated")));
            }
        }
        return new DecorPreview(
            Enabled: F("decorations_enabled"),
            BackgroundPath: SkinPath(T("background_image")),
            BackgroundFit: T("background_fit"),
            BackgroundAlign: N("background_align"),
            BackgroundRepeat: F("background_repeat"),
            BackgroundPixelated: F("background_pixelated"),
            MaskColor: T("background_mask_color"),
            MaskOpacity: N("background_mask_opacity"),
            WidgetPath: SkinPath(T("widget_image")),
            WidgetHeight: N("widget_size"),
            WidgetAnchor: N("widget_anchor"),
            WidgetX: N("widget_x"),
            WidgetY: -N("widget_y"),
            WidgetPixelated: F("widget_pixelated"),
            FramePath: piecesMode ? "" : SkinPath(T("frame_image")),
            FrameScale: N("frame_scale"),
            SliceTop: N("frame_slice_top"),
            SliceRight: N("frame_slice_right"),
            SliceBottom: N("frame_slice_bottom"),
            SliceLeft: N("frame_slice_left"),
            FrameStretch: T("frame_edge") == "stretch",
            FramePixelated: F("frame_pixelated"),
            Pieces: pieces,
            BackgroundSize: SizeOf(T("background_image")),
            WidgetSize: SizeOf(T("widget_image")),
            FrameSize: piecesMode ? null : SizeOf(T("frame_image")),
            BackgroundScroll: F("background_scroll"),
            BackgroundScrollSpeed: N("background_scroll_speed"),
            WidgetFlipped: F("widget_flipped"));
    }

    private SkinImageInfo? SizeOf(string image) => image.Length == 0 ? null : LookupImageInfo(image);

    // ---------------------------------------------------------------- 外观包

    /// <summary>换主题前的样子，可以从菜单恢复。只在本次打开设置期间有效（与 Mac 相同）。</summary>
    private AppearanceSettings? _previous;

    /// <summary>那时自制场景的内容（场景可能就地改过），以及用的是哪张卡片。</summary>
    private string _previousScene = "";
    private string? _previousTheme;

    /// <summary>最近套用的主题原样。连着换几个主题看看时，<see cref="_previous"/> 仍是最后一次自己调过的样子。</summary>
    private AppearanceSettings? _applied;
    private string _appliedScene = "";

    /// <summary>画廊视图模型，供绘境资源库列出并直接套用已安装的外观包。</summary>
    public GalleryViewModel? Gallery { get; set; }

    /// <summary>外观页右上角“保存到方寸画廊”由组合根注入到画廊视图模型。</summary>
    public Func<string, string, Task>? SaveToGallery { get; set; }

    /// <summary>“保存到方寸画廊”弹窗的默认名称。</summary>
    public Func<string>? DefaultGallerySaveName { get; set; }

    /// <summary>外观页右上角“去方寸画廊找外观”：切到画廊页，由组合根注入。</summary>
    public Action? OpenGallery { get; set; }

    public bool CanRestorePrevious => _previous != null;

    /// <summary>画布上还是刚套用的主题，没再改过：这时撤销就是回到套用之前。</summary>
    private bool CanUndoTheme => _previous != null && ToSettings() == _applied && SceneDraft.Text == _appliedScene;

    /// <summary>
    /// 导入外观包：图片写进 skins（换成本机新文件名），外观换成包里的，行为项和另一套基础样式保留本机的。
    /// 原来的图片不删，方便恢复上一次的外观。
    /// </summary>
    public async Task ImportThemeAsync(string zipPath)
    {
        await ApplyPackageAsync(() => AppearanceArchive.Read(zipPath), "导入失败", "已套用主题");
    }

    /// <summary>
    /// 应用方寸画廊里的一项外观：读画廊文件夹里的外观包，走与导入外观包相同的流程（展示图交服务端 skin.normalize）。
    /// 成功时返回应用后的外观（画廊据此标“当前使用”），失败或外观在读包期间被改动时返回 null（已提示）。
    /// </summary>
    public Task<AppearanceSettings?> ApplyGalleryThemeAsync(GalleryThemeItem item, string title = "已套用主题") =>
        ApplyPackageAsync(() => AppearanceArchive.ReadFolder(item.Folder), "应用失败", title + "：" + item.Meta.Name);

    /// <summary>
    /// 把当前外观打成外观包文件表，供方寸画廊保存或覆盖（Mac ThemeArchive.snapshot）。外观页没读到外观、正在处理图片时返回 null。
    /// author 写进包里的 appearance.json，随包流转。
    /// </summary>
    public async Task<(IReadOnlyDictionary<string, byte[]> Package, AppearanceSettings Current)?> SnapshotForGalleryAsync(string author = "")
    {
        if (!_loaded || SkinBusy || SkinsDir is not string skinsDir) return null;
        AppearanceSettings s = ToSettings();
        AppearanceColors colors = DisplayColors;
        Func<PackagedScene?> scene = SceneToPackage();
        return await RunSkinJobAsync(async () =>
        {
            try
            {
                Dictionary<string, byte[]> package = await Task.Run(() => AppearanceArchive.BuildPackage(s, colors, skinsDir, author, scene()));
                return ((IReadOnlyDictionary<string, byte[]>)package, s);
            }
            catch (Exception ex) when (IsArchiveError(ex))
            {
                Feedback.Show(FeedbackSeverity.Error, "保存失败", ArchiveMessage(ex));
                return ((IReadOnlyDictionary<string, byte[]>, AppearanceSettings)?)null;
            }
        });
    }

    private async Task<AppearanceSettings?> ApplyPackageAsync(Func<AppearanceArchive.Contents> readPackage, string failTitle, string successTitle)
    {
        if (!_loaded || SkinBusy || SkinsDir is not string skinsDir) return null;
        AppearanceSettings current = ToSettings();
        string currentScene = SceneDraft.Text;
        return await RunSkinJobAsync(async () =>
        {
            AppearanceArchive.Contents contents;
            try
            {
                contents = await Task.Run(readPackage);
            }
            catch (Exception ex) when (IsArchiveError(ex))
            {
                Feedback.Show(FeedbackSeverity.Error, failTitle, ArchiveMessage(ex));
                return null;
            }
            if (ToSettings() != current)
            {
                Feedback.Show(FeedbackSeverity.Warning, failTitle, "样式刚刚改过，请重试");
                return null;
            }
            AppearanceSettings next = AppearanceFormat.AdoptOtherStyle(contents.Settings, current) with
            {
                Layout = current.Layout,
                PageSize = current.PageSize,
                ShowComment = current.ShowComment,
            };
            // 展示图逐张交给服务端 skin.normalize 按用途缩放重编码（像素画挂件顺便生成 SVG），原图直接写入 skins（C4）
            Dictionary<string, object> flat = AppearanceFormat.ToFlat(next);
            var createdSkins = new List<string>();
            string? createdScene = null;
            var normalizedByLocal = new Dictionary<string, string>();
            string tempDir = Path.Combine(Path.GetTempPath(), "suzu-theme-" + Guid.NewGuid().ToString("N"));
            try
            {
                Directory.CreateDirectory(tempDir);
                Directory.CreateDirectory(skinsDir);

                foreach (var (key, role, pixelKey) in DisplayImageSlots())
                {
                    if (flat.GetValueOrDefault(key) is not string { Length: > 0 } local) continue;
                    if (!contents.Images.TryGetValue(local, out byte[]? bytes)) continue;
                    if (!normalizedByLocal.TryGetValue(local, out string? normName))
                    {
                        string tmpFile = Path.Combine(tempDir, local);
                        await File.WriteAllBytesAsync(tmpFile, bytes);
                        bool pixelated = flat.GetValueOrDefault(pixelKey) is true;
                        SkinImportResult res = await _service.NormalizeSkinAsync(role, tmpFile, pixelated);
                        if (!res.Ok)
                        {
                            await _service.RemoveSkinsAsync(createdSkins);
                            Feedback.Show(FeedbackSeverity.Error, failTitle, res.Error ?? "无法处理主题包中的图片");
                            return null;
                        }
                        Remember(res);
                        normName = res.Image;
                        normalizedByLocal[local] = normName;
                        createdSkins.Add(normName);
                    }
                    flat[key] = normName;
                }

                foreach (var (key, bytes) in SourceImages(flat, contents.Images))
                {
                    string local = (string)flat[key];
                    string dstPath = Path.Combine(skinsDir, local);
                    await Task.Run(() =>
                    {
                        using var f = new FileStream(dstPath, FileMode.CreateNew, FileAccess.Write);
                        f.Write(bytes);
                    });
                    createdSkins.Add(local);
                }

                if (contents.Scene is { } scene && UserDir is { } userDir)
                {
                    await FlushScenesAsync();   // 先写完手头的改动，下面按文件内容认同一个场景
                    string sceneId = await Task.Run(() => ScenePackage.Install(userDir, scene, out createdScene));
                    _droppedScenes.Remove(sceneId);   // 刚撤销掉、还没删的那份又用上了
                    flat["scene_theme"] = sceneId;
                }
                next = AppearanceFormat.FromFlat(flat!);
            }
            catch (Exception ex) when (IsArchiveError(ex))
            {
                await _service.RemoveSkinsAsync(createdSkins);
                Feedback.Show(FeedbackSeverity.Error, failTitle, ArchiveMessage(ex));
                return null;
            }
            finally
            {
                try { if (Directory.Exists(tempDir)) Directory.Delete(tempDir, recursive: true); } catch (IOException) { }
            }

            var (ok, error) = await SaveUnderGateAsync(next);
            if (!ok)
            {
                await _service.RemoveSkinsAsync(createdSkins);
                if (createdScene != null) DeleteSceneFile(Path.GetFileNameWithoutExtension(createdScene));
                Feedback.Show(FeedbackSeverity.Error, failTitle, error ?? "外观没有保存");
                return null;
            }
            if (_previous == null || current != _applied || currentScene != _appliedScene)
                (_previous, _previousScene, _previousTheme) = (current, currentScene, Gallery?.ActiveId);
            ApplySettings(next);
            (_applied, _appliedScene) = (ToSettings(), SceneDraft.Text);
            ResetHistory();
            OnPropertyChanged(nameof(CanRestorePrevious));
            await PruneSkinsAsync();
            AppearanceSettings? applied = _applied;
            // 提示还在时又换了主题或恢复过，这个按钮就不再起作用
            Feedback.Show(FeedbackSeverity.Success, successTitle, "", "撤销",
                () => ReferenceEquals(applied, _applied) ? RestorePreviousAsync() : Task.CompletedTask);
            return (AppearanceSettings?)next;
        });
    }

    private static IEnumerable<(string Key, string Role, string PixelKey)> DisplayImageSlots()
    {
        yield return ("background_image", "background", "background_pixelated");
        yield return ("widget_image", "widget", "widget_pixelated");
        yield return ("frame_image", "frame", "frame_pixelated");
        foreach (string key in AppearanceSchema.FillImages) yield return (key, "widget", "");
        foreach (var (piece, _) in AppearanceSchema.Pieces)
        {
            yield return ("frame_piece_" + piece, "piece", "frame_part_" + piece + "_pixelated");
        }
    }

    private static IEnumerable<(string Key, byte[] Bytes)> SourceImages(
        IReadOnlyDictionary<string, object> flat, IReadOnlyDictionary<string, byte[]> images)
    {
        var seen = new HashSet<string>();
        foreach (string key in SourceImageKeys())
        {
            if (flat.GetValueOrDefault(key) is string { Length: > 0 } local &&
                images.TryGetValue(local, out byte[]? bytes) &&
                seen.Add(local))
            {
                yield return (key, bytes);
            }
        }
    }

    private static IEnumerable<string> SourceImageKeys()
    {
        yield return "background_source";
        yield return "widget_source";
        yield return "frame_source";
        foreach (var (piece, _) in AppearanceSchema.Pieces)
        {
            yield return "frame_piece_" + piece + "_source";
        }
    }

    /// <summary>导出当前外观（含已关闭的装饰引用的图片）。</summary>
    public async Task ExportThemeAsync(string zipPath)
    {
        if (!_loaded || SkinBusy || SkinsDir is not string skinsDir) return;
        AppearanceSettings s = ToSettings();
        AppearanceColors colors = DisplayColors;
        Func<PackagedScene?> scene = SceneToPackage();
        await RunSkinJobAsync(async () =>
        {
            try
            {
                await Task.Run(() => AppearanceArchive.Export(s, colors, skinsDir, zipPath, scene: scene()));
                Feedback.Show(FeedbackSeverity.Success, "主题包已导出", Path.GetFileName(zipPath));
                return true;
            }
            catch (Exception ex) when (IsArchiveError(ex))
            {
                Feedback.Show(FeedbackSeverity.Error, "导出失败", ArchiveMessage(ex));
                return false;
            }
        });
    }

    /// <summary>导出预览动画：候选轮流选中，和 MCP 的 animate 同一套画法。格式看扩展名。</summary>
    public async Task ExportAnimationAsync(string path)
    {
        if (!_loaded || SkinBusy || UserDir is not string folder) return;
        await FlushAsync();
        AppearanceSettings s = ToSettings();
        SceneDocument scene = _scene ?? SceneDocument.Parse("none", """{"version":1,"name":"","materials":{},"slots":{}}""")!;
        scene = SceneDocument.Parse(scene.Id, scene.Text)!;
        var draft = new ThemeDraft("", folder, s, scene);
        Feedback.Show(FeedbackSeverity.Informational, "正在导出预览动画…", "");
        await RunSkinJobAsync(async () =>
        {
            try
            {
                await Task.Run(() =>
                {
                    try { new ThemePreview(draft).Animate(path, ThemePreview.ShowWords); }
                    finally { ThemeEngine.Release(); }
                });
                Feedback.Show(FeedbackSeverity.Success, "预览动画已导出", Path.GetFileName(path));
                return true;
            }
            catch (Exception ex) when (ex is ThemeFailure or IOException or UnauthorizedAccessException)
            {
                Feedback.Show(FeedbackSeverity.Error, "导出失败", ex.Message);
                return false;
            }
        });
    }

    /// <summary>恢复导入外观包之前的外观。</summary>
    public async Task RestorePreviousAsync()
    {
        if (_previous is not AppearanceSettings previous || SkinBusy) return;
        string? theme = _previousTheme;
        bool restored = await RunSkinJobAsync(async () =>
        {
            string scene = previous.Extras.Text("scene_theme");
            if (_previousScene.Length > 0)
            {
                _droppedScenes.Remove(scene);
                _unsavedScenes[scene] = _previousScene;
            }
            var (ok, error) = await SaveUnderGateAsync(previous);
            if (!ok)
            {
                Feedback.Show(FeedbackSeverity.Error, "恢复失败", error ?? "外观没有保存");
                return false;
            }
            _previous = _applied = null;
            ApplySettings(previous);
            ResetHistory();
            OnPropertyChanged(nameof(CanRestorePrevious));
            await PruneSkinsAsync();
            return true;
        });
        if (restored && Gallery is { } gallery) await gallery.ReturnedAsync(theme);
    }

    /// <summary>
    /// 回收 skins 里当前外观和上一次外观都不再引用的图片（Mac pruneSkins，G5）。每次导入或从画廊应用外观都会写一套新图片，
    /// 不回收的话 skins 只增不减。只删 Suzu 按用途命名的文件：外观包原图（01-、02-、03- 开头）和服务端处理出的图
    /// （background-、widget-、frame-、piece- 开头）；像素挂件旁的 SVG 跟着它的 PNG 走。删除失败只留下孤儿文件，不影响外观。
    /// </summary>
    private async Task PruneSkinsAsync()
    {
        if (SkinsDir is not string dir || !Directory.Exists(dir)) return;
        var keep = new HashSet<string>(ReferencedImages(ToSettings()), StringComparer.Ordinal);
        if (_previous is AppearanceSettings prev) keep.UnionWith(ReferencedImages(prev));
        List<string> remove;
        try
        {
            remove = Directory.EnumerateFiles(dir).Select(Path.GetFileName).OfType<string>()
                .Where(n => IsPrunable(n, keep)).ToList();
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return;
        }
        if (remove.Count == 0) return;
        foreach (string n in remove) _imageInfo.Remove(n);
        await _service.RemoveSkinsAsync(remove);
    }

    private static readonly string[] PrunablePrefixes = { "01-", "02-", "03-", "04-", "background-", "widget-", "frame-", "piece-" };

    internal static bool IsPrunable(string name, IReadOnlySet<string> keep)
    {
        if (keep.Contains(name) || !AppearanceSchema.IsValidFileName(name)) return false;
        if (!PrunablePrefixes.Any(p => name.StartsWith(p, StringComparison.Ordinal))) return false;
        if (name.EndsWith(".svg", StringComparison.OrdinalIgnoreCase) && keep.Contains(name[..^4] + ".png")) return false;
        return true;
    }

    /// <summary>外观（含关闭的装饰）引用的全部图片文件名。</summary>
    internal static IEnumerable<string> ReferencedImages(AppearanceSettings s)
    {
        Dictionary<string, object> flat = AppearanceFormat.ToFlat(s);
        return AppearanceSchema.Keys.Where(k => k.Kind == AppearanceKind.File)
            .Select(k => flat.GetValueOrDefault(k.Key) as string ?? "").Where(n => n.Length > 0);
    }

    /// <summary>供页面层未预料异常兜底提示（C1）。</summary>
    public void ReportError(string title, string message) =>
        Feedback.Show(FeedbackSeverity.Error, title, message);

    private static bool IsArchiveError(Exception ex) =>
        ex is AppearanceArchive.InvalidArchiveException or IOException or UnauthorizedAccessException
            or System.IO.InvalidDataException or System.Text.Json.JsonException or FormatException
            or NotSupportedException;

    private static string ArchiveMessage(Exception ex) => ex switch
    {
        AppearanceArchive.InvalidArchiveException => ex.Message,
        System.IO.InvalidDataException or System.Text.Json.JsonException or FormatException => "请选择 Suzu 导出的主题包 ZIP 文件",
        FileNotFoundException => "找不到这个文件",
        _ => ex.Message,
    };
}
