using System.Globalization;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>动画页里的一条可动画轨道（3D 模型自转、光环旋转、描边流光、背景滚动）。</summary>
public sealed partial class MotionTrack : ObservableObject
{
    private readonly Action<double> _apply;
    private bool _syncing;

    public MotionTrack(
        string key,
        string name,
        string subtitle,
        string glyph,
        CanvasTarget target,
        double minimum,
        double maximum,
        double step,
        string unit,
        double speed,
        bool canEdit,
        Action<double> apply)
    {
        Key = key;
        Name = name;
        Subtitle = subtitle;
        Glyph = glyph;
        Target = target;
        // 场景文件里的转速没有上限。滑块会把超出范围的值压回来并写回去，所以范围要先容得下现在的值
        Minimum = Math.Min(minimum, speed);
        Maximum = Math.Max(maximum, speed);
        Step = step;
        Unit = unit;
        _speed = speed;
        _canEdit = canEdit;
        _apply = apply;
    }

    public string Key { get; }
    public string Name { get; }
    public string Subtitle { get; }
    public string Glyph { get; }
    public CanvasTarget Target { get; }
    public double Minimum { get; }
    public double Maximum { get; }
    public double Step { get; }
    public string Unit { get; }

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(SpeedText))]
    [NotifyPropertyChangedFor(nameof(IsActive))]
    [NotifyPropertyChangedFor(nameof(CanReverseNow))]
    [NotifyPropertyChangedFor(nameof(DirectionText))]
    private double _speed;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CanReverseNow))]
    private bool _canEdit;

    public bool IsActive => Math.Abs(Speed) > 0.001;
    public bool CanReverse => Minimum < 0;
    public bool CanReverseNow => CanReverse && IsActive && CanEdit;

    public string DirectionText
    {
        get
        {
            if (!IsActive) return "静止";
            if (!CanReverse) return "滚动";
            return Speed > 0 ? "正向" : "反向";
        }
    }

    public string SpeedText
    {
        get
        {
            if (!IsActive) return "静止";
            string num = Speed.ToString(Step < 1 ? "0.#" : "0", CultureInfo.InvariantCulture);
            return Unit == "°/s" ? $"{num}{Unit}" : $"{num} {Unit}";
        }
    }

    partial void OnSpeedChanged(double value)
    {
        if (_syncing || double.IsNaN(value)) return;
        _apply(value);
    }

    /// <summary>从模型同步最新数值，不回写以免触发另存场景。</summary>
    public void Sync(double speed, bool canEdit)
    {
        _syncing = true;
        Speed = speed;
        CanEdit = canEdit;
        _syncing = false;
    }

    public void Stop()
    {
        if (IsActive && CanEdit) Speed = 0;
    }

    public void Reverse()
    {
        if (CanReverseNow) Speed = -Speed;
    }
}

/// <summary>绘境“动画”标签的播放总控与动态轨道列表。</summary>
public sealed partial class AppearanceViewModel
{
    private double _savedSpeedBeforePause = 100;
    private IReadOnlyList<MotionTrack>? _motionTracks;
    private bool _motionSubscribed;

    public bool ScenePlaying => SceneSpeedPercent > 0;
    public string PlayGlyph => ScenePlaying ? "\uE769" : "\uE768";
    public string PlayLabel => ScenePlaying ? "暂停" : "播放";
    public string SceneSpeedBadge => SceneSpeedPercent <= 0 ? "静止" : $"{Math.Round(SceneSpeedPercent)}%";

    /// <summary>播放/暂停总控：暂停时记住当前速度，再点恢复。</summary>
    public void ToggleScenePlay()
    {
        if (SceneSpeedPercent > 0)
        {
            _savedSpeedBeforePause = SceneSpeedPercent;
            SceneSpeedPercent = 0;
        }
        else
        {
            SceneSpeedPercent = _savedSpeedBeforePause > 0 ? _savedSpeedBeforePause : 100;
        }
    }

