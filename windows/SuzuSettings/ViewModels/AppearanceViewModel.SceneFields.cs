using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>场景、场景部件和切换动画在属性栏里的各项。范围和默认值与 Mac 相同。</summary>
public sealed partial class AppearanceViewModel
{
    // ---------------------------------------------------------------- 场景

    private IEnumerable<ElementField> SceneFields()
    {
        yield return When(Act("", new ElementButton("添加场景", NewScene, () => CanChangeTheme)), () => T("scene_theme").Length == 0);
        const string least = "最小间距";
        ElementField[] own = new[]
        {
            Pick("布局", () => SceneTemplates[SceneTemplateIndex], v => SceneTemplateIndex = Array.IndexOf(SceneTemplates, v),
                ("默认", ""), ("常规", "classic"), ("胶囊", "pill"), ("独立卡片", CardGrid), ("极简", "minimal_inline")),
            Tint("环境光颜色", () => SceneAmbientColor, SetSceneAmbientColor),
            Always("环境光强度", 0, 200, 5, "%", () => SceneAmbientPercent, v => SceneAmbientPercent = v),
            Fine(Act("限制候选框的最小尺寸，避免缩得太小时与场景部件重叠。")),
            Least("最小行高", "item_height", 80),
            Least("最小候选间距", "item_gap", 40),
            Least("最小候选内边距", "item_padding", 40),
            Least("横排最小行距", "row_gap", 60),
            Least("竖排最小行距", "column_gap", 60),
            Least("翻页箭头向外偏移", "pager_shift", 40),
            Fine(Switch("紧凑", () => _scene?.LayoutNumber("compact") > 0, v => SetLayout("compact", v ? 1 : 0)), least),
        }.Concat(In(EffectSection, SurroundingFields())).ToArray();
        ElementField[] whole =
        {
            Always("灯光强度", 0, 200, 5, "%", () => SceneLightPercent, v => SceneLightPercent = v),
            Always("投影强度", 0, 200, 5, "%", () => SceneShadowPercent, v => SceneShadowPercent = v),
            When(Always("动画速度", 0, 200, 5, "%", () => SceneSpeedPercent, v => SceneSpeedPercent = v), () => SceneMoves),
            When(Act("", new ElementButton("恢复场景原有配色", ResetSceneColors)), () => SceneRecolored),
        };
        own.First(f => f.Group == least).Summary = () => own.Any(f => f.Advanced && f.Effect.Length == 0 && f.Get() is > 0.0 or true) ? "已设置" : "";
        foreach (ElementField f in own) f.Enabled = () => SceneEditable;
        foreach (ElementField f in own.Take(1).Concat(whole).Concat(own.Skip(1))) yield return When(f, () => SceneActive);
        ElementField remove = When(Act("", new ElementButton("移除场景", RemoveScene, () => CanChangeTheme)), () => T("scene_theme").Length > 0);
        remove.Last = true;
        yield return remove;

        ElementField Least(string title, string key, double max) => Fine(Always(title, 0, max, 0.5, "px", () => _scene?.LayoutNumber(key) ?? 0, v => SetLayout(key, v), least));

        void SetLayout(string key, double v)
        {
            SetWhole(double.IsNaN(v) || v == _scene?.LayoutNumber(key), s => s.SetLayout(key, v));
            OnPropertyChanged(nameof(ElementFields));
        }
    }

    // ---------------------------------------------------------------- 切换动画

    /// <summary>像素装置换选时，药液从一格流到另一格，用的是另一套参数。</summary>
    public bool ScenePours => _scene?.PourNumber("rise") != null;

