using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>环境光影、玻璃覆层和旋转过渡。范围和默认值与 Mac 相同。</summary>
public sealed partial class AppearanceViewModel
{
    private static readonly string[] EnvironmentLights = { "sky", "ground", "window" };

    // ---------------------------------------------------------------- 整个场景

    /// <summary>材质映出周围的天光、地面和窗。</summary>
    public bool ReflectsEnvironment => _scene?.EnvironmentNumber("intensity") > 0;

    public double SceneContact
    {
        get => Math.Round((_scene?.Contact ?? 0) * 100);
        set => SetSurroundings(double.IsNaN(value) || value == SceneContact, s => s.Contact = Math.Round(value / 100, 4));
    }

    /// <summary>环境反射的强度，0 为没有。</summary>
    public double EnvironmentStrength
    {
        get => Surrounding("intensity", 100);
        set => SetSurroundings(double.IsNaN(value) || value == EnvironmentStrength, s => s.SetEnvironmentNumber("intensity", Math.Round(value / 100, 4)));
    }

    public double WindowTurn
    {
        get => Surrounding("turn", 1);
        set => SetSurrounding(WindowTurn, value, "turn", 1);
    }

    public double WindowSize
    {
        get => Surrounding("size", 100);
        set => SetSurrounding(WindowSize, value, "size", 100);
    }

    public double EnvironmentSoft
    {
        get => Surrounding("soft", 100);
        set => SetSurrounding(EnvironmentSoft, value, "soft", 100);
    }

    private double Surrounding(string key, double scale) => Math.Round((_scene?.EnvironmentNumber(key) ?? 0) * scale);

    /// <summary>没有环境反射时，其余几项不写进文件。</summary>
    private void SetSurrounding(double now, double value, string key, double scale) =>
        SetSurroundings(double.IsNaN(value) || value == now || !ReflectsEnvironment, s => s.SetEnvironmentNumber(key, Math.Round(value / scale, 4)));

    private void SetSurroundings(bool same, Action<SceneDocument> change)
    {
        if (same || !SceneEditable) return;
        SetWhole(false, change);
        NotifyLight();
        OnPropertyChanged(nameof(ElementFields));
    }

    /// <summary>light 为 sky、ground、window。没有自己设时，是引擎从场景的光里取到的颜色。</summary>
    public string EnvironmentColor(string light) => _scene?.EnvironmentColor(light) ?? "#FFFFFF";

    public void SetEnvironmentColor(string light, string hex)
    {
        if (Models.AppearanceHex.Normalize(hex) is not { Length: >= 7 } c) return;
        SetSurroundings(!ReflectsEnvironment || c[..7].Equals(EnvironmentColor(light), StringComparison.OrdinalIgnoreCase), s => s.SetEnvironmentColor(light, c[..7]));
    }

    public bool EnvironmentRecolored => EnvironmentLights.Any(l => _scene?.EnvironmentOwnColor(l) != null);

    public void ResetEnvironmentColors() => SetSurroundings(!EnvironmentRecolored, s =>
    {
        foreach (string light in EnvironmentLights) s.SetEnvironmentColor(light, null);
    });

    private IEnumerable<ElementField> SurroundingFields() =>
        EffectGroup("bloom", Always("强度", 0, 100, 1, "%", () => SceneGlarePercent, v => SceneGlarePercent = v))
        .Concat(EffectGroup("contact", Always("强度", 0, 100, 1, "%", () => SceneContact, v => SceneContact = v)))
        .Concat(EffectGroup("environment", new[]
        {
            Always("强度", 0, 200, 5, "%", () => EnvironmentStrength, v => EnvironmentStrength = v),
        }.Concat(new[]
        {
            Tint("天光颜色", () => EnvironmentColor("sky"), v => SetEnvironmentColor("sky", v)),
            Tint("地面颜色", () => EnvironmentColor("ground"), v => SetEnvironmentColor("ground", v)),
            Tint("窗光颜色", () => EnvironmentColor("window"), v => SetEnvironmentColor("window", v)),
            When(Act("", new ElementButton("恢复自动颜色", ResetEnvironmentColors)), () => EnvironmentRecolored),
            Always("窗光方位", -180, 180, 5, "°", () => WindowTurn, v => WindowTurn = v),
            Always("窗光大小", 20, 300, 5, "%", () => WindowSize, v => WindowSize = v),
            Always("柔和度", 0, 100, 1, "%", () => EnvironmentSoft, v => EnvironmentSoft = v),
        }.Select(f => When(f, () => ReflectsEnvironment))).ToArray()))
        .Concat(PixelFields())
        .Concat(EffectGroup("hdr", new ElementField
        {
            Title = "高光强度", Maximum = 100, Step = 5, Unit = "%", Note = () => "Windows 暂按普通亮度显示，在 Mac 的 HDR 屏幕上高光更亮。",
            Get = () => SceneHdrStrength, Set = v => SceneHdrStrength = (double)v,
        }));

