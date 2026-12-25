# SuzuSettings

WinUI 3 设置应用（x64 C# / `SuzuSettings.exe`），提供输入设置、外观编辑、主题画廊、模型与词库管理、设备同步和诊断。通过 `SuzuControl.dll`（P/Invoke）经管理通道与 `SuzuServer.exe` 通信。

## 构建

```powershell
dotnet build windows/SuzuSettings/SuzuSettings.csproj -c Release -p:Platform=x64
```

## 控制通道探针（供集成测试与 CI 使用）

将 `SuzuControl.dll` 置于同目录后执行：

```powershell
SuzuSettings.exe --probe-control \\.\pipe\<pipe_name>
```

## 主题工具与 MCP

`SuzuSettings.exe theme <命令>` 在用户目录的 `theme-drafts` 里制作候选框主题，`theme help` 列出全部命令，`--data <目录>` 换用其他用户目录。实现在 `Services/ThemeKit/`，命令、参数和说明与 Mac 相同。

AI 应用连接安装目录里的 `SuzuMcp.exe`（见 `windows/SuzuMcp`），由它启动 `SuzuSettings.exe theme mcp` 并逐行转发。覆盖安装会结束设置程序，连接由 `SuzuMcp.exe` 保持，下一个请求到来时启动新版。

总开关默认关闭，存在用户目录的 `theme_mcp.json`，只影响 MCP，不影响命令行。

## 代码结构（轻量 MVVM）

- `Models/`：纯数据记录（服务状态、外观、字段元数据、模型名录、迁移结果等）与 `FeedbackSeverity`。
- `Services/`：`ISettingsService`（控制通道封装，`SettingsService` 为实现）；`IFeedbackService`、`IBusyService`、`IStatusSource`、`IPickerService`、`IFolderLauncher` 为壳层提供给视图模型的小接口。
- `ViewModels/`：`ShellViewModel`（忙碌、反馈条、服务状态、导航）及各页面视图模型，不引用任何 WinUI 类型。
- `Pages/`、`Views/`：XAML 页面用 `x:Bind` 绑定到视图模型；`Views/` 放 x:Bind 函数与模板选择器。
- 组合根在 `App.xaml.cs`，没有 DI 容器。
- 单元测试在 `windows/SuzuSettings.Tests`（`dotnet test -p:SuzuControlDll=<构建目录>\SuzuControl\SuzuControl.dll`），直接链接上述无界面源文件，使用假的 `ISettingsService`。