    /// <summary>候选词一页里的切换动画，只有场景有。</summary>
    private IEnumerable<ElementField> TransitionFields()
    {
        ElementField[] pour =
        {
            Pour("注入", "rise", 0.05, 2), Pour("流动", "flow", 0.05, 2), Pour("消退", "drain", 0.05, 2), Pour("余韵", "linger", 0.05, 4),
            Pour("晃动", "stir", 0, 200, 5, "%", 100), When(Pour("平静", "calm", 0.05, 4), () => _scene?.PourNumber("stir") > 0),
        };
        foreach (ElementField f in In("", pour, () => SceneActive && ScenePours, () => SceneEditable)) yield return Fine(f, Change);

        bool Style(string style) => _scene?.SelectStyle == style;
        ElementField[] change =
        {
            Pick("切换方式", () => _scene?.SelectStyle ?? "jump", v => SetSelect(s => s.SetSelectStyle(v)), ("无动画", "jump"), ("滑动", "slide"), ("原位点亮", "glow")),
            Fine(When(Select("时长", "duration", 0.18, 0.05, 1, 0.01), () => Style("slide")), Change),
            Fine(When(Pick("缓动", () => _scene?.SelectFeel ?? "smooth", v => SetSelect(s => s.SetSelectFeel(v)), ("平滑", "smooth"), ("回弹", "bounce"), ("快速", "snappy")), () => Style("slide")), Change),
            Fine(When(Select("点亮时长", "rise", 0.05, 0.02, 0.5, 0.01), () => Style("glow")), Change),
            Fine(When(Select("余辉时长", "fade", 0.35, 0.05, 1.5, 0.05), () => Style("glow")), Change),
        };
        foreach (ElementField f in In("", change, () => SceneActive && !ScenePours, () => SceneEditable)) yield return f;

        IEnumerable<ElementField> effects = EffectGroup("emphasis",
                SelectPart("持续时长", "pulse", "duration", 0.05, 1, 0.01, "s", 1, 0.25),
                SelectPart("描边泛光", "pulse", "outline_bloom", 0, 400, 5, "%", 100),
                SelectPart("自发光", "pulse", "glow", 0, 300, 5, "%", 100),
                SelectPart("缩放幅度", "pulse", "scale", 0, 25, 1, "%", 100))
            .Concat(EffectGroup("tremble",
                SelectPart("位移", "tremor", "amount", 0, 2, 0.25, "px", 1),
                SelectPart("闪烁", "tremor", "flicker", 0, 100, 5, "%", 100),
                SelectPart("频率", "tremor", "rate", 1, 20, 1, "Hz", 1)));
        foreach (ElementField f in In(EffectSection, effects, () => SceneActive && !ScenePours, () => SceneEditable)) yield return f;
    }

    private const string Change = "切换动画";

    private void SetSelect(Action<SceneDocument> change)
    {
        SetWhole(false, change);
        OnPropertyChanged(nameof(SceneMoves));
        OnPropertyChanged(nameof(ElementFields));
    }

    /// <summary>scale 是界面上的数和文件里的数之比。</summary>
    private ElementField Pour(string title, string key, double min, double max, double step = 0.01, string unit = "s", double scale = 1) =>
        Scaled(title, min, max, step, unit, scale, () => _scene?.PourNumber(key) ?? 0, (s, v) => s.SetPour(key, v));

    private ElementField Select(string title, string key, double fallback, double min, double max, double step) =>
        Scaled(title, min, max, step, "s", 1, () => _scene?.SelectNumber(key, fallback) ?? fallback, (s, v) => s.SetSelectNumber(key, v));

    private ElementField SelectPart(string title, string group, string key, double min, double max, double step, string unit, double scale, double fallback = 0) =>
        Scaled(title, min, max, step, unit, scale, () => _scene?.SelectNumber(group, key, fallback) ?? fallback, (s, v) => s.SetSelectNumber(group, key, v));

    private ElementField Scaled(string title, double min, double max, double step, string unit, double scale, Func<double> get, Action<SceneDocument, double> set)
    {
        double Now() => scale == 100 ? Math.Round(get() * 100) : Math.Round(get(), 2);
        return Always(title, min, max, step, unit, Now, v =>
        {
            if (!double.IsNaN(v) && v != Now()) SetSelect(s => set(s, Math.Round(v / scale, 4)));
        });
    }