    /// <summary>系统关了动画效果或正在节电时，候选框停下动画。不属于外观，立即生效。</summary>
    public bool MotionFollowsSystem
    {
        get => CalmMotion.FollowsSystem(UserDir);
        set
        {
            if (UserDir is not { } dir || value == MotionFollowsSystem) return;
            try
            {
                CalmMotion.SetFollowsSystem(dir, value);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                Feedback.Show(FeedbackSeverity.Error, "设置没有保存", ex.Message);
            }
            OnPropertyChanged(nameof(MotionFollowsSystem));
        }
    }

    public void SetSceneSpeedPreset(double percent)
    {
        if (percent > 0) _savedSpeedBeforePause = percent;
        SceneSpeedPercent = percent;
    }

    /// <summary>当前外观里所有支持动画的轨道（模型自转、光环旋转、渐变描边流光、背景滚动）。</summary>
    public IReadOnlyList<MotionTrack> MotionTracks
    {
        get
        {
            EnsureMotionSubscribed();
            _motionTracks ??= BuildMotionTracks();
            return _motionTracks;
        }
    }

    public bool HasMotionTracks => MotionTracks.Count > 0;
    public bool ShowMotionEmpty => !SceneMoves && !HasMotionTracks;
    public bool ShowMotionTransport => SceneMoves || (SceneActive && MotionTracks.Any(t => t.Target.Element != CanvasElement.Background));

    public string ActiveMotionSummary
    {
        get
        {
            int active = MotionTracks.Count(t => t.IsActive);
            if (MotionTracks.Count == 0) return "";
            if (SceneActive && SceneSpeedPercent <= 0 && active > 0) return $"{MotionTracks.Count} 条轨道 · 已暂停";
            return active > 0 ? $"{active} / {MotionTracks.Count} 条播放中" : $"{MotionTracks.Count} 条轨道 · 未播放";
        }
    }

    private void EnsureMotionSubscribed()
    {
        if (_motionSubscribed) return;
        _motionSubscribed = true;
        PropertyChanged += (_, e) =>
        {
            if (e.PropertyName is nameof(SceneSpeedPercent))
            {
                OnPropertyChanged(nameof(ScenePlaying));
                OnPropertyChanged(nameof(PlayGlyph));
                OnPropertyChanged(nameof(PlayLabel));
                OnPropertyChanged(nameof(SceneSpeedBadge));
                OnPropertyChanged(nameof(ActiveMotionSummary));
                return;
            }
            if (e.PropertyName is null or "" or nameof(SceneDraft) or nameof(SceneActive) or nameof(SceneEditable)
                or nameof(Structure) or nameof(PartTurn) or nameof(OutlineSpeed) or nameof(OutlineCanFlow)
                or nameof(SceneInactive) or nameof(HasBackground) or nameof(BackgroundScroll) or nameof(BackgroundScrollSpeed)
                or nameof(DecorationEditable) or nameof(CanChangeTheme))
            {
                RefreshMotionTracks();
            }
        };
    }

    private void RefreshMotionTracks()
    {
        List<MotionTrack> next = BuildMotionTracks();
        if (_motionTracks != null &&
            _motionTracks.Count == next.Count &&
            _motionTracks.Select(t => (t.Key, t.Name)).SequenceEqual(next.Select(t => (t.Key, t.Name))) &&
            _motionTracks.Zip(next).All(p => p.Second.Speed >= p.First.Minimum && p.Second.Speed <= p.First.Maximum))
        {
            for (int i = 0; i < next.Count; i++)
                _motionTracks[i].Sync(next[i].Speed, next[i].CanEdit);
        }
        else
        {
            _motionTracks = next;
            OnPropertyChanged(nameof(MotionTracks));
        }
        OnPropertyChanged(nameof(HasMotionTracks));
        OnPropertyChanged(nameof(ShowMotionEmpty));
        OnPropertyChanged(nameof(ShowMotionTransport));
        OnPropertyChanged(nameof(ActiveMotionSummary));
    }

