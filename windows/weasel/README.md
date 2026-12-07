# Windows（小狼毫）

以下构建、测试与部署流程已在 Windows 11（MSVC 14.44）上验证。推理核心现改用 clang-cl 编译（MSVC 工具集不变），`build_core.bat` 找不到 clang-cl 时报错退出。

## 构建、测试与部署

- 构建：运行 `windows\weasel\build_core.bat <llama.cpp b11632 目录> <Lua 源码目录>`，生成 `core\build\rime_llm.dll`（约 4.5 MB）、`suzu_bench.exe` 和 `lua54.exe`。Lua 5.4.7 源码可用（依赖说明中写的是 5.4.6）。构建时须提供 Lua 源码目录。若目录中缺少 `lua.c`，可将 `tests\windows\lua.c` 复制到该目录，用于构建测试解释器。
- 测试：设置环境变量 `LUA_INIT=@<仓库路径>/tests/windows/prelude.lua`，在构建目录中将 `rime_llm.dll` 复制为 `rime_llm.so`（测试脚本按 `?.so` 查找），再在 Git Bash 中运行 `bash tests/run_all.sh core/build <suzu.gguf> <suzu.vocab.txt>`。`prelude.lua` 会将测试中的 POSIX 命令路由到 Git Bash，并用测试解释器自带的 `os.rss_mb()`、`os.nthreads()` 替代 `/proc` 与 `footprint` 探测。
- 部署：运行 `windows\weasel\deploy_core.ps1 -Dll <rime_llm.dll>`，无需安装程序、无弹窗。脚本会备份旧 DLL，通过 `/q` 退出 `WeaselServer`，复制新文件，再通过交互式计划任务重启服务，失败时自动回滚。回滚命令：`windows\weasel\deploy_core.ps1 -Rollback [-BackupDir <目录>]`。

## 切换到共用的 `ai_rerank_*` Lua（与 macOS、Android 相同）

`windows/weasel/deploy_airerank.ps1` 将小狼毫从原项目附带补丁的 `llm_processor`/`llm_filter` 切换到共用的 `ai_rerank_*`。脚本无需交互式引导，切换前备份，并支持单条命令回滚：

- 切换：`powershell -NoProfile -ExecutionPolicy Bypass -File windows\weasel\deploy_airerank.ps1 [-Ranker legacy|unified]`。已切换过的机器改挂共用的光标上文接入层时加 `-SwitchGlue`，仅修改排序模式加 `-SetRanker`，回滚加 `-Rollback [-BackupDir <目录>]`。
- 与 macOS、Android 共用的 `rime/lua/ai_rerank_app_ctx.lua` 把 UIA/COM 光标前文接到 `_G.ai_rerank_context_get`（读不到时退回上屏历史），并处理点击、切换前台应用、编辑键、上屏后重读快照，以及按实际上文预解码。测试脚本见 `tests/windows/win_ctx_test.lua`。
- 无人值守重新部署：先删除 `build\rime_ice.schema.yaml` 与 `build\default.yaml`，保持服务端运行，再执行 `WeaselDeployer.exe /deploy`。编译结果出现后关闭弹出的窗口，无需点击其中的控件。若不删除 build 文件，Rime 会判定配置未变化而跳过编译。服务端未运行时，部署器也不会执行编译。