    /// <summary>换选时亮一下。</summary>
    public bool SelectPulses
    {
        get => new[] { "outline_bloom", "glow", "scale" }.Any(k => _scene?.SelectNumber("pulse", k, 0) > 0);
        set
        {
            if (value == SelectPulses) return;
            SetSelect(s =>
            {
                s.SetSelectNumber("pulse", "outline_bloom", value ? 1.2 : 0);
                if (value) return;
                s.SetSelectNumber("pulse", "glow", 0);
                s.SetSelectNumber("pulse", "scale", 0);
            });
        }
    }

    /// <summary>选中后微微震颤。</summary>
    public bool SelectTrembles
    {
        get => new[] { "amount", "flicker" }.Any(k => _scene?.SelectNumber("tremor", k, 0) > 0);
        set
        {
            if (value == SelectTrembles) return;
            SetSelect(s =>
            {
                s.SetSelectNumber("tremor", "amount", value ? 0.5 : 0);
                s.SetSelectNumber("tremor", "flicker", value ? 0.2 : 0);
            });
        }
    }

    // ---------------------------------------------------------------- 部件

    private IEnumerable<ElementField> ScenePartFields()
    {
        ScenePartKind kind = PartKind;
        bool light = kind == ScenePartKind.Light, model = kind == ScenePartKind.Model, ring = kind == ScenePartKind.Ring, halo = kind == ScenePartKind.Halo, sprite = kind == ScenePartKind.Sprite, particles = kind == ScenePartKind.Particles;
        var all = new List<ElementField>
        {
        };
        all.AddRange(AnchorFields(kind));
        if (particles) all.AddRange(SourceFields());
        if (!light) all.AddRange(PlaceFields(kind));
        if (!model && !sprite && !particles) all.Add(Tint("颜色", () => PartColor, SetPartColor));
        if (light)
        {
            all.Add(Always("亮度", 0, 300, 5, "%", () => PartStrength, v => PartStrength = v));
            all.Add(Always("Z 轴高度", 5, 500, 5, "px", () => PartHeight, v => PartHeight = v));
            all.Add(OnAxis("光源尺寸", "宽", AxisTone.X, Always("光源宽度", 0, 400, 10, "px", () => PartLightWidth, v => PartLightWidth = v)));
            all.Add(OnAxis("光源尺寸", "高", AxisTone.Y, Always("光源高度", 0, 400, 10, "px", () => PartLightHeight, v => PartLightHeight = v)));
            all.Add(Always("光追阴影", 0, 100, 5, "%", () => PartShadow, v => PartShadow = v));
        }
        if (model)
        {
            all.Add(OnAxis("旋转", "X", AxisTone.X, Always("X 轴旋转", -90, 90, 1, "°", () => PartTilt, v => PartTilt = v)));
            all.Add(OnAxis("旋转", "Y", AxisTone.Y, Always("Y 轴旋转", -180, 180, 5, "°", () => PartYaw, v => PartYaw = v)));
            all.Add(OnAxis("旋转", "Z", AxisTone.Z, Always("Z 轴旋转", -180, 180, 5, "°", () => PartRoll, v => PartRoll = v)));
            all.Add(Always("大小", 8, 128, 1, "px", () => PartSize, v => PartSize = v));
        }
        if (halo) all.Add(When(Always("大小", 10, 300, 2, "px", () => PartDiameter, v => PartDiameter = v), () => PartFixedSize));
        if (ring || halo)
        {
            all.Add(OnAxis("尺寸比例", "宽", AxisTone.X, When(Always("宽度", 20, 250, 1, "%", () => PartScaleX, v => PartScaleX = v), () => PartProportional)));
            all.Add(OnAxis("尺寸比例", "高", AxisTone.Y, When(Always("高度", 20, 250, 1, "%", () => PartScaleY, v => PartScaleY = v), () => PartProportional)));
        }
        if (ring)
        {
            all.Add(Always("线宽", 0.25, 12, 0.25, "px", () => PartLine, v => PartLine = v));
            all.Add(Always("旋转角度", -90, 90, 1, "°", () => PartTilt, v => PartTilt = v));
        }
        if (halo)
        {
            all.Add(Always("不透明度", 0, 100, 1, "%", () => PartOpacity, v => PartOpacity = v));
            all.Add(Switch("固定尺寸", () => PartFixedSize, v => PartFixedSize = v, note: "关闭后，尺寸随候选框缩放。"));
        }
        if (sprite) all.AddRange(SpriteFields());
        if (particles)
        {
            all.AddRange(ParticleFields());
            foreach (ElementField f in all) f.Enabled = () => SceneEditable;
            return all;
        }

        int basic = all.Count;
        all.Add(new()
        {
            Title = "重合的图层一起调整", Kind = ElementFieldKind.Toggle, Note = () => PartLinkSummary, Available = () => PartHasLinks,
            Get = () => PartLinked, Set = v => PartLinked = (bool)v,
        });
        if (model)
        {
            all.Add(Switch("光照响应", () => PartLit, v => PartLit = v, note: LitNote));
            all.Add(When(Always("宝石质感", 0, 100, 1, "%", () => PartGem, v => PartGem = v), () => !PartClear));   // 透光后明暗来自折射
            all.AddRange(ModelShapeFields());
        }
        all.Add(WhenField());
        if (ring)
        {
            all.Add(Always("纵深", 0, 100, 1, "%", () => PartRingDepth, v => PartRingDepth = v));
            all.Add(Always("前侧不透明度", 0, 100, 1, "%", () => PartFront, v => PartFront = v));
            all.Add(Always("后侧不透明度", 0, 100, 1, "%", () => PartBack, v => PartBack = v));
            all.Add(When(Always("圆弧角度", 10, 360, 5, "°", () => PartArc, v => PartArc = v), () => PartHasArc));
            all.Add(Always("起始角度", -180, 360, 5, "°", () => PartStart, v => PartStart = v));
            all.Add(Always("分段数", 1, 36, 1, "", () => PartCount, v => PartCount = v));
            all.Add(Always("刻度长度（0 表示线条）", 0, 20, 0.5, "px", () => PartTicks, v => PartTicks = v));
        }
        foreach (ElementField f in all.Skip(basic)) f.Advanced = true;
        all.AddRange(In(EffectSection, PartEffects(kind)));
        foreach (ElementField f in all) f.Enabled = () => SceneEditable;
        return all;
    }

