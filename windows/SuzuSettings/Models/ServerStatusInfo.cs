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
    string LogsDir)
{
    public string AiLabel => AiState switch
    {
        0 => "已关闭",
        1 => "未安装模型",
        2 => "加载模型中…",
        3 => "运行正常",
        4 => "已触发保护熔断（按纯 Rime 运行）",
        5 => "系统繁忙，暂缓推理",
        _ => $"状态 {AiState}",
    };

    public string DeployLabel => DeployState switch
    {
        0 => "空闲（已就绪）",
        1 => "正在部署…",
        2 => "上次部署失败（已回退上一版配置）",
        _ => "未知",
    };
}
