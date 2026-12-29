using System.IO.Compression;
using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>方寸绘境：新字段的读写、两套基础样式互换、与 Mac 外观包互通。</summary>
public class AppearanceGalleryTests
{
    private static AppearanceSettings Parse(string json)
    {
        using JsonDocument doc = JsonDocument.Parse(json);
        return AppearanceFormat.Parse(doc.RootElement);
    }

    [Fact]
    public void Font_weights_default_to_follow_and_cross_to_mac()
    {
        // 旧文件只有加粗开关：字重取默认（文字 400，高亮、序号 0 = 跟随）
        AppearanceSettings old = Parse("""{"bold_highlight":true}""");
        Assert.Equal(400, old.Extras.Number("font_weight"));
        Assert.Equal(0, old.Extras.Number("highlight_font_weight"));
        Assert.Equal(0, old.Extras.Number("label_font_weight"));

        AppearanceSettings s = Parse("""{"font_weight":350,"highlight_font_weight":780,"label_font_weight":1200}""");
        Assert.Equal(350, s.Extras.Number("font_weight"));
        Assert.Equal(780, s.Extras.Number("highlight_font_weight"));
        Assert.Equal(900, s.Extras.Number("label_font_weight"));

        // 与 Mac 外观包互通（驼峰键）
        var mac = AppearanceFormat.ToMac(s, s.Colors, new Dictionary<string, string>());
        Assert.Equal(350, (double)mac["fontWeight"]!);
        Assert.Equal(780, (double)mac["highlightFontWeight"]!);
        using JsonDocument doc = JsonDocument.Parse(mac.ToJsonString());
        Dictionary<string, object?> back = AppearanceFormat.FromMac(doc.RootElement);
        Assert.Equal(350.0, back["font_weight"]);
        Assert.Equal(900.0, back["label_font_weight"]);
    }

    [Fact]
    public void Pager_follows_label_until_set_and_survives_export()
    {
        var names = new Dictionary<string, string>();
        // 没设过的不写进外观包，读回来仍是跟随
        AppearanceSettings plain = Parse("{}");
        Assert.DoesNotContain("pager", AppearanceFormat.ToMac(plain, plain.Colors, names).ToJsonString());

        AppearanceSettings s = Parse("""{"color_pager":"#ff8800","pager_font_size":20.5,"pager_font_weight":700,"pager_spacing":0}""");
        var mac = AppearanceFormat.ToMac(s, s.Colors, names);
        Assert.Equal("#FF8800", (string)mac["pagerColorHex"]!);
        Assert.Equal(20.5, (double)mac["pagerFontSize"]!);
        using JsonDocument doc = JsonDocument.Parse(mac.ToJsonString());
        AppearanceSettings back = AppearanceFormat.FromFlat(AppearanceFormat.FromMac(doc.RootElement));
        foreach (string k in AppearanceFormat.PagerKeys) Assert.Equal(s.Extras.Get(k), back.Extras.Get(k));

        // 预设连箭头颜色一起换
        Assert.Equal("", AppearanceFormat.ApplyPreset(s, AppearancePreset.DarkMinimal).Extras.Text("color_pager"));
    }

    [Fact]
    public void Preset_puts_highlight_weight_back_to_follow()
    {
        AppearanceSettings s = Parse("""{"highlight_font_weight":300}""");
        AppearanceSettings p = AppearanceFormat.ApplyPreset(s, AppearancePreset.WeChat);
        Assert.Equal(0, p.Extras.Number("highlight_font_weight"));
    }

    [Fact]
    public void Scene_theme_round_trips_and_preset_clears_it()
    {
        AppearanceSettings s = Parse("""{"scene_theme":"frosted_glass"}""");
        Assert.Equal("frosted_glass", s.Extras.Text("scene_theme"));
        Assert.Contains("\"scene_theme\":\"frosted_glass\"", AppearanceFormat.Serialize(s));
        Assert.Equal("", Parse("""{"scene_theme":"../x"}""").Extras.Text("scene_theme"));

        var mac = AppearanceFormat.ToMac(s, s.Colors, new Dictionary<string, string>());
        Assert.Equal("frosted_glass", (string)mac["sceneTheme"]!);

        // 场景会盖住预设的配色，套用预设时一并取消
        Assert.Equal("", AppearanceFormat.ApplyPreset(s, AppearancePreset.WeChat).Extras.Text("scene_theme"));
    }

