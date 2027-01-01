namespace SuzuSettings.Models;

public sealed record ServerStatusInfo(
    string InstanceId,
    string Role,
    bool CoreReady,
    int DeployState,
    int AiState,
    string SharedDir,
    string UserDir,
    string ModelsDir,
    string LogsDir,
    // 输入法当前生效的双拼方案（suzu_shuangpin/scheme，0 是全拼），由服务端读核心正在用的配置；
    // 核心还没就绪或服务端不提供时为 -1
    int ActiveShuangpin = -1,
    // 当前生效的形码方案，空为没有；不知道时为 null
    string? ActiveCodeScheme = null)
{
    public string AiLabel => AiState switch
    {
        0 => "已关闭",
        1 => "未安装模型",
        2 => "加载模型中…",
        3 => "正常",
        4 => "AI 出错，已暂停",
        5 => "系统繁忙，暂停中",
        _ => $"状态 {AiState}",
    };

    public string DeployLabel => DeployState switch
    {
        0 => "正常",
        1 => "正在加载…",
        2 => "有误，没有换上",
        _ => "未知",
    };
}
