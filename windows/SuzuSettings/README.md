# SuzuSettings

WinUI 3 设置应用（x64 C# / `SuzuSettings.exe`），骨架阶段为空壳窗口，仅通过 `SuzuControl.dll`（P/Invoke）经管理通道与 `SuzuServer.exe` 通信。

## 构建

```powershell
dotnet build windows/SuzuSettings/SuzuSettings.csproj -c Release -p:Platform=x64
```

## 控制通道探针（供集成测试与 CI 使用）

将 `SuzuControl.dll` 置于同目录后执行：

```powershell
SuzuSettings.exe --probe-control \\.\pipe\<pipe_name>
```