    [Fact]
    public void Card_payload_is_a_single_row_without_comments()
    {
        string json = AppearanceFormat.CardJson(Parse("""{"experimental_shader":"liquid_prism","layout":"vertical","show_preedit":true,"corner_radius":15}"""), dark: true);
        AppearanceSettings s = Parse(json);
        Assert.Equal("liquid_prism", s.Extras.Text("scene_theme"));
        Assert.Equal("horizontal", s.Layout);
        Assert.False(s.Extras.Flag("show_preedit"));
        Assert.False(s.ShowPagination);
        Assert.Equal(15, s.CornerRadius);
        Assert.False(s.ShowComment);
        Assert.Equal("light", Parse(AppearanceFormat.CardJson(Parse("""{"theme":"system"}"""), dark: false)).Theme);
    }

    [Fact]
    public void Card_frame_centers_the_box_and_shrinks_only_for_solid_parts()
    {
        // 光影再大也不影响大小和位置
        var plain = new CardFrame(400, 200, new(100, 80, 200, 40), new(100, 80, 200, 40));
        Assert.Equal((1.0, -30.0, -25.0), plain.Place(340, 150));
        // 装置上边伸得多，往下挪到刚好露出来
        var tall = plain with { Solid = new(100, 10, 200, 110) };
        Assert.Equal((1.0, -30.0, -4.0), tall.Place(340, 150));
        // 两边放不下才缩小
        var (scale, left, _) = (plain with { Solid = new(0, 80, 400, 40) }).Place(340, 150);
        Assert.Equal(328 / 400.0, scale, 6);
        Assert.Equal(6, left, 6);
        Assert.Equal(1, CardFrame.Zoom(16));
    }

    [Fact]
    public void Legacy_shader_becomes_scene_theme()
    {
        AppearanceSettings s = Parse("""{"experimental_shader":"celestial_orrery","other_style_saved":true,"other_experimental_shader":"liquid_prism"}""");
        Assert.Equal("celestial_orrery", s.Extras.Text("scene_theme"));
        Assert.Equal("liquid_prism", s.Extras.Text("other_scene_theme"));
        Assert.DoesNotContain("experimental_shader", AppearanceFormat.Serialize(s));
        Assert.Equal("crystal", Parse("""{"experimental_shader":"liquid_prism","scene_theme":"crystal"}""").Extras.Text("scene_theme"));
        Assert.Equal("", Parse("""{"experimental_shader":""}""").Extras.Text("scene_theme"));

        // 旧外观包
        using JsonDocument doc = JsonDocument.Parse("""{"experimentalShader":"liquid_prism"}""");
        Assert.Equal("liquid_prism", AppearanceFormat.FromFlat(AppearanceFormat.FromMac(doc.RootElement)).Extras.Text("scene_theme"));
    }

