using System.Runtime.CompilerServices;
using SuzuSettings.Models;

namespace SuzuSettings.Tests;

/// <summary>测试故意制造的失败写到临时目录，不混进本机正在使用的 Suzu 日志。</summary>
internal static class TestLogs
{
    [ModuleInitializer]
    internal static void Redirect() => DiagnosticsLog.LogDirectory = Path.Combine(Path.GetTempPath(), "suzu-settings-tests", "logs");
}
