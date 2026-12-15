using System.Text.Json;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public sealed class DeletedWordsTests
{
    private static DictsViewModel CreateVm(FakeDictService svc) =>
        new(svc, new RecordingFeedback(), new CountingBusy());

    [Fact]
    public async Task LoadDeletedWords_DistinguishesEmptyAndNoMatch()
    {
        var svc = new FakeDictService();
        var vm = CreateVm(svc);

        // 空态
        Assert.True(await vm.LoadDeletedWordsAsync("", append: false));
        Assert.Empty(vm.DeletedWords);
        Assert.Equal(0, vm.DeletedAllTotal);
        Assert.Equal(0, vm.DeletedTotal);
        Assert.Equal("", vm.DeletedError);

        // 有删除记录但搜索无匹配
        svc.OnListDeletedWords = (q, _, _) => new DictReply(
            true,
            "{\"entries\":[],\"total\":0,\"all_total\":3,\"offset\":0,\"limit\":100,\"readonly\":false,\"any_readonly\":false,\"dicts\":[]}",
            null, 0);
        Assert.True(await vm.LoadDeletedWordsAsync("不存在", append: false));
        Assert.Empty(vm.DeletedWords);
        Assert.Equal(3, vm.DeletedAllTotal);
        Assert.Equal(0, vm.DeletedTotal);
        Assert.Equal("不存在", vm.DeletedQuery);
    }

    [Fact]
    public async Task RestoreDeletedWord_PreservesCurrentQueryAndRefreshes()
    {
        var svc = new FakeDictService();
        int call = 0;
        svc.OnListDeletedWords = (q, _, _) =>
        {
            call++;
            if (call == 1)
            {
                return new DictReply(true,
                    "{\"entries\":[{\"dict\":\"suzu\",\"code\":\"xing he\",\"raw_code\":\"xing he \",\"text\":\"星河\",\"readonly\":false},{\"dict\":\"suzu\",\"code\":\"xing kong\",\"raw_code\":\"xing kong \",\"text\":\"星空\",\"readonly\":false}],\"total\":2,\"all_total\":5,\"offset\":0,\"limit\":100,\"readonly\":false,\"any_readonly\":false,\"dicts\":[]}",
                    null, 0);
            }
            return new DictReply(true,
                "{\"entries\":[{\"dict\":\"suzu\",\"code\":\"xing kong\",\"raw_code\":\"xing kong \",\"text\":\"星空\",\"readonly\":false}],\"total\":1,\"all_total\":4,\"offset\":0,\"limit\":100,\"readonly\":false,\"any_readonly\":false,\"dicts\":[]}",
                null, 0);
        };

        var vm = CreateVm(svc);
        Assert.True(await vm.LoadDeletedWordsAsync("xing", append: false));
        Assert.Equal(2, vm.DeletedWords.Count);

        DeletedWordEntry target = vm.DeletedWords[0];
        Assert.True(await vm.RestoreDeletedWordAsync(target));

        // 精确传递 raw_code
        Assert.Single(svc.RestoredWords);
        Assert.Equal(("suzu", "xing he ", "星河"), svc.RestoredWords[0]);

        // 恢复后保留原查询 "xing" 重新拉取
        Assert.Equal(2, svc.DeletedQueries.Count);
        Assert.Equal("xing", svc.DeletedQueries[1].Query);
        Assert.Single(vm.DeletedWords);
        Assert.Equal("星空", vm.DeletedWords[0].Text);
        Assert.Contains("已恢复“星河”", vm.DeletedStatus);
        Assert.Equal("", vm.DeletedError);
    }

    [Fact]
    public async Task RestoreDeletedWord_HandlesReadonlyAndFailure()
    {
        var svc = new FakeDictService
        {
            OnRestoreDeletedWord = (_, _, _) => new DictReply(
                false,
                "{\"restored\":false,\"readonly\":true,\"error\":\"用户词库为只读，无法恢复\"}",
                "用户词库为只读，无法恢复", 5),
        };
        var vm = CreateVm(svc);
        var entry = new DeletedWordEntry { Dict = "suzu", Code = "lan jing", RawCode = "lan jing ", Text = "蓝鲸" };

        Assert.False(await vm.RestoreDeletedWordAsync(entry));
        Assert.True(vm.DeletedAnyReadonly);
        Assert.Equal("用户词库为只读，无法恢复", vm.DeletedError);
        Assert.Equal("", vm.DeletedStatus);
    }

    [Fact]
    public async Task RestoreDeletedWord_IdempotentAlreadyRestoredMessage()
    {
        var svc = new FakeDictService
        {
            OnRestoreDeletedWord = (d, c, t) => new DictReply(
                true,
                JsonSerializer.Serialize(new { restored = true, already_restored = true, dict = d, code = c.Trim(), text = t }),
                null, 0),
        };
        var vm = CreateVm(svc);
        var entry = new DeletedWordEntry { Dict = "suzu", Code = "xing he", RawCode = "xing he ", Text = "星河" };

        Assert.True(await vm.RestoreDeletedWordAsync(entry));
        Assert.Contains("已处于恢复状态", vm.DeletedStatus);
    }
}