    private IEnumerable<ElementField> PartEffects(ScenePartKind kind)
    {
        bool light = kind == ScenePartKind.Light, model = kind == ScenePartKind.Model, ring = kind == ScenePartKind.Ring, halo = kind == ScenePartKind.Halo;
        IEnumerable<ElementField> all = Array.Empty<ElementField>();
        if (model || ring) all = all.Concat(EffectGroup("turn", Always("旋转速度", -180, 180, 1, "°/s", () => PartTurn, v => PartTurn = v)));
        if (model) all = all.Concat(EffectGroup("react", Always("每次转动", -360, 360, 5, "°", () => PartReact, v => PartReact = v)));
        if (model) all = all.Concat(EffectGroup("refract", ClearFields().ToArray()));
        if (model || ring)
        {
            all = all.Concat(EffectGroup("soft_shadow", Always("强度", 0, 100, 1, "%", () => PartShadow, v => PartShadow = v)))
                .Concat(EffectGroup("bloom", Always("强度", 0, 400, 5, "%", () => PartBloom, v => PartBloom = v)));
        }
        if (ring)
        {
            all = all.Concat(EffectGroup("ring_glow", Always("大小", 0, 24, 0.5, "px", () => PartRingGlow, v => PartRingGlow = v)))
                .Concat(EffectGroup("trail", When(new ElementField { Title = "拖尾", Kind = ElementFieldKind.Mark }, () => PartHasArc)));
        }
        if (kind is ScenePartKind.Sprite or ScenePartKind.Particles) all = all.Concat(EffectGroup("bloom", Always("强度", 0, 400, 5, "%", () => PartBloom, v => PartBloom = v)));
        if (light || halo)
        {
            all = all.Concat(EffectGroup("breathe",
                Always("呼吸幅度", 5, 100, 5, "%", () => PartPulseAmount, v => PartPulseAmount = v),
                Always("呼吸周期", 0.5, 20, 0.5, "s", () => PartPulsePeriod, v => PartPulsePeriod = v),
                Fine(Always("呼吸相位", -180, 360, 5, "°", () => PartPulsePhase, v => PartPulsePhase = v))));
        }
        if (!ring && kind != ScenePartKind.Particles)
        {
            // 灯光按跟随矩形的百分比摆，其余按 px，也只有后者能前后摆
            double x = light ? 100 : 300, step = light ? 5 : 1;
            string unit = light ? "%" : "px";
            all = all.Concat(EffectGroup("sway",
                OnAxis("振幅", "X", AxisTone.X, Always("左右摆幅", -x, x, step, unit, () => PartSwayX, v => PartSwayX = v)),
                OnAxis("振幅", "Y", AxisTone.Y, Always("上下摆幅", -100, 100, step, unit, () => PartSwayY, v => PartSwayY = v)),
                OnAxis("振幅", "Z", AxisTone.Z, When(Always("前后摆幅", -200, 200, 1, "px", () => PartSwayZ, v => PartSwayZ = v), () => PartSwaysByDistance)),
                Always("摆动周期", 0.5, 20, 0.5, "s", () => PartSwayPeriod, v => PartSwayPeriod = v),
                Fine(OnAxis("相位", "X", AxisTone.X, Always("X 轴相位", -180, 360, 5, "°", () => PartSwayPhaseX, v => PartSwayPhaseX = v))),
                Fine(OnAxis("相位", "Y", AxisTone.Y, Always("Y 轴相位", -180, 360, 5, "°", () => PartSwayPhaseY, v => PartSwayPhaseY = v))),
                Fine(OnAxis("相位", "Z", AxisTone.Z, When(Always("Z 轴相位", -180, 360, 5, "°", () => PartSwayPhaseZ, v => PartSwayPhaseZ = v), () => PartSwaysByDistance)))));
        }
        if (model || ring)
        {
            all = all.Concat(EffectGroup("light",
                Tint("颜色", () => PartOwnLightColor, SetPartOwnLightColor),
                Always("亮度", 0, 500, 5, "%", () => PartOwnLightStrength, v => PartOwnLightStrength = v),
                Always("高度", 1, 200, 1, "px", () => PartOwnLightHeight, v => PartOwnLightHeight = v),
                Switch("呼吸", () => PartOwnLightPulses, v => PartOwnLightPulses = v),
                When(Always("呼吸幅度", 5, 100, 5, "%", () => PartOwnLightAmount, v => PartOwnLightAmount = v), () => PartOwnLightPulses),
                When(Always("呼吸周期", 0.5, 20, 0.5, "s", () => PartOwnLightPeriod, v => PartOwnLightPeriod = v), () => PartOwnLightPulses),
                Fine(When(Always("呼吸相位", -180, 360, 5, "°", () => PartOwnLightPhase, v => PartOwnLightPhase = v), () => PartOwnLightPulses))));
        }
        return all.Concat(PartPropEffects(kind));
    }

