using System.Text;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 场景里的灯光、模型、光环、光晕和贴图。自己保存的场景直接改；内置的和别人的只读，改动存成一份草稿（见 AppearanceViewModel.SceneDrafts.cs）。
/// </summary>
public sealed partial class AppearanceViewModel
{
    /// <summary>当前场景的内容；没有选场景或文件读不出来时为 null。</summary>
    private SceneDocument? _scene;

    /// <summary>改过、还没写进文件的场景：编号到内容。随外观一起保存。</summary>
    private readonly Dictionary<string, string> _unsavedScenes = new(StringComparer.OrdinalIgnoreCase);

    /// <summary>这次打开后新建、另存出来的。撤销到那之前时一并删掉，不在主题库里留下没用过的场景。</summary>
    private readonly HashSet<string> _createdScenes = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> _droppedScenes = new(StringComparer.OrdinalIgnoreCase);

    private string? ScenesDir => UserDir is { } dir ? Path.Combine(dir, "scenes") : null;

    /// <summary>可以改场景里的部件。</summary>
    public bool SceneEditable => SceneActive && CanChangeTheme && _scene != null && ScenesDir != null;

    /// <summary>给预览用的场景内容，让还没保存的改动立即显示。没有改过的只读场景为空。</summary>
    public (string Id, string Text) SceneDraft => _scene is { } s && s.Owner != SceneOwner.Original ? (s.Id, s.Text) : ("", "");

    public string SceneName
    {
        get => _scene?.Name ?? "";
        set
        {
            string name = (value ?? "").Trim();
            if (!SceneIsOwn || name.Length is 0 or > 40 || name == SceneName)
            {
                OnPropertyChanged(nameof(SceneName));
                return;
            }
            EditScene(s => s.Name = name);
            RebuildSceneChoices();
            OnPropertyChanged(nameof(SceneSummary));
            OnPropertyChanged(nameof(SceneName));
        }
    }

    // ---------------------------------------------------------------- 读取、另存、写回

    /// <summary>让 <see cref="_scene"/> 跟上当前选的场景。reload 时重读文件（没保存的改动优先）。</summary>
    private void SyncScene(bool reload = false)
    {
        string id = T("scene_theme");
        if (!reload && string.Equals(_scene?.Id ?? "", id, StringComparison.OrdinalIgnoreCase)) return;
        string? before = _scene?.BaseId;
        int count = _scene?.Parts.Count ?? 0;
        _scene = id.Length == 0 ? null : ReadScene(id);
        // 换成别的场景，或者撤销了增删之后，同一个序号就不是原来那个部件了
        if (SelectedElement == CanvasElement.ScenePart && (_scene?.BaseId != before || _scene?.Parts.Count != count || _scene?.Parts.Contains(SelectedPart) != true))
            Select(new(CanvasElement.Scene));
        RebuildStructure();
        NotifyScenePart();
        OnPropertyChanged(nameof(SceneName));
    }