    private List<MotionTrack> BuildMotionTracks()
    {
        var tracks = new List<MotionTrack>();

        if (SceneActive && _scene is { } scene)
        {
            bool canEdit = SceneEditable;
            foreach (ScenePartId part in scene.Parts)
            {
                if (part.Kind is not (ScenePartKind.Model or ScenePartKind.Ring)) continue;
                bool isModel = part.Kind == ScenePartKind.Model;
                double speed = Math.Round(isModel ? scene.Number(part, "spin", 0, 1) : scene.Number(part, "speed", 0));
                ScenePartId captured = part;
                tracks.Add(new MotionTrack(
                    key: $"part:{part.Kind}:{part.Index}",
                    name: scene.NameOf(part),
                    subtitle: isModel ? "模型旋转" : "光环旋转",
                    glyph: isModel ? "\uF158" : "\uEA3A",
                    target: new CanvasTarget(CanvasElement.ScenePart, part),
                    minimum: -180,
                    maximum: 180,
                    step: 1,
                    unit: "°/s",
                    speed: speed,
                    canEdit: canEdit,
                    apply: v => ApplyPartMotionSpeed(captured, v)));
            }

            (string Slot, string Name, CanvasElement Elem)[] outlineSlots =
            {
                (SceneDocument.Selected, "选中项描边", CanvasElement.Highlight),
                (SceneDocument.Panel, "背景描边", CanvasElement.Panel),
                (SceneDocument.Item, "候选卡片描边", CanvasElement.Card),
                (SceneDocument.Header, "拼音串背景描边", CanvasElement.Panel),
                (SceneDocument.Base, "边框描边", CanvasElement.Base),
                (SceneDocument.Pager, "翻页底板描边", CanvasElement.PagerPlate),
            };
            foreach (var (slot, name, elem) in outlineSlots)
            {
                if (!scene.HasSlot(slot) || scene.OutlineColors(slot) == null) continue;
                double speed = scene.OutlineNumber(slot, "speed", 0);
                if (!scene.OutlineIsGradient(slot) && speed == 0) continue;
                string capturedSlot = slot;
                tracks.Add(new MotionTrack(
                    key: $"outline:{slot}",
                    name: name,
                    subtitle: "描边流动",
                    glyph: "\uE945",
                    target: new CanvasTarget(elem),
                    minimum: -180,
                    maximum: 180,
                    step: 5,
                    unit: "°/s",
                    speed: speed,
                    canEdit: canEdit,
                    apply: v => ApplyOutlineMotionSpeed(capturedSlot, v)));
            }
        }

        if (HasBackground && SceneInactive)   // 场景不画背景图片
        {
            double speed = BackgroundScroll ? BackgroundScrollSpeed : 0;
            tracks.Add(new MotionTrack(
                key: "decor:bg-scroll",
                name: "背景图片",
                subtitle: "循环滚动",
                glyph: "\uE91B",
                target: new CanvasTarget(CanvasElement.Background),
                minimum: 0,
                maximum: 80,
                step: 1,
                unit: "px/s",
                speed: speed,
                canEdit: DecorationEditable,
                apply: ApplyBackgroundMotionSpeed));
        }

        return tracks;
    }

    private void ApplyPartMotionSpeed(ScenePartId part, double value)
    {
        if (_scene == null || !SceneEditable || double.IsNaN(value)) return;
        bool isModel = part.Kind == ScenePartKind.Model;
        double current = Math.Round(isModel ? _scene.Number(part, "spin", 0, 1) : _scene.Number(part, "speed", 0));
        if (value == current) return;
        EditScene(s =>
        {
            if (isModel) s.SetNumber(part, "spin", 1, value, 0, 0, 0);
            else s.SetNumber(part, "speed", value);
        });
        NotifyScenePart();
    }

    private void ApplyOutlineMotionSpeed(string slot, double value)
    {
        if (_scene == null || !SceneEditable || double.IsNaN(value)) return;
        double current = _scene.OutlineNumber(slot, "speed", 0);
        if (value == current) return;
        EditScene(s => s.SetOutlineNumber(slot, "speed", value));
        NotifyMaterial();
    }

    private void ApplyBackgroundMotionSpeed(double value)
    {
        if (!DecorationEditable || double.IsNaN(value)) return;
        if (value <= 0)
        {
            if (BackgroundScroll) BackgroundScroll = false;
        }
        else
        {
            if (!BackgroundScroll) BackgroundScroll = true;
            if (BackgroundScrollSpeed != value) BackgroundScrollSpeed = value;
        }
    }
}