    // ---------------------------------------------------------------- 部件的光影

    private bool IsSolidPart => PartKind is ScenePartKind.Model or ScenePartKind.Ring;

    private bool PartBlooms => IsSolidPart || PartKind is ScenePartKind.Sprite or ScenePartKind.Particles;

    private double PartRatio(string key) => Math.Round(PartNumber(key, 0) * 100);
    private void SetPartRatio(string key, double value) =>
        SetPart(double.IsNaN(value) || value == PartRatio(key), (s, p) => SetOrRemove(s, p, key, Math.Round(value / 100, 4)));

    /// <summary>投在候选框上的柔和阴影；灯光为光线追踪的阴影有多深。</summary>
    public double PartShadow
    {
        get => IsSolidPart || PartKind == ScenePartKind.Light ? PartRatio("shadow") : 0;
        set { if (IsSolidPart || PartKind == ScenePartKind.Light) SetPartRatio("shadow", value); }
    }

    public double PartBloom
    {
        get => PartBlooms ? PartRatio("bloom") : 0;
        set { if (PartBlooms) SetPartRatio("bloom", value); }
    }

    /// <summary>光环近大远小的程度。</summary>
    public double PartRingDepth
    {
        get => PartKind == ScenePartKind.Ring ? PartRatio("depth") : 0;
        set { if (PartKind == ScenePartKind.Ring) SetPartRatio("depth", value); }
    }