    private SceneDocument? ReadScene(string id)
    {
        if (_unsavedScenes.TryGetValue(id, out string? text)) return SceneDocument.Parse(id, text);
        try
        {
            return SceneThemes.Find(UserDir, id) is { } file ? SceneDocument.Parse(id, File.ReadAllText(file)) : null;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    /// <summary>保存外观，先写它引用的场景文件：反过来的话，候选窗会短暂找不到场景。</summary>
    private async Task<(bool Ok, string? Error)> SaveLookAsync(Models.AppearanceSettings settings)
    {
        try
        {
            await FlushScenesAsync();
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return (false, "场景文件写入失败：" + ex.Message);
        }
        var (ok, error) = await _service.SaveAppearanceAsync(settings);
        if (ok)
        {
            foreach (string id in _droppedScenes.ToList()) DeleteSceneFile(id);
            _droppedScenes.Clear();
            Gallery?.CanvasSaved();
        }
        return (ok, error);
    }

    private async Task FlushScenesAsync()
    {
        foreach (var (id, text) in _unsavedScenes.ToList())
        {
            if (ScenesDir is not { } dir) break;
            await Task.Run(() => WriteScene(dir, id, text));
            if (_unsavedScenes.TryGetValue(id, out string? now) && ReferenceEquals(now, text)) _unsavedScenes.Remove(id);
        }
    }

    /// <summary>当前用的自制场景，打进外观包用；内置场景返回 null。</summary>
    private Func<PackagedScene?> SceneToPackage()
    {
        string id = T("scene_theme"), unsaved = SceneDraft.Text;
        return () => UserDir is { } dir ? ScenePackage.Collect(dir, id, unsaved) : null;
    }

    private static void WriteScene(string dir, string id, string text)
    {
        Directory.CreateDirectory(dir);
        string path = Path.Combine(dir, id + ".json"), tmp = path + ".tmp";
        File.WriteAllText(tmp, text, new UTF8Encoding(false));
        File.Move(tmp, path, overwrite: true);
    }

    private void DeleteSceneFile(string id)
    {
        _unsavedScenes.Remove(id);
        try
        {
            if (ScenesDir is { } dir) File.Delete(Path.Combine(dir, id + ".json"));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            // 删不掉只是主题库里多一项，用户可以再删
        }
    }

    // ---------------------------------------------------------------- 选中的部件

    /// <summary><see cref="SelectedElement"/> 为 ScenePart 时，选中的是哪一个。</summary>
    public ScenePartId SelectedPart { get; private set; }

    private IReadOnlyList<ScenePartId> _picked = Array.Empty<ScenePartId>();

    /// <summary>图层列表里选中的全部部件，可以有好几个；属性栏和画布只看 <see cref="SelectedPart"/>。</summary>
    public IReadOnlyList<ScenePartId> SelectedParts =>
        PartKind == ScenePartKind.None ? Array.Empty<ScenePartId>() : _picked.Count > 1 ? _picked : new[] { SelectedPart };

    /// <summary>图层列表里选中了这几行，latest 是刚点的那行。只有场景部件能选好几个，别的只留刚点的。</summary>
    public void SelectLayers(IEnumerable<CanvasTarget> targets, CanvasTarget latest)
    {
        List<ScenePartId> parts = targets.Where(t => t.Element == CanvasElement.ScenePart).Select(t => t.Part).Distinct().ToList();
        bool keep = parts.Count > 1 && SelectedElement == CanvasElement.ScenePart && parts.Contains(SelectedPart);
        Select(keep ? Selected : parts.Count > 0 && !parts.Contains(latest.Part) ? new(CanvasElement.ScenePart, parts[^1]) : latest);
        if (parts.Count > 1) PickParts(parts);
    }

    private void PickParts(IReadOnlyList<ScenePartId> parts)
    {
        if (_picked.SequenceEqual(parts)) return;
        _picked = parts;
        OnPropertyChanged(nameof(SelectedParts));
    }

    public ScenePartKind PartKind => SelectedElement == CanvasElement.ScenePart ? SelectedPart.Kind : ScenePartKind.None;

    /// <summary>画布上灯光标记的颜色。</summary>
    public string PartColorOf(ScenePartId part) => _scene?.String(part, "color", "#FFFFFF") ?? "#FFFFFF";

    /// <summary>拖动部件，参数见 <see cref="SceneDocument.Move"/>。</summary>
    public void MovePart(ScenePartId part, double x, double y, double w, double h)
    {
        EditScene(s => s.Move(MovedWith(s, part), x, y, w, h));
        NotifyScenePart();
    }

    private IEnumerable<ScenePartId> MovedWith(SceneDocument s, ScenePartId part) => PartLinked ? s.Linked(part).Prepend(part) : new[] { part };

    // 拖动中的场景和它是从哪一份改起的。大纲和属性栏跟着变一次要几十毫秒，所以先只给画布看，停手或松开才算数
    private (SceneDocument Doc, string From)? _dragged;

    /// <summary>画布按这份内容出图，含还没算数的拖动。</summary>
    public (string Id, string Text) CanvasDraft => _dragged is { } d ? (d.Doc.Id, d.Doc.Text) : SceneDraft;

    /// <summary>拖动部件，参数同 <see cref="MovePart"/>，先只影响 <see cref="CanvasDraft"/>，由 <see cref="CommitDrag"/> 算数。</summary>
    public void DragPart(ScenePartId part, double x, double y, double w, double h, double snap)
    {
        if (!_loaded || !SceneEditable) return;
        if (SceneStartable || _scene is not { } scene || scene.Owner == SceneOwner.Original)
        {
            MovePart(part, x, y, w, h);   // 自带的场景一改就另存一份，第一下直接改
            return;
        }
        if (_dragged?.From != scene.Text) _dragged = (scene.Copy(), scene.Text);
        SceneDocument doc = _dragged!.Value.Doc;
        doc.Move(MovedWith(doc, part), x, y, w, h, snap);
    }

    /// <summary>把拖动的结果写进正在编辑的场景。拖动期间场景另外变过时以那边为准。</summary>
    public void CommitDrag()
    {
        if (_dragged is not { } d) return;
        _dragged = null;
        if (_scene?.Id == d.Doc.Id && _scene.Text == d.From && d.Doc.Text != d.From) EditScene(s => s.Take(d.Doc));
        NotifyScenePart();
    }

    // ---------------------------------------------------------------- 一体的部件

    /// <summary>位置、大小、倾斜和跟随，与重合的部件一起改。选中别的部件时恢复为打开。</summary>
    [ObservableProperty]
    private bool _partLinked = true;

    private IReadOnlyList<ScenePartId> LinkedParts =>
        PartKind != ScenePartKind.None && _scene != null ? _scene.Linked(SelectedPart) : Array.Empty<ScenePartId>();

    public bool PartHasLinks => LinkedParts.Count > 0;
    public string PartLinkSummary => "同步调整位置、大小和旋转：" + string.Join("、", LinkedParts.Select(p => _scene!.NameOf(p)));

    /// <summary>画布点选用，见 <see cref="SceneDocument.IsSparse"/>。</summary>
    public bool IsSparsePart(ScenePartId part) => _scene?.IsSparse(part) == true;

    private void EditSceneParts(ScenePartId part, Action<SceneDocument, ScenePartId> change)
    {
        EditScene(s =>
        {
            List<ScenePartId> all = PartLinked ? s.Linked(part).Prepend(part).ToList() : new() { part };
            foreach (ScenePartId p in all) change(s, p);
        });
    }

    /// <summary>选中的部件一起显示或隐藏，撤销时算一步。</summary>
    public void ShowSelectedParts(bool shown)
    {
        ScenePartId[] parts = SelectedParts.Where(p => _scene!.IsHidden(p) == shown).ToArray();
        if (parts.Length == 0) return;
        EditScene(s => { foreach (ScenePartId p in parts) s.SetHidden(p, !shown); });
        NotifyScenePart();
    }

    private void SetPartShown(ScenePartId part, bool shown)
    {
        if (_scene == null || _scene.IsHidden(part) != shown) return;
        EditScene(s => s.SetHidden(part, !shown));
        NotifyScenePart();
    }

    /// <summary>清理没有场景在用的已导入模型。只在没有撤销记录时做，撤销可能还要用到它们。</summary>
    private void PruneModels()
    {
        if (ScenesDir is { } dir && _undo.Count == 0 && _redo.Count == 0) SceneModels.Prune(dir, _unsavedScenes.Values);
    }

    private static readonly string[] PartProperties =
    {
        nameof(PartHasLinks), nameof(PartLinkSummary), nameof(PartName), nameof(PartArc), nameof(PartHasArc), nameof(PartTrail),
        nameof(SceneMoves), nameof(HasMotionSettings), nameof(NoMotionSettings),
        nameof(PartKind), nameof(PartShown), nameof(ElementFields), nameof(PartAnchor), nameof(StateHold), nameof(PartColor), nameof(PartStrength), nameof(PartHeight),
        nameof(PartSize), nameof(PartTilt), nameof(PartTurn), nameof(PartDepth), nameof(PartHasDepth), nameof(PartScaleX), nameof(PartScaleY),
        nameof(PartFixedSize), nameof(PartProportional), nameof(PartDiameter), nameof(PartLine), nameof(PartOpacity),
        nameof(PartFront), nameof(PartBack), nameof(SceneDraft),
        nameof(PartLightWidth), nameof(PartLightHeight), nameof(PartIsHalo), nameof(PartPulsePhase), nameof(PartSwayPhaseX), nameof(PartSwayPhaseY),
        nameof(PartRingGlow), nameof(PartCount), nameof(PartStart), nameof(PartTicks), nameof(PartYaw), nameof(PartRoll), nameof(PartReact),
        nameof(PartPulses), nameof(PartPulseAmount), nameof(PartPulsePeriod), nameof(PartSways), nameof(PartSwaysByRatio),
        nameof(PartSwaysByDistance), nameof(PartSwayX), nameof(PartSwayY), nameof(PartSwayPeriod), nameof(PartSwayZ), nameof(PartSwayPhaseZ),
    };

    private void NotifyScenePart()
    {
        foreach (string name in PartProperties) OnPropertyChanged(name);
        NotifyMaterial();
    }

    private double PartNumber(string key, double fallback, int index = -1) => _scene?.Number(SelectedPart, key, fallback, index) ?? fallback;

    /// <summary>改选中部件的一项。控件回传同样的值时什么也不做，免得只是看一眼就另存了一份。</summary>
    private void SetPart(bool same, Action<SceneDocument, ScenePartId> change, bool shared = false)
    {
        if (same || PartKind == ScenePartKind.None) return;
        ScenePartId part = SelectedPart;
        if (shared) EditSceneParts(part, change);
        else EditScene(s => change(s, part));
        NotifyScenePart();
    }

    private void SetPartNumber(double now, double value, string key, double unit = 1, bool shared = false) =>
        SetPart(double.IsNaN(value) || now == value, (s, p) => s.SetNumber(p, key, Math.Round(value * unit, 4)), shared);

    private void SetPartItem(double now, double value, string key, int index, double unit, params double[] defaults) =>
        SetPart(double.IsNaN(value) || now == value, (s, p) => s.SetNumber(p, key, index, Math.Round(value * unit, 4), defaults),
            shared: key == "size");

    /// <summary>部件的名字；清空就按种类和序号叫。</summary>
    public string PartName
    {
        get => PartKind != ScenePartKind.None && _scene?.Parts.Contains(SelectedPart) == true ? _scene.NameOf(SelectedPart) : "";
        set
        {
            string name = (value ?? "").Trim();
            SetPart(name == PartName, (s, p) =>
            {
                if (name.Length == 0) s.Remove(p, "name");
                else s.SetString(p, "name", name);
            });
            RebuildStructure();
            OnPropertyChanged(nameof(PartName));   // 去掉了首尾空格或清空时，让输入框显示实际的名字
        }
    }

    public bool PartShown
    {
        get => _scene?.IsHidden(SelectedPart) != true;
        set
        {
            if (PartKind != ScenePartKind.None) SetPartShown(SelectedPart, value);
        }
    }

    public string PartColor => PartColorOf(SelectedPart);

    /// <summary>场景的颜色没有不透明度，取色器给的只留前六位。</summary>
    public void SetPartColor(string hex)
    {
        if (Models.AppearanceHex.Normalize(hex) is not { Length: >= 7 } c) return;
        c = c[..7];
        SetPart(c.Equals(PartColor, StringComparison.OrdinalIgnoreCase), (s, p) => s.SetString(p, "color", c));
    }

    /// <summary>灯光亮度，百分比。</summary>
    public double PartStrength
    {
        get => Math.Round(PartNumber("intensity", 1) * 100);
        set => SetPartNumber(PartStrength, value, "intensity", 0.01);
    }

    /// <summary>灯光离候选框的高度：越高照得越匀，越低明暗越分明。</summary>
    public double PartHeight
    {
        get => Math.Round(PartNumber("position", 60, 2));
        set => SetPartItem(PartHeight, value, "position", 2, 1, 0.5, 0, 60);
    }

    /// <summary>发光面的宽高：越大光越柔，0 为一个点。</summary>
    public double PartLightWidth
    {
        get => PartKind == ScenePartKind.Light ? Math.Round(PartNumber("size", 0, 0)) : 0;
        set => SetPartItem(PartKind == ScenePartKind.Light ? PartLightWidth : value, value, "size", 0, 1, 0, 0);
    }

    public double PartLightHeight
    {
        get => PartKind == ScenePartKind.Light ? Math.Round(PartNumber("size", 0, 1)) : 0;
        set => SetPartItem(PartKind == ScenePartKind.Light ? PartLightHeight : value, value, "size", 1, 1, 0, 0);
    }

    public double PartSize
    {
        get => PartKind == ScenePartKind.Model ? Math.Round(PartNumber("size", 24)) : 24;
        set => SetPartNumber(PartKind == ScenePartKind.Model ? PartSize : value, value, "size");
    }

    /// <summary>光环在画面里倾斜；模型前后倾。</summary>
    public double PartTilt
    {
        get => Math.Round(PartKind == ScenePartKind.Model ? PartNumber("rotation", 0, 0) : PartNumber("tilt", 0));
        set
        {
            if (PartKind == ScenePartKind.Model) SetPartItem(PartTilt, value, "rotation", 0, 1, 0, 0, 0);
            else SetPartNumber(PartTilt, value, "tilt", shared: true);
        }
    }

    /// <summary>每秒转多少度，负数为反方向。</summary>
    public double PartTurn
    {
        get => Math.Round(PartKind == ScenePartKind.Model ? PartNumber("spin", 0, 1) : PartNumber("speed", 0));
        set
        {
            if (PartKind == ScenePartKind.Model) SetPartItem(PartTurn, value, "spin", 1, 1, 0, 0, 0);
            else SetPartNumber(PartTurn, value, "speed");
        }
    }

    /// <summary>前后位置。一起联动的部件挪同样的距离，相互的前后不变。</summary>
    public double PartDepth
    {
        get => Math.Round(PartHasDepth ? _scene?.Depth(SelectedPart) ?? 0 : 0);
        set
        {
            if (!PartHasDepth || double.IsNaN(value) || value == PartDepth) return;
            ScenePartId part = SelectedPart;
            double by = value - _scene!.Depth(part);
            SetPart(false, (s, p) => s.SetDepth(p, s.Depth(p) + by), shared: true);
            RebuildStructure();
        }
    }

    public bool PartHasDepth => PartKind is ScenePartKind.Model or ScenePartKind.Ring or ScenePartKind.Halo or ScenePartKind.Sprite or ScenePartKind.Particles;

    public bool CanMoveLayer(ScenePartId part, LayerMove to) =>
        SceneEditable && _scene != null && !_scene.AtEnd(part, to is LayerMove.Front or LayerMove.Forward);

    public void MoveLayer(ScenePartId part, LayerMove to)
    {
        if (CanMoveLayer(part, to)) ChangeLayers(s => s.Arrange(part, to));
    }

    private void ChangeLayers(Action<SceneDocument> change)
    {
        EditScene(change);
        PartsChanged();
    }

    /// <summary>光环和光晕的宽高，相对所跟随的矩形的百分比。</summary>
    public double PartScaleX
    {
        get => PartScale(0);
        set => SetPartItem(PartScales ? PartScaleX : value, value, "size", 0, 0.01, 1, 1);
    }

    public double PartScaleY
    {
        get => PartScale(1);
        set => SetPartItem(PartScales ? PartScaleY : value, value, "size", 1, 0.01, 1, 1);
    }

    /// <summary>灯光和模型的 size 是另一回事，不能按百分比读写。</summary>
    private bool PartScales => PartKind is ScenePartKind.Ring or ScenePartKind.Halo;

    private double PartScale(int index) =>
        PartScales ? Math.Round(PartNumber("size", 1, index) * 100) : 100;

    /// <summary>光晕是固定大小，不随候选框变。</summary>
    public bool PartFixedSize
    {
        get => PartKind == ScenePartKind.Halo && _scene?.Has(SelectedPart, "diameter") == true;
        set => SetPart(PartKind != ScenePartKind.Halo || value == PartFixedSize, (s, p) =>
        {
            if (value) s.SetNumber(p, "diameter", 60);
            else s.Remove(p, "diameter");
        });
    }

    public bool PartIsHalo => PartKind == ScenePartKind.Halo;
    public bool PartProportional => PartKind is ScenePartKind.Ring or ScenePartKind.Halo && !PartFixedSize;

    public double PartDiameter
    {
        get => Math.Round(PartNumber("diameter", 60));
        set => SetPart(double.IsNaN(value) || !PartFixedSize || value == PartDiameter, (s, p) => s.SetNumber(p, "diameter", value));
    }

    public double PartLine
    {
        get => PartNumber("width", 1);
        set => SetPartNumber(PartLine, value, "width");
    }

    /// <summary>光环每一段的长度，360 度是整圈。画成刻度的光环没有长度。</summary>
    public double PartArc
    {
        get => Math.Round(PartNumber("arc", 360));
        set => SetPartNumber(PartArc, value, "arc");
    }

    public bool PartHasArc => PartKind == ScenePartKind.Ring && PartNumber("ticks", 0) == 0;

    /// <summary>光环沿转动方向的后面逐渐变淡，像流星。</summary>
    public bool PartTrail
    {
        get => _scene?.Flag(SelectedPart, "trail") == true;
        set => SetPart(value == PartTrail, (s, p) => s.SetFlag(p, "trail", value));
    }

    // ---------------------------------------------------------------- 光环的细节

    /// <summary>向外的柔光，0 为没有。</summary>
    public double PartRingGlow
    {
        get => PartNumber("glow", 0);
        set => SetPart(double.IsNaN(value) || value == PartRingGlow, (s, p) => SetOrRemove(s, p, "glow", value));
    }

    /// <summary>沿环等分成几段。</summary>
    public double PartCount
    {
        get => Math.Round(PartNumber("count", 1));
        set => SetPartNumber(PartCount, Math.Max(1, Math.Round(value)), "count");
    }

    public double PartStart
    {
        get => Math.Round(PartNumber("start", 0));
        set => SetPartNumber(PartStart, value, "start");
    }

    /// <summary>大于 0 时画成这么长的刻度。</summary>
    public double PartTicks
    {
        get => PartNumber("ticks", 0);
        set => SetPart(double.IsNaN(value) || value == PartTicks, (s, p) => SetOrRemove(s, p, "ticks", value));
    }

    private static void SetOrRemove(SceneDocument s, ScenePartId p, string key, double value)
    {
        if (value > 0) s.SetNumber(p, key, value);
        else s.Remove(p, key);
    }

    /// <summary>模型绕竖轴、在画面里转过的角度。</summary>
    public double PartYaw
    {
        get => Math.Round(PartNumber("rotation", 0, 1));
        set => SetPartItem(PartYaw, value, "rotation", 1, 1, 0, 0, 0);
    }

    public double PartRoll
    {
        get => Math.Round(PartNumber("rotation", 0, 2));
        set => SetPartItem(PartRoll, value, "rotation", 2, 1, 0, 0, 0);
    }

    public void CenterPart(int axis) => SetPart(false, (s, p) => s.Center(p, axis), shared: true);

    // ---------------------------------------------------------------- 呼吸和摆动

    public bool PartPulses
    {
        get => PartKind != ScenePartKind.None && _scene?.Has(SelectedPart, "pulse") == true;
        set => SetPart(value == PartPulses, (s, p) => s.SetMove(p, "pulse", value));
    }

    public double PartPulseAmount
    {
        get => Math.Round(MoveNumber("pulse", "amount") * 100);
        set => SetMoveNumber(PartPulseAmount, value, "pulse", "amount", 0.01);
    }

    public double PartPulsePeriod
    {
        get => MoveNumber("pulse", "period");
        set => SetMoveNumber(PartPulsePeriod, value, "pulse", "period", 1);
    }

    /// <summary>几个部件用同样的周期时，错开起点；一个周期是 360 度。</summary>
    public double PartPulsePhase
    {
        get => Math.Round(MoveNumber("pulse", "phase"));
        set => SetMoveNumber(PartPulsePhase, value, "pulse", "phase", 1);
    }

    public double PartSwayPhaseX
    {
        get => Math.Round(MoveNumber("motion", "phase", 0));
        set => SetMoveNumber(PartSwayPhaseX, value, "motion", "phase", 1, 0);
    }

    public double PartSwayPhaseY
    {
        get => Math.Round(MoveNumber("motion", "phase", 1));
        set => SetMoveNumber(PartSwayPhaseY, value, "motion", "phase", 1, 1);
    }

    public bool PartSways
    {
        get => PartKind != ScenePartKind.None && _scene?.Has(SelectedPart, "motion") == true;
        set => SetPart(value == PartSways, (s, p) => s.SetMove(p, "motion", value));
    }

    /// <summary>灯光按跟随矩形的百分比摆，其余按 px；界面上是两组滑块，只显示对应的一组。</summary>
    public bool PartSwaysByRatio => PartSways && PartKind == ScenePartKind.Light;
    public bool PartSwaysByDistance => PartSways && PartKind != ScenePartKind.Light;
    private double SwayUnit => PartKind == ScenePartKind.Light ? 0.01 : 1;

    public double PartSwayX
    {
        get => Math.Round(MoveNumber("motion", "amplitude", 0) / SwayUnit, 1);
        set => SetMoveNumber(PartSwayX, value, "motion", "amplitude", SwayUnit, 0);
    }

    public double PartSwayY
    {
        get => Math.Round(MoveNumber("motion", "amplitude", 1) / SwayUnit, 1);
        set => SetMoveNumber(PartSwayY, value, "motion", "amplitude", SwayUnit, 1);
    }

    /// <summary>前后摆动；与 X 的相位相差 90 度时就是绕着转。灯光没有。</summary>
    public double PartSwayZ
    {
        get => PartSwaysByDistance ? Math.Round(_scene!.MoveNumber(SelectedPart, "motion", "z", 0)) : 0;
        set
        {
            if (PartSwaysByDistance) SetMoveNumber(PartSwayZ, value, "motion", "z", 1);
        }
    }

    public double PartSwayPhaseZ
    {
        get => PartSwaysByDistance ? Math.Round(_scene!.MoveNumber(SelectedPart, "motion", "phase_z", 0)) : 0;
        set
        {
            if (PartSwaysByDistance) SetMoveNumber(PartSwayPhaseZ, value, "motion", "phase_z", 1);
        }
    }

    public double PartSwayPeriod
    {
        get => MoveNumber("motion", "period");
        set => SetMoveNumber(PartSwayPeriod, value, "motion", "period", 1);
    }

    private double MoveNumber(string group, string key, int index = -1) => _scene?.MoveNumber(SelectedPart, group, key, 0, index) ?? 0;

    private void SetMoveNumber(double now, double value, string group, string key, double unit, int index = -1) =>
        SetPart(double.IsNaN(value) || now == value, (s, p) => s.SetMoveNumber(p, group, key, Math.Round(value * unit, 4), index));

    public double PartOpacity
    {
        get => Math.Round(PartKind is ScenePartKind.Halo or ScenePartKind.Sprite ? PartNumber("opacity", 1) * 100 : 100);
        set => SetPartNumber(PartOpacity, value, "opacity", 0.01);
    }

    /// <summary>光环前半圈和后半圈的不透明度。</summary>
    public double PartFront
    {
        get => Math.Round(PartNumber("opacity", 1, 1) * 100);
        set => SetPartItem(PartFront, value, "opacity", 1, 0.01, 1, 1);
    }

    public double PartBack
    {
        get => Math.Round(PartNumber("opacity", 1, 0) * 100);
        set => SetPartItem(PartBack, value, "opacity", 0, 0.01, 1, 1);
    }
}
