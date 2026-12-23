# SuzuTIP

TSF 进程内组件，由每个使用输入法的软件加载，按 x64 和 x86 分别构建。分为两个 DLL：

| 文件 | 职责 | 何时替换 |
|---|---|---|
| `SuzuTIP.dll`（外壳） | COM 注册、登记并转发按键回调、选用和切换内核 | 编号变大时，软件须重启 |
| `SuzuTipCore-<哈希>.dll`（内核） | 按键判断、写入文字、组字、候选框窗口、与服务通信 | 每次更新，软件可以不重启 |

## 边界与依赖

- 只链接 Windows 系统库。内核另外链接 `suzu_win_pipe` 与 `suzu_win_protocol`。
- 禁止导入 `rime_llm.dll`、`suzu_input_core`、Rime、Lua 或 WinUI。
- 外壳与内核之间的接口在 `src/core_api.h`。只在结构末尾加字段，不改已有字段的含义。

## 选用和切换内核

外壳读取同目录的 `current.txt`：

```text
current=SuzuTipCore-a1b2c3d4e5f6.dll
previous=SuzuTipCore-9f8e7d6c5b4a.dll
hot_switch=1
```

- 软件启动时用 `current`，加载不了时用 `previous`。
- `hot_switch=1` 时，已打开的软件也换上新内核。检查时机是重新获得焦点，以及打字时每隔 5 秒以上一次。
- 组字、候选框、光标换词和编辑会话都结束，并且没有按着修饰键时才切换（`ShellService::TrySwitch`、`TextService::CanSwitch`）。
- 新内核加载或激活失败时继续用旧内核，本进程不再尝试那一版。
- 旧内核不卸载，系统或定时器可能还引用着它的代码。

内核有缺陷时，把 `current` 改成上一版的文件名即可回退。

## 修改外壳

改了外壳的源码，须把 `src/shell_version.h` 里的编号加 1，再记下源码哈希：

```powershell
cmake -DDIR=windows/SuzuTIP -DUPDATE=ON -P windows/SuzuTIP/check_shell_version.cmake
```

测试 `suzu_win_tip_shell_version` 会检查是否漏改。

## 测试

- `suzu_win_tip_unit_tests`、`suzu_win_tip_replace_tests`：按键判断、通信和文字替换。
- `tests/integration/run_core_switch_test.ps1`：在真实 TSF 里来回切换内核，覆盖写入排队、换不上的内核、多线程和切换途中停用。要求本机装着 Suzu，没装时跳过。
