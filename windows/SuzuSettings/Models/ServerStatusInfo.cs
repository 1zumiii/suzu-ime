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
    // 输入法当前生效的双拼方案（suzu_shuangpin/scheme，0 是全拼），由服务端读 librime 正在用的配置；
    // 部署中、没部署过或服务端不提供时为 -1
    int ActiveShuangpin = -1)
{
    public string AiLabel => AiState switch
    {
        0 => "已关闭",
        1 => "未安装模型",
        2 => "加载模型中…",
        3 => "正常",
        4 => "已触发保护熔断（按纯 Rime 运行）",
        5 => "系统繁忙，暂缓推理",
        _ => $"状态 {AiState}",
    };

    public string DeployLabel => DeployState switch
    {
        0 => "已就绪",
        1 => "正在部署…",
        2 => "上次部署失败（已回退上一版配置）",
        _ => "未知",
    };
}