    [Fact]
    public void Scene_themes_are_listed_from_files()
    {
        string root = Path.Combine(Path.GetTempPath(), "suzu-scenes-" + Guid.NewGuid().ToString("N"));
        string user = Path.Combine(root, "user"), shared = Path.Combine(root, "shared");
        Directory.CreateDirectory(user);
        Directory.CreateDirectory(shared);
        try
        {
            File.WriteAllText(Path.Combine(shared, "a.json"), """{"name":"内置"}""");
            File.WriteAllText(Path.Combine(user, "a.json"), """{"name":"自制"}""");
            File.WriteAllText(Path.Combine(shared, "broken.json"), "{");
            File.WriteAllText(Path.Combine(shared, "bad name.json"), """{"name":"x"}""");
            File.WriteAllText(Path.Combine(shared, "a.glb"), "");

            var list = SceneThemes.List(new[] { "", user, shared, Path.Combine(root, "none") });
            Assert.Equal(new[] { "a:自制", "broken:broken" }, list.Select(t => t.Id + ":" + t.Name).OrderBy(x => x, StringComparer.Ordinal));
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    [Fact]
    public void New_fields_round_trip_and_clamp()
    {
        AppearanceSettings s = Parse("""
            {"shadow_mode":"custom","shadow_color":"#010201a9","shadow_radius":99,"badge_scale":1.05,
             "border_per_side":true,"border_top":1.5,"widget_anchor":0.9,"background_image":"bg.png",
             "frame_mode":"pieces","frame_piece_top":"03-top.png","frame_part_top_y":-2.5,
             "frame_piece_left":"l.png","frame_part_left_pixelated":true,"frame_part_left_scale":3.4,
             "panel_padding_y":18,"color_text":"#FFFFFF80"}
            """);
        Assert.Equal("custom", s.Extras.Text("shadow_mode"));
        Assert.Equal("#010201A9", s.Extras.Text("shadow_color"));
        Assert.Equal(30, s.Extras.Number("shadow_radius"));
        Assert.Equal(1.05, s.Extras.Number("badge_scale"));
        Assert.Equal(1, s.Extras.Number("widget_anchor"));
        Assert.Equal(-2.5, s.Extras.Number("frame_part_top_y"));
        Assert.Equal(3, s.Extras.Number("frame_part_left_scale"));
        Assert.Equal(18, s.PanelPaddingY);
        Assert.Equal("#FFFFFF80", s.Colors.Text);
        // 旧文件没有装饰开关：有图片就当作开着
        Assert.True(s.Extras.Flag("decorations_enabled"));

        string json = AppearanceFormat.Serialize(s);
        Assert.Contains("\"badge_scale\":1.05", json);
        Assert.Contains("\"font_size\":16", json);
        Assert.Equal(s, Parse(json));
    }

    [Fact]
    public void Invalid_values_fall_back_to_defaults()
    {
        AppearanceSettings s = Parse("""{"shadow_mode":"fancy","background_image":"../evil.png","border_color":"red","decorations_enabled":false,"widget_image":"w.png"}""");
        Assert.Equal("system", s.Extras.Text("shadow_mode"));
        Assert.Equal("", s.Extras.Text("background_image"));
        Assert.Equal("#C8C8CC", s.Extras.Text("border_color"));
        Assert.False(s.Extras.Flag("decorations_enabled"));
        Assert.Equal(AppearanceExtras.Empty, Parse("{}").Extras);
    }

    [Fact]
    public void Decorations_switch_only_shows_or_hides_the_pictures()
    {
        // 旧版在这里存过另一套样式：开关装饰曾经把整套外观换成它
        AppearanceSettings off = Parse("""
            {"theme":"custom","color_panel_bg":"#111111","font_size":14,"scene_theme":"crystal",
             "other_style_saved":true,"other_theme":"dark","other_font_size":20}
            """);
        AppearanceSettings on = AppearanceFormat.SetDecorations(off, true);
        Assert.True(on.Extras.Flag("decorations_enabled"));
        Assert.Equal(("custom", "#111111", 14, "crystal"), (on.Theme, on.Colors.PanelBackground, on.FontSize, on.Extras.Text("scene_theme")));
        Assert.Equal(off, AppearanceFormat.SetDecorations(on, false));
    }

    [Fact]
    public void Import_keeps_local_other_style()
    {
        AppearanceSettings local = Parse("""{"theme":"dark","decorations_enabled":false}""");
        AppearanceSettings theme = Parse("""{"theme":"custom","color_panel_bg":"#444444","decorations_enabled":true,"other_style_saved":true,"other_theme":"light"}""");
        AppearanceSettings merged = AppearanceFormat.AdoptOtherStyle(theme, local);
        Assert.Equal("dark", merged.Extras.Text("other_theme"));
    }

    [Fact]
    public void Mac_package_round_trips()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-archive-" + Guid.NewGuid().ToString("N"));
        string skins = Path.Combine(dir, "skins");
        Directory.CreateDirectory(skins);
        byte[] png = { 0x89, (byte)'P', (byte)'N', (byte)'G', 13, 10, 26, 10, 0, 0 };
        byte[] gif = { (byte)'G', (byte)'I', (byte)'F', (byte)'8', (byte)'9', (byte)'a', 0 };
        File.WriteAllBytes(Path.Combine(skins, "bg-1.png"), png);
        File.WriteAllBytes(Path.Combine(skins, "w-src.gif"), gif);
        File.WriteAllBytes(Path.Combine(skins, "top-1.png"), png);
        try
        {
            AppearanceSettings s = Parse("""
                {"layout":"vertical","theme":"custom","color_text":"#FAFAFA","decorations_enabled":true,
                 "background_image":"bg-1.png","widget_source":"w-src.gif","frame_mode":"pieces",
                 "frame_piece_top":"top-1.png","frame_part_top_y":-2.5,"badge_scale":1.05,
                 "highlight_text_fill":"image","highlight_text_fill_image":"bg-1.png",
                 "other_style_saved":true,"other_theme":"dark"}
                """);
            string zip = Path.Combine(dir, "theme.zip");
            AppearanceArchive.Export(s, s.Colors, skins, zip);

            using (ZipArchive z = ZipFile.OpenRead(zip))
            {
                Assert.NotNull(z.GetEntry("skins/01-background.png"));
                Assert.NotNull(z.GetEntry("skins/02-widget-original.gif"));
                Assert.NotNull(z.GetEntry("skins/03-top.png"));
                using JsonDocument mac = JsonDocument.Parse(z.GetEntry("appearance.json")!.Open());
                JsonElement root = mac.RootElement;
                Assert.Equal("#FAFAFA", root.GetProperty("textColorHex").GetString());
                Assert.Equal("03-top.png", root.GetProperty("framePieces").GetProperty("top").GetString());
                Assert.Equal(-2.5, root.GetProperty("frameParts").GetProperty("top").GetProperty("y").GetDouble());
                Assert.Equal(1, root.GetProperty("suzuThemeVersion").GetInt32());
                Assert.False(root.TryGetProperty("otherBasicStyle", out _));
                Assert.False(root.TryGetProperty("layout", out _));
            }

            AppearanceArchive.Contents c = AppearanceArchive.Read(zip);
            Assert.Equal("custom", c.Settings.Theme);
            Assert.Equal("#FAFAFA", c.Settings.Colors.Text);
            Assert.Equal(1.05, c.Settings.Extras.Number("badge_scale"));
            Assert.Equal(-2.5, c.Settings.Extras.Number("frame_part_top_y"));
            Assert.False(c.Settings.Extras.Flag("other_style_saved"));
            string top = c.Settings.Extras.Text("frame_piece_top");
            Assert.StartsWith("03-top-", top);
            Assert.EndsWith(".png", top);
            Assert.EndsWith(".gif", c.Settings.Extras.Text("widget_source"));
            string fill = c.Settings.Extras.Text("highlight_text_fill_image");
            Assert.Equal("image", c.Settings.Extras.Text("highlight_text_fill"));
            Assert.Equal(png, c.Images[fill]);
            Assert.Equal(3, c.Images.Count);

            string target = Path.Combine(dir, "skins2");
            AppearanceArchive.Install(c, target);
            Assert.Equal(png, File.ReadAllBytes(Path.Combine(target, top)));
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void Reads_the_bundled_mac_preset()
    {
        string preset = Path.Combine(AppContext.BaseDirectory, "Resources", "Octopet.zip");
        Assert.True(File.Exists(preset), $"找不到随仓预设包：{preset}");
        AppearanceArchive.Contents c = AppearanceArchive.Read(preset);
        Assert.True(c.Settings.Extras.Flag("decorations_enabled"));
        Assert.Equal("pieces", c.Settings.Extras.Text("frame_mode"));
        Assert.Equal(-2.5, c.Settings.Extras.Number("frame_part_top_y"));
        Assert.Equal("custom", c.Settings.Extras.Text("shadow_mode"));
        Assert.Equal("#664FB49E", c.Settings.Colors.HighlightBackground);
        Assert.Equal(17, c.Settings.FontSize);
        Assert.Equal(12, c.Settings.LabelFontSize);
        Assert.Equal(0.475, c.Settings.Extras.Number("frame_scale"));
        Assert.Equal(-7, c.Settings.Extras.Number("widget_x"));
        Assert.Equal(1, c.Settings.Extras.Number("widget_anchor"));
        Assert.Equal(7, c.Settings.Extras.Number("background_scroll_speed"));
        Assert.Equal(0.5, c.Settings.Extras.Number("badge_offset_x"));
        Assert.Equal(6, c.Images.Count);
    }

    [Fact]
    public void Fractional_font_sizes_are_preserved_across_round_trip()
    {
        AppearanceSettings s = Parse("""{"font_size":16.5,"label_font_size":13.5}""");
        Assert.Equal(16.5, s.FontSize);
        Assert.Equal(13.5, s.LabelFontSize);
        string json = AppearanceFormat.Serialize(s);
        Assert.Contains("\"font_size\":16.5", json);
        Assert.Contains("\"label_font_size\":13.5", json);
        Assert.Equal(s, Parse(json));
    }

    [Fact]
    public void Exported_mac_json_includes_all_seven_frame_part_fields()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-m5-" + Guid.NewGuid().ToString("N"));
        try
        {
            string skins = Path.Combine(dir, "skins");
            Directory.CreateDirectory(skins);
            byte[] png = { 0x89, (byte)'P', (byte)'N', (byte)'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 0 };
            File.WriteAllBytes(Path.Combine(skins, "piece-top.png"), png);

            AppearanceSettings s = Parse("""
                {"decorations_enabled":true,"frame_mode":"pieces","frame_piece_top":"piece-top.png",
                 "frame_part_top_scale":0.75,"frame_part_top_y":-2}
                """);
            string zipPath = Path.Combine(dir, "out.zip");
            AppearanceArchive.Export(s, AppearanceColors.Light, skins, zipPath);

            using ZipArchive zip = ZipFile.OpenRead(zipPath);
            using StreamReader sr = new(zip.GetEntry("appearance.json")!.Open());
            using JsonDocument doc = JsonDocument.Parse(sr.ReadToEnd());
            JsonElement root = doc.RootElement;
            Assert.Equal(1, root.GetProperty("suzuThemeVersion").GetInt32());
            JsonElement topPart = root.GetProperty("frameParts").GetProperty("top");
            foreach (string field in new[] { "scale", "x", "y", "edge", "pixelated", "removeBackground", "restorePixels" })
            {
                Assert.True(topPart.TryGetProperty(field, out _), $"Mac ThemeArchive 要求 frameParts 每块写全 7 个字段，缺少：{field}");
            }
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void Archive_handles_overflow_number_heic_source_and_path_traversal()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-bad-" + Guid.NewGuid().ToString("N"));
        try
        {
            Directory.CreateDirectory(dir);
            byte[] png = { 0x89, (byte)'P', (byte)'N', (byte)'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 0 };
            // 伪造 HEIC 文件头（ftypheic）
            byte[] heic = { 0, 0, 0, 0x18, (byte)'f', (byte)'t', (byte)'y', (byte)'p', (byte)'h', (byte)'e', (byte)'i', (byte)'c' };

            // 1. C1：超大数值 1e400 不崩溃，回退默认值；C3：HEIC 原图被丢弃，处理图照常导入
            string zip1 = Path.Combine(dir, "overflow-and-heic.zip");
            using (var z = ZipFile.Open(zip1, ZipArchiveMode.Create))
            {
                using (var w = new StreamWriter(z.CreateEntry("appearance.json").Open()))
                {
                    w.Write("""
                        {"suzuThemeVersion":1,"fontSize":1e400,"frameMode":"whole",
                         "backgroundImage":"bg.png","backgroundSource":"bg-orig.heic","widgetImage":""}
                        """);
                }
                using (var s = z.CreateEntry("skins/bg.png").Open()) s.Write(png);
                using (var s = z.CreateEntry("skins/bg-orig.heic").Open()) s.Write(heic);
            }
            AppearanceArchive.Contents c1 = AppearanceArchive.Read(zip1);
            Assert.Equal(16, c1.Settings.FontSize);
            Assert.NotEmpty(c1.Settings.Extras.Text("background_image"));
            Assert.Equal("", c1.Settings.Extras.Text("background_source"));
            Assert.Single(c1.Images);

            // 2. 路径穿越文件名 ../evil.png 被拒绝
            string zip2 = Path.Combine(dir, "traversal.zip");
            using (var z = ZipFile.Open(zip2, ZipArchiveMode.Create))
            {
                using (var w = new StreamWriter(z.CreateEntry("appearance.json").Open()))
                {
                    w.Write("""
                        {"suzuThemeVersion":1,"fontSize":16,"frameMode":"whole",
                         "backgroundImage":"../evil.png","widgetImage":""}
                        """);
                }
            }
            Assert.Throws<AppearanceArchive.InvalidArchiveException>(() => AppearanceArchive.Read(zip2));
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void AdoptOtherStyle_preserves_other_when_decor_state_matches()
    {
        AppearanceSettings current = Parse("""
            {"decorations_enabled":true,"theme":"custom","color_panel_bg":"#111111",
             "other_style_saved":true,"other_theme":"dark","other_font_size":14}
            """);
        AppearanceSettings imported = Parse("""
            {"decorations_enabled":true,"theme":"custom","color_panel_bg":"#222222"}
            """);
        AppearanceSettings adopted = AppearanceFormat.AdoptOtherStyle(imported, current);
        Assert.Equal("#222222", adopted.Colors.PanelBackground);
        Assert.True(adopted.Extras.Flag("other_style_saved"));
        Assert.Equal("dark", adopted.Extras.Text("other_theme"));
        Assert.Equal(14, adopted.Extras.Number("other_font_size"));
    }

    [Fact]
    public void Export_failure_cleans_up_temp_file_so_retry_succeeds()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-c7-" + Guid.NewGuid().ToString("N"));
        try
        {
            string skins = Path.Combine(dir, "skins");
            Directory.CreateDirectory(skins);
            string outZip = Path.Combine(dir, "export.zip");

            // 引用不存在的图片使导出失败
            AppearanceSettings broken = Parse("""{"background_image":"missing.png"}""");
            Assert.Throws<AppearanceArchive.InvalidArchiveException>(
                () => AppearanceArchive.Export(broken, AppearanceColors.Light, skins, outZip));
            Assert.Empty(Directory.GetFiles(dir, "*.tmp"));

            // 之后同名导出应当成功
            AppearanceSettings ok = Parse("""{}""");
            AppearanceArchive.Export(ok, AppearanceColors.Light, skins, outZip);
            Assert.True(File.Exists(outZip));
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void Widget_flipped_defaults_false_and_round_trips_with_archive()
    {
        Assert.False(Parse("{}").Extras.Flag("widget_flipped"));
        AppearanceSettings flipped = Parse("""{"decorations_enabled":true,"widget_flipped":true}""");
        Assert.True(flipped.Extras.Flag("widget_flipped"));
        string json = AppearanceFormat.Serialize(flipped);
        Assert.Contains("\"widget_flipped\":true", json);
        Assert.Equal(flipped, Parse(json));

        string dir = Path.Combine(Path.GetTempPath(), "suzu-flip-" + Guid.NewGuid().ToString("N"));
        try
        {
            Directory.CreateDirectory(dir);
            string zip = Path.Combine(dir, "flipped.zip");
            AppearanceArchive.Export(flipped, AppearanceColors.Light, dir, zip);
            AppearanceArchive.Contents back = AppearanceArchive.Read(zip);
            Assert.True(back.Settings.Extras.Flag("widget_flipped"));

            // 旧包没有 widgetFlipped 键时按 false 处理
            string legacyZip = Path.Combine(dir, "legacy.zip");
            using (var z = ZipFile.Open(legacyZip, ZipArchiveMode.Create))
            {
                using var w = new StreamWriter(z.CreateEntry("appearance.json").Open());
                w.Write("""{"suzuThemeVersion":1,"fontSize":16,"frameMode":"whole","backgroundImage":"","widgetImage":""}""");
            }
            Assert.False(AppearanceArchive.Read(legacyZip).Settings.Extras.Flag("widget_flipped"));
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void Reads_the_bundled_sakura_nap_preset()
    {
        string preset = Path.Combine(AppContext.BaseDirectory, "Resources", "SakuraNap.zip");
        Assert.True(File.Exists(preset), $"找不到随仓预设包：{preset}");
        AppearanceArchive.Contents c = AppearanceArchive.Read(preset);
        Assert.True(c.Settings.Extras.Flag("decorations_enabled"));
        Assert.NotEmpty(c.Settings.Extras.Text("background_image"));
        Assert.NotEmpty(c.Settings.Extras.Text("widget_image"));
        Assert.Equal(30, c.Settings.Extras.Number("widget_size"));
        Assert.Equal(1, c.Settings.Extras.Number("widget_anchor"));
        Assert.False(c.Settings.Extras.Flag("widget_flipped"));
        Assert.True(c.Settings.Extras.Flag("background_scroll"));
        Assert.Equal(6, c.Settings.Extras.Number("background_scroll_speed"));
        Assert.Equal(4, c.Images.Count);
    }
}
