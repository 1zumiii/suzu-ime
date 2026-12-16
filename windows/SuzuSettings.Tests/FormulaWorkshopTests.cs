using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class FormulaWorkshopTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "suzu-workshop-" + Guid.NewGuid().ToString("N"));

    public void Dispose()
    {
        if (Directory.Exists(_dir)) Directory.Delete(_dir, true);
    }

    private static readonly PinyinLookup Pinyin = PinyinLookup.FromText(
        "哈\tha\t100\n开\tkai\t100\n心\txin\t100\n行\txing\t900\n行\thang\t100\n银\tyin\t50\n又\tyou\t10\n绿\tlv\t10\n绿\tlu\t1\n",
        "银行\tyin hang\t20\n");

    // 与 Mac WorkshopCodec.serialize 逐字比对（同一组规则在 Mac 上生成的文件）
    private const string MacYaml =
        "version: 1\n" +
        "sets:\n" +
        "  set_2: [[\"开心\", \"kai xin\"], [\"哈哈\", \"ha ha\"]]\n" +
        "rules:\n" +
        "  - id: rule-1\n" +
        "    inverse: AA又BB\n" +
        "    context: source\n" +
        "  - id: rule-2\n" +
        "    name: \"快乐\"\n" +
        "    source: set_2\n" +
        "    form: \"{1}里{1}{2}\"\n" +
        "    spelling: \"{1} li {1} {2}\"\n" +
        "    context: source\n" +
        "  - id: rule-3\n" +
        "    enabled: false\n" +
        "    form: \"谷谷歌歌\"\n" +
        "    spelling: \"gu gu ge ge\"\n" +
        "  - id: rule-4\n" +
        "    inverse: custom\n" +
        "    form: \"{2}{1}\"\n" +
        "    spelling: \"{2} {1}\"\n";

    private static List<WorkshopRule> SampleRules() => new()
    {
        WorkshopRule.CreateNew(FormulaRuleMode.Inverse, 0),
        new WorkshopRule
        {
            RuleId = "rule-2", Name = " 快乐 ", Mode = FormulaRuleMode.WordSet, Tokens = WorkshopRule.ALiAB(),
            SetName = "set_2", SetEntries = { new("开心", "kai xin"), new("哈哈", "ha ha"), new("", "") },
        },
        new WorkshopRule
        {
            RuleId = "rule-3", Enabled = false, Mode = FormulaRuleMode.Alias,
            AliasSurface = "谷谷歌歌", AliasSpelling = " gu gu ge ge ", RestoreContext = false,
        },
        new WorkshopRule
        {
            RuleId = "rule-4", Mode = FormulaRuleMode.Inverse, RestoreContext = false,
            Tokens = { FormulaToken.B(), FormulaToken.A() },
        },
    };

    [Fact]
    public void Serialize_matches_mac_output()
    {
        Assert.Equal(MacYaml, WorkshopCodec.Serialize(SampleRules()));
        Assert.Equal("", WorkshopCodec.Serialize(new List<WorkshopRule>()));
    }

    [Fact]
    public void Parse_round_trips()
    {
        List<WorkshopRule> rules = WorkshopCodec.Parse(MacYaml);
        Assert.Equal(4, rules.Count);
        Assert.Equal("AA又BB", rules[0].FormulaDisplay);
        Assert.True(rules[0].RestoreContext);
        Assert.Equal(FormulaRuleMode.WordSet, rules[1].Mode);
        Assert.Equal("快乐", rules[1].DisplayTitle);
        Assert.Equal("A里AB", rules[1].FormulaDisplay);
        Assert.Equal(new[] { new FormulaWordEntry("开心", "kai xin"), new FormulaWordEntry("哈哈", "ha ha") }, rules[1].SetEntries);
        Assert.Equal("li", rules[1].Tokens[1].Pinyin);
        Assert.False(rules[2].Enabled);
        Assert.Equal(FormulaRuleMode.Alias, rules[2].Mode);
        Assert.Equal("BA", rules[3].FormulaDisplay);
        Assert.Equal(MacYaml, WorkshopCodec.Serialize(rules));
    }

    [Fact]
    public void Parse_accepts_block_sets_comments_and_crlf()
    {
        const string yaml = "version: 1\r\n# 注释\r\nsets:\r\n  words:\r\n    - [\"开心\", \"kai xin\"]   # 行尾注释\r\n" +
                            "rules:\r\n  - id: a\r\n    source: words\r\n    form: \"{1}{1}{2}{2}\"\r\n    spelling: \"{1} {1} {2} {2}\"\r\n";
        WorkshopRule r = Assert.Single(WorkshopCodec.Parse(yaml));
        Assert.Equal(FormulaRuleMode.WordSet, r.Mode);
        Assert.Equal("开心等 1 词", r.DisplayTitle);
        Assert.False(r.RestoreContext);
    }

    [Fact]
    public void Preview_follows_mac_rules()
    {
        WorkshopRule inv = WorkshopRule.CreateNew(FormulaRuleMode.Inverse, 0);
        Assert.Equal(new FormulaPreview("AB", "AA又BB", "AB", null), inv.Preview(""));
        Assert.Equal(new FormulaPreview("开心", "开开又心心", "开心", null), inv.Preview(" 开心 "));
        Assert.NotNull(inv.Preview("开心果").Hint);
        Assert.Equal("AI 将按“开心”理解后续输入。", inv.SemanticCaption(inv.Preview("开心")));
        Assert.Equal("AI 将按原词理解后续输入。", inv.SemanticCaption(inv.Preview("")));
        inv.RestoreContext = false;
        Assert.Null(inv.Preview("开心").Semantic);
        Assert.Equal("AI 将直接按衍生词理解后续输入。", inv.SemanticCaption(inv.Preview("开心")));

        var set = new WorkshopRule { Mode = FormulaRuleMode.WordSet, Tokens = WorkshopRule.AABB(), SetEntries = { new("哈哈", "ha ha") } };
        Assert.Equal("哈哈哈哈", set.Preview("").Surface);
        Assert.Equal("当前公式含 B，请输入 2 个字的词试看", set.Preview("哈").Hint);
        Assert.Equal("词集条目仅支持 1 至 2 个字", set.Preview("哈哈哈").Hint);

        // 扩展区汉字按一个字计
        Assert.Equal("𠀀𠀀又𠀁𠀁", WorkshopRule.CreateNew(FormulaRuleMode.Inverse, 0).Preview("𠀀𠀁").Surface);

        var alias = new WorkshopRule { Mode = FormulaRuleMode.Alias, AliasSurface = "谷谷歌歌", AliasSpelling = " gu  gu ge ge" };
        Assert.Equal(new FormulaPreview("gu gu ge ge", "谷谷歌歌", null, null), alias.Preview(""));
    }

    [Fact]
    public void Word_set_text_parses_and_formats_like_mac()
    {
        List<FormulaWordEntry> entries = WordSetText.Parse("开心，哈哈 银行\n行 hang\r\n\n", Pinyin.Auto);
        Assert.Equal(new[]
        {
            new FormulaWordEntry("开心", "kai xin"),
            new FormulaWordEntry("哈哈", "ha ha"),
            new FormulaWordEntry("银行", "yin hang"),
            new FormulaWordEntry("行", "hang"),
        }, entries);
        Assert.Equal("开心\n哈哈\n银行\n行 hang", WordSetText.Format(entries, Pinyin.Auto));
    }

    [Fact]
    public void Pinyin_lookup_prefers_words_then_heaviest_reading()
    {
        Assert.Equal("yin hang", Pinyin.Auto("银行"));
        Assert.Equal("xing", Pinyin.Auto("行"));
        Assert.Equal("lv", Pinyin.Auto("绿"));
        Assert.Equal("ha ha you kai xin", Pinyin.Auto("哈哈又开心"));
        Assert.Equal("ha", Pinyin.Auto("哈！"));
        Assert.Equal("", Pinyin.Auto("龘"));   // 查不到的字交给用户手填
        Assert.Equal("", PinyinLookup.Empty.Auto("哈"));
    }

    [Fact]
    public void Pinyin_lookup_reads_rime_dict_files()
    {
        string share = Path.Combine(_dir, "share");
        Directory.CreateDirectory(Path.Combine(share, "cn_dicts"));
        File.WriteAllText(Path.Combine(share, "cn_dicts", "8105.dict.yaml"),
            "# Rime dictionary\n---\nname: 8105\nversion: \"1\"\n...\n啊\ta\t100\n行\txing\t9\n行\thang\t1\n");
        File.WriteAllText(Path.Combine(share, "cn_dicts", "base.dict.yaml"),
            "---\nname: base\n...\n# 注释\n银行\tyin hang\t5\n");
        PinyinLookup lookup = PinyinLookup.LoadFrom(new[] { Path.Combine(_dir, "missing"), share });
        Assert.Equal("a yin hang", lookup.Auto("啊银行"));
        Assert.Same(PinyinLookup.Empty, PinyinLookup.LoadFrom(new[] { Path.Combine(_dir, "missing") }));
    }

    private static FormulaValidationResult Ok() =>
        new(true, new(), new(), new(), 0, 0);

    private static FormulaValidationResult Fail(string message) =>
        new(false, new() { new FormulaDiagnostic(3, "x", message) }, new(), new(), 0, 0);

    [Fact]
    public async Task View_model_persists_validated_rules()
    {
        var seen = new List<string>();
        var vm = new FormulaWorkshopViewModel(new RecordingFeedback(), new CountingBusy(), null, () => _dir,
            yaml => { seen.Add(yaml); return Task.FromResult(Ok()); }, () => Array.Empty<string>());
        await vm.ActivateAsync(CancellationToken.None);
        Assert.True(vm.IsEmpty);
        Assert.False(vm.CanTry);

        await vm.ApplyAsync(WorkshopRule.CreateNew(FormulaRuleMode.Inverse, 0), isNew: true);
        Assert.Equal("已启用 1 / 1 条规则", vm.CountText);
        Assert.True(vm.CanTry);
        string path = FormulaWorkshopStore.PathIn(_dir);
        Assert.Contains("inverse: AA又BB", File.ReadAllText(path));

        // 关掉开关即写盘
        vm.Cards[0].Enabled = false;
        await Task.Yield();
        Assert.Equal("已启用 0 / 1 条规则", vm.CountText);
        Assert.False(vm.CanTry);
        Assert.Contains("enabled: false", File.ReadAllText(path));

        // 编辑：按 Id 替换
        WorkshopRule edited = vm.Cards[0].Rule.Clone();
        edited.Name = "叠词";
        await vm.ApplyAsync(edited, isNew: false);
        Assert.Single(vm.Cards);
        Assert.Equal("叠词", vm.Cards[0].Title);

        // 删除最后一条：文件删除，与 Mac 一致
        await vm.DeleteAsync(vm.Cards[0].Rule);
        Assert.False(File.Exists(path));
        Assert.True(vm.IsEmpty);
    }

    [Fact]
    public async Task View_model_keeps_file_when_core_rejects()
    {
        bool reject = false;
        var vm = new FormulaWorkshopViewModel(new RecordingFeedback(), new CountingBusy(), null, () => _dir,
            _ => Task.FromResult(reject ? Fail("读音与已有规则重码") : Ok()), () => Array.Empty<string>());
        await vm.ActivateAsync(CancellationToken.None);
        await vm.ApplyAsync(WorkshopRule.CreateNew(FormulaRuleMode.Inverse, 0), isNew: true);
        string before = File.ReadAllText(FormulaWorkshopStore.PathIn(_dir));

        reject = true;
        await vm.ApplyAsync(WorkshopRule.CreateNew(FormulaRuleMode.Alias, 1), isNew: true);
        Assert.Equal("第 3 行：读音与已有规则重码", vm.ErrorText);
        Assert.Single(vm.Cards);   // 恢复为文件里的规则
        Assert.Equal(before, File.ReadAllText(FormulaWorkshopStore.PathIn(_dir)));

        // 导入同样走核心校验
        string import = Path.Combine(_dir, "in.yaml");
        File.WriteAllText(import, MacYaml);
        await vm.ImportAsync(import);
        Assert.StartsWith("导入失败：", vm.ErrorText);
        Assert.Equal(before, File.ReadAllText(FormulaWorkshopStore.PathIn(_dir)));

        reject = false;
        await vm.ImportAsync(import);
        Assert.Equal("", vm.ErrorText);
        Assert.Equal(4, vm.Cards.Count);

        string export = Path.Combine(_dir, "out.yaml");
        await vm.ExportAsync(export);
        Assert.Equal(MacYaml, File.ReadAllText(export));
    }

    [Fact]
    public void Card_shows_formula_mapping_without_examples()
    {
        var vm = new FormulaWorkshopViewModel(new RecordingFeedback(), new CountingBusy(), null, () => _dir,
            _ => Task.FromResult(Ok()), () => Array.Empty<string>());

        var inverse = new WorkshopRuleCardViewModel(vm, WorkshopRule.CreateNew(FormulaRuleMode.Inverse, 0));
        Assert.Equal("AB", inverse.MappingSource);
        Assert.Equal("AA又BB", inverse.MappingTarget);

        // 词集即使有词条，卡片也只显示公式，不拿词条举例
        WorkshopRule set = WorkshopRule.CreateNew(FormulaRuleMode.WordSet, 0);
        set.SetEntries.Add(new FormulaWordEntry("开心", "kai xin"));
        var setCard = new WorkshopRuleCardViewModel(vm, set);
        Assert.Equal("AB", setCard.MappingSource);
        Assert.Equal("AA又BB", setCard.MappingTarget);
    }

    [Fact]
    public void Settings_theme_round_trips_and_toggles()
    {
        var state = new SettingsThemeState(_dir);
        Assert.Null(state.Load());   // 没选过：跟随系统
        state.Save(SettingsThemeState.Toggle(effectiveDark: true));
        Assert.Equal(SettingsThemeState.Light, state.Load());
        state.Save(SettingsThemeState.Toggle(effectiveDark: false));
        Assert.Equal(SettingsThemeState.Dark, new SettingsThemeState(_dir).Load());
        File.WriteAllText(Path.Combine(_dir, "settings_theme.txt"), "purple");
        Assert.Null(state.Load());
    }
}