    public double PartGem
    {
        get => PartKind == ScenePartKind.Model ? PartRatio("gem") : 0;
        set { if (PartKind == ScenePartKind.Model) SetPartRatio("gem", value); }
    }

    public bool PartLit
    {
        get => PartKind != ScenePartKind.Model || _scene?.IsLit(SelectedPart) != false;
        set => SetPart(PartKind != ScenePartKind.Model || value == PartLit, (s, p) => s.SetLit(p, value));
    }

    /// <summary>模型和光环自己带一盏灯，照亮周围，也映在“反光”的材质上。</summary>
    public bool PartGlowsItself
    {
        get => IsSolidPart && _scene?.HasLight(SelectedPart) == true;
        set => SetPart(!IsSolidPart || value == PartGlowsItself, (s, p) => s.SetLight(p, value));
    }

    public string PartOwnLightColor => PartGlowsItself ? _scene!.LightColor(SelectedPart) : "#FFFFFF";

    public void SetPartOwnLightColor(string hex)
    {
        if (Models.AppearanceHex.Normalize(hex) is not { Length: >= 7 } c) return;
        SetPart(!PartGlowsItself || c[..7].Equals(PartOwnLightColor, StringComparison.OrdinalIgnoreCase), (s, p) => s.SetLightColor(p, c[..7]));
    }

    private double OwnLight(string key, double fallback) => PartGlowsItself ? _scene!.LightNumber(SelectedPart, key, fallback) : fallback;

    public double PartOwnLightStrength
    {
        get => Math.Round(OwnLight("intensity", 1) * 100);
        set => SetPart(double.IsNaN(value) || !PartGlowsItself || value == PartOwnLightStrength, (s, p) => s.SetLightNumber(p, "intensity", Math.Round(value / 100, 4)));
    }

    public double PartOwnLightHeight
    {
        get => Math.Round(OwnLight("height", 14));
        set => SetPart(double.IsNaN(value) || !PartGlowsItself || value == PartOwnLightHeight, (s, p) => s.SetLightNumber(p, "height", value));
    }

    public bool PartOwnLightPulses
    {
        get => PartGlowsItself && _scene!.HasLightPulse(SelectedPart);
        set => SetPart(!PartGlowsItself || value == PartOwnLightPulses, (s, p) => s.SetLightPulse(p, value));
    }

    private double OwnPulse(string key, double fallback) => PartOwnLightPulses ? _scene!.LightPulseNumber(SelectedPart, key, fallback) : fallback;

    private void SetOwnPulse(string key, double now, double value, double unit = 1) =>
        SetPart(double.IsNaN(value) || !PartOwnLightPulses || value == now, (s, p) => s.SetLightPulseNumber(p, key, Math.Round(value * unit, 4)));

    public double PartOwnLightAmount
    {
        get => Math.Round(OwnPulse("amount", 0.35) * 100);
        set => SetOwnPulse("amount", PartOwnLightAmount, value, 0.01);
    }

    public double PartOwnLightPeriod
    {
        get => Math.Round(OwnPulse("period", 3), 1);
        set => SetOwnPulse("period", PartOwnLightPeriod, value);
    }

    public double PartOwnLightPhase
    {
        get => Math.Round(OwnPulse("phase", 0));
        set => SetOwnPulse("phase", PartOwnLightPhase, value);
    }
}