    /// <summary>高动态范围：在线性浮点里合成，屏幕有余量时高光可以比白色更亮。</summary>
    public bool SceneHdr
    {
        get => _scene?.SceneProp("hdr") != null;
        set => SetSurroundings(value == SceneHdr, s => s.SetSceneProp(new[] { "hdr" }, value ? new System.Text.Json.Nodes.JsonObject { ["strength"] = 0.5 } : null));
    }

    public double SceneHdrStrength
    {
        get => Math.Round((SceneDocument.NumberOf(_scene?.SceneProp("hdr", "strength")) ?? 0.5) * 100);
        set => SetSurroundings(!SceneHdr || double.IsNaN(value) || value == SceneHdrStrength, s => s.SetSceneProp(new[] { "hdr", "strength" }, Math.Round(value) / 100));
    }

    // ---------------------------------------------------------------- 玻璃覆层

    private bool HasGlass => HasBoxEffect("glass") && SceneActive;

    private double Glass(string key, double scale)
    {
        double v = HasGlass ? _scene!.GlassNumber(MaterialSlot, key) * scale : 0;
        return scale == 1 ? v : Math.Round(v);
    }

    private void SetGlass(double now, double value, string key, double scale) =>
        SetShape(double.IsNaN(value) || value == now || !HasGlass, (s, slot) => s.SetGlassNumber(slot, key, Math.Round(value / scale, 4)));

    /// <summary>边缘鼓起的宽度。</summary>
    public double GlassThickness
    {
        get => Glass("thickness", 1);
        set => SetGlass(GlassThickness, value, "thickness", 1);
    }

    /// <summary>边缘把底下的字折弯多少，0 为不变形。</summary>
    public double GlassBend
    {
        get => Glass("bend", 100);
        set => SetGlass(GlassBend, value, "bend", 100);
    }

    /// <summary>折弯的边上红蓝分开多少，不折弯时看不出来。</summary>
    public double GlassDispersion
    {
        get => Glass("dispersion", 100);
        set => SetGlass(GlassDispersion, value, "dispersion", 100);
    }

    public double GlassShine
    {
        get => Glass("shine", 100);
        set => SetGlass(GlassShine, value, "shine", 100);
    }

    public double GlassSoft
    {
        get => Glass("soft", 100);
        set => SetGlass(GlassSoft, value, "soft", 100);
    }

    public double GlassTint
    {
        get => Glass("tint", 100);
        set
        {
            // 白色染上去看不出来，还没选颜色时先给一个
            bool plain = value > 0 && GlassColor.Equals("#FFFFFF", StringComparison.OrdinalIgnoreCase);
            SetShape(double.IsNaN(value) || value == GlassTint || !HasGlass, (s, slot) =>
            {
                if (plain) s.SetGlassColor(slot, GlassStain);
                s.SetGlassNumber(slot, "tint", Math.Round(value / 100, 4));
            });
        }
    }

    private const string GlassStain = "#9CC8FF";

    public string GlassColor => HasGlass ? _scene!.GlassColor(MaterialSlot) : "#FFFFFF";

    public void SetGlassColor(string hex)
    {
        if (Models.AppearanceHex.Normalize(hex) is not { Length: >= 7 } c) return;
        SetShape(!HasGlass || c[..7].Equals(GlassColor, StringComparison.OrdinalIgnoreCase), (s, slot) =>
        {
            s.SetGlassColor(slot, c[..7]);
            if (s.GlassNumber(slot, "tint") <= 0) s.SetGlassNumber(slot, "tint", 0.3);   // 强度是 0 时选什么颜色都看不出来
        });
    }

    private IEnumerable<ElementField> GlassFields() => EffectGroup("glass",
        Always("厚度", 1, 40, 0.5, "px", () => GlassThickness, v => GlassThickness = v),
        Always("折射强度", 0, 100, 1, "%", () => GlassBend, v => GlassBend = v),
        When(Always("色散强度", 0, 100, 1, "%", () => GlassDispersion, v => GlassDispersion = v), () => GlassBend > 0),
        Always("反射强度", 0, 400, 5, "%", () => GlassShine, v => GlassShine = v),
        Always("柔和度", 0, 100, 1, "%", () => GlassSoft, v => GlassSoft = v),
        Always("染色强度", 0, 100, 1, "%", () => GlassTint, v => GlassTint = v),
        Tint("染色颜色", () => GlassColor, SetGlassColor));

    // ---------------------------------------------------------------- 旋转过渡

    /// <summary>每换选一次，模型绕竖轴多转多少度。</summary>
    public double PartReact
    {
        get => PartKind == ScenePartKind.Model ? Math.Round(PartNumber("react", 0)) : 0;
        set => SetPart(double.IsNaN(value) || PartKind != ScenePartKind.Model || value == PartReact, (s, p) =>
        {
            if (value != 0) s.SetNumber(p, "react", Math.Clamp(value, -360, 360));
            else s.Remove(p, "react");
        });
    }
}
