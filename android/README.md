# Android：改版 Trime 与 AI 服务

本目录包含改版 Trime、应用内推理服务和守护进程部署脚本，推理核心源码在 [core/](../core/README.md)。方案、农历数据和默认词库包随 APK 提供，词库可在应用内下载和切换。AI 推理在独立进程中运行，界面统一称为“AI 服务”。

构建时，`trime/rime-suzu.ref` 固定配置仓库 [rime-suzu](https://github.com/1zumiii/rime-suzu) 的提交，再叠加配置仓库的 `llm-android/trime/rime_ice.overlay.yaml`，方案里的 Lua 组件换成原生占位组件。输入引擎与 macOS、Windows 是同一份（`core/` 与 `input-core/src/mobile`），不带 librime。

目标设备：ASUS Zenfone 10（骁龙 8 Gen 2，16 GB，Android 15）。目标前端：[Trime（同文输入法）](https://github.com/osfans/trime)。

## 安装后设置

安装改版 APK 后，按引导启用并选择输入法。后续三个步骤均可跳过：下载 Suzu 模型、下载或导入语法模型、启动 AI 服务。之后可在“设置 → 模型与推理”和“设置 → 词库”中分别管理。

AI 推理默认在应用内的独立进程中运行，随输入法自动启动，手机重启后无需手动操作。未启动服务时仍可正常输入，只是不使用 AI 重排。

在“设置 → 模型与推理 → 推理方式”中可改用 Shizuku 守护进程。该方式在手机重启后须先启动 Shizuku，再通过工具栏的 AI 徽标启动 AI 服务。也可从电脑通过 adb 启动，技术说明见下文。

点按工具栏最左侧的“更多”按钮（三个点）打开菜单面板。网格里是键盘配色和方案开关，如键帽提示、简繁转换、字符宽度和中英标点。顶栏右侧从左到右是“重新加载配置”“外观与键盘”“功能状态”“词库”和“设置”入口。“重新加载配置”只读取本机配置，获取新版内置配置须更新 APK。部署期间键盘显示进度条并暂停操作。

“外观与键盘 → 跟随应用深浅色”适用于 Android 14 及以上，须将“键盘配色”设为“跟随系统”。应用提供可识别的输入框文字颜色时，键盘据此选择深浅色。取不到颜色时，键盘跟随系统。

联想输入默认开启，上屏后会在候选栏推荐后续词语，可在“设置 → 输入功能”中关闭。

## 候选生成

简拼和混合输入时，守护进程从词典中按上文筛选 Rime 未给出的词，补充到候选中。此功能默认开启（`W` 请求，见 `core/ipc/protocol.h`）：

- 启动参数 `--gen-beam N` 控制每层展开的首字数，`0` 为关闭；`suzudctl.sh` 用环境变量 `GEN_BEAM`，默认 10（手机实测 10 与 20 的准确率相同）。
- 词典文件位于 `--rime-dir` 下的 `cn_dicts/` 目录。核心读取 `8105.dict.yaml`、`base.dict.yaml` 和 `ext.dict.yaml`。若词库包安装脚本已放入本项目的补充词表 `extra.dict.yaml`，核心也会读取该文件。模型就绪后，后台线程加载词典索引，候选打分可同时进行。加载索引后，常驻内存约增加 19 MB。
- 不同方案可以用不同的词库：方案的补丁里设 `llm_rerank/lexicon_dir: <rime 目录下的子目录名>`，原生管线经 `set_lexicon` 把目录名发给守护进程，守护进程只重读词典索引，模型不重载。守护进程重启后客户端会重新下发。

## 方案、词库包与升级

- 方案只有一份，ID 和主词典名都是 `suzu`，由 `trime/gen_assets.py` 从 rime-suzu 的 `rime_ice` 基座生成。构建时记录来源提交，显示在状态页。工作区有未提交的改动时，版本名带 `-dirty`。
- 词库包保存在用户目录，每包独立存放。默认包随 APK 提供。在“设置 → 词库”中下载或切换时，应用校验 SHA-256，再重新读入词库。候选生成目录和方案显示名随词库包更新，方案 ID 仍为 `suzu`。
- 用户词存在用户目录的 `suzu/` 下。旧版本留下的 `suzu.userdb`、`melt_eng.userdb` 首次启动时自动导入，更早版本的 `rime_frost`、`rime_ice` 用户词典一并并入，旧配置按固定清单清理。旧的 `*.userdb` 只读，全部保留。迁移状态写在 `suzu_migration.txt`，结果显示在状态页。
- 引导页可下载 Suzu 打分模型和万象 LTS 语法模型。万象 LTS 约 400 MB，App 使用 GitHub 当前发布的 SHA-256 校验，也支持导入本地 `.gram` 文件。“模型与推理”页显示已安装文件的来源或文件名，并提供下载和删除入口。
- 附加词库叠加在词库包之上，启用状态保存在用户目录的 `suzu_addons/`。应用下载并校验后保留 2～8 字的条目，过滤同字重复。名录的 `weight` 为 `uniform` 时统一写入权重 10，为 `preserve` 时保留有效原权重。附加词库的权重一律按白霜的尺度写。其他词库包在名录里带 `weight_map`（白霜权重到本包权重的换算节点，由 `tools/dict_weight_map.py` 生成），启用或切换词库包时，应用按当前包换算附加词库的权重，基准尺度的原稿保存为 `suzu_addons/<id>.ref.yaml`。多字词重复时引擎取权重高的一条，所以附加词库只会抬高、不会压低词库包里已有的词。切换附加词库后，应用重新部署，守护进程检测到文件变化时重读词典。

词库包和附加词库共用仓库根目录的 `dicts.json`。词库页打开时刷新在线名录，网络失败时使用上次缓存，首次离线使用 APK 内置副本。下载地址限于 `1zumiii/suzu-ime` 和 `1zumiii/rime-suzu` 的 GitHub Release，以及现有萌娘百科词库的上游附件。附件跳转限于 GitHub 官方附件域或上述 Release 地址。更新名录可以新增下载项，已下载的附加词库保留在原位置。

测试名录改动时不必先推到 main：把名录放到 `Android/data/<包名>/files/dicts.override.json`，应用会用它代替在线名录，删掉后恢复。条目同样受上述地址限制与 SHA-256 校验。正式版只在 Android 11 及以上读取这个文件，debug 构建不限版本。

```bash
adb push dicts.json /sdcard/Android/data/izumiii.suzu.ime/files/dicts.override.json
```

语法模型也可以从电脑推送。打开应用完成初始化后，将本地 `wanxiang-lts-zh-hans.gram` 放入 `/sdcard/Android/data/izumiii.suzu.ime/files/rime/`。

用户目录中的同名配置文件优先于 APK 内置配置。调试时可临时推送文件，“功能状态”页会列出覆盖项；调试完成后须删除临时文件。

## 推理进程与改版 Trime

推理在独立进程中运行，输入法进程只保留轻量客户端：

```text
Trime（输入法进程）                              推理进程
  输入引擎与候选管线（与 macOS、Windows 同一份）    推理核心 core/（与 macOS、Windows 同一份）
    └ libsuzu_jni.so 内的客户端      ──socket──▶   默认：应用内服务进程 :suzu_ai
  工具栏 AI 徽标（状态与启停）                       可选：守护进程 suzud（由 Shizuku 或 adb 启动）
                                                 127.0.0.1:17920，令牌认证
```

联合推理（Syzygy）只能使用应用内服务。守护进程 `suzud` 由应用启动时只加载单模型。

- 客户端（`core/client/`）编入 `libsuzu_jni.so`。方案里的 Lua 组件由 `gen_assets.py` 换成 `suzu_native_*` 占位组件，方案的 Lua 脚本不打包，农历仍读 `shared/lua/lunar.db`。每次调用都有总时限（含重连）：第一阶段打分 65 ms，第二阶段 90 ms，预解码 50 ms。无法连接时立即返回，候选保持原顺序，客户端按 0.5 秒到 10 秒指数退避重连。
- 守护进程（`core/daemon/`）直接调用推理核心的调度层 Engine。每个连接一个线程，连接线程从不自己计算：打分交给工作线程并在时限内等待，其余请求立即应答。守护进程保证在时限内应答打分请求，超时就应答 `timeout`，结果进缓存，下一次按键直接用上。
- 认证：每次启动生成随机令牌，写入 Trime 的应用专属目录（其他应用不可读）。守护进程仅监听 127.0.0.1。Trime 需要 `INTERNET` 权限，改版 APK 已加入。
- 手动启停：点按工具栏的 `● AI` 徽标，切换方案开关 `ai_rerank`。关闭时守护进程立即卸载模型并拒绝推理，仅保留数 MB 的待命进程。开启时立即加载，不自动卸载。新装时默认开启，守护进程读不到 `ai_enabled.state` 时按开启处理。在“设置 → AI 与排序”中关闭 AI 重排后，工具栏不显示徽标，键盘弹出时也不自动启动 AI 服务。守护进程把最后一次手动选择记在用户目录的 `ai_enabled.state`，Trime 重启、重建会话、重新部署或守护进程重启后保持不变。原生管线在会话启动时读取守护进程状态来同步方案开关，不反向推送。启动后 3 秒内方案开关因会话重置产生的变化也不推送。长按徽标可查看详情。
- 状态面板：守护进程每 5 秒写一次 `ai_status.json`（手动切换后的 15 秒内，每 0.3 秒写一次），徽标读取该文件。绿色为在线，黄色为加载或重启中，灰色为已关闭或待机，红色为离线。详情包含内存、打分延迟、跳过和错误次数、累计重启次数以及上次退出原因。`skipped` 只统计真正的跳过，上文不足 2 个字的请求单列为 `no_context`；`engine` 对象记录排队、计算、等待的分布与跳过原因，`client` 对象记录客户端看到的超时与连接失败。
- 守护进程的启动：选用 Shizuku 方式且徽标为红色（离线）时，点按即可经 Shizuku 以 shell 身份启动守护进程，首次会弹出 Shizuku 的授权请求。启动前比对程序、模型和启动参数（记在 `/data/local/tmp/suzu_ai/args`），任何一项与安装包不同就先结束所有 `suzud` 进程，5 秒内不退出的强制结束，确认都退出后再启动新的。键盘弹出时若发现离线，每分钟最多自动尝试一次。手机重启后，须先启动 Shizuku。
- 孤儿保护：Trime 被卸载后，其数据目录随之消失，无法再通过它关闭守护进程。守护进程检测到该目录连续 10 分钟不存在（可用 `--orphan-sec` 调整）时自行退出，监督进程收到退出码 77 后同样结束，不再重启。退出前删除 App 复制到 `/data/local/tmp/suzu_ai` 的程序、模型、词表、参数记录和日志（约 60 MB），同目录里的其他文件不动。重新安装 Trime 后，点按红色徽标即可再次启动。
- 熄屏联动：Trime 在亮屏或熄屏时设置 Rime 选项 `screen_off`，由原生管线转交给守护进程。默认不设单独的熄屏时限，仅保留该接口。
- 推理方式在“设置 → 模型与推理 → 推理方式”中切换，默认为应用内推理。两种方式共用推理协议，切换无须重装。若旧守护进程仍在运行，需要 Shizuku 授权才能停止它。输入法核对工作进程的令牌、宿主类型和进程号后提示切换成功。输入法尚未启用时只保存选择。
- 应用内服务在独立进程 `:suzu_ai` 中运行。输入法通过 `BIND_AUTO_CREATE` 绑定服务，Android 在工作进程退出后重建服务。进入原生服务 10 秒后，连续 3 次探测失败或该进程连续 3 次未回复打分请求时，看门狗会结束该进程。缺少模型时可在模型页重新下载，再点按 AI 徽标重试。高优先级档使用 `BIND_IMPORTANT` 并请求 `THREAD_PRIORITY_DISPLAY`。状态文件中 `host=app` 表示应用内服务，启动和退出记录见 `Android/data/<包名>/files/suzu_ai/service_events.txt`。

## 文件与代码入口

| 路径 | 作用 |
| --- | --- |
| `core/daemon/`、`core/client/`、`core/ipc/` | 守护进程、客户端库与线路协议（源码在推理核心目录） |
| `daemon/suzudctl.sh` | 电脑端的 `deploy`、`start`、`stop`、`restart`、`status`、`log` |
| `tests/daemon/test_embedded.py` | 应用内推理服务所用嵌入入口的主机测试：端口被占时等待、令牌在监听成功后才写、`host` 字段、被杀后不自行重启 |
| `tests/daemon/test_daemon.py` | 端到端测试：认证、非法输入、时限、正确性、并发；加 `--chaos` 还会做 `kill -9`、`SIGSTOP` 与删除模型的恢复测试；`--host` 在电脑上跑 |
| `tools/bench_daemon.py` | 真实打分延迟基准（每次更换新候选） |
| `trime/` | 改版 Trime 的完整源码，2026-11-01 由上游 `ad5a14be` 硬分叉而来，不再跟随上游。原生部分只有 JNI 入口（`app/src/main/jni/suzu_jni/`），引擎源码在仓库的 `core/` 与 `input-core/`，不需要子模块 |
| `trime/app/src/main/java/com/osfans/trime/suzu/` | 本项目新增的代码：AI 徽标、Shizuku 启动、应用内推理服务（`ai/`）、光标上文、选错修正、模块状态页。上游文件中的其他改动可用 `git diff 9338bb3 -- android/trime` 查看 |
| `trime/app/src/main/java/com/osfans/trime/suzu/SuzuAppContext.kt` | 光标上文：没有未上屏编码时用 `getTextBeforeCursor` 读光标前最多 160 个字，经 JNI 写进客户端，由原生管线的上文接入层读取，读不到则退回上屏历史。密码框、数字框、电话框和无痕模式不读，文字只在内存里 |
| `trime/app/src/main/java/com/osfans/trime/suzu/SuzuFix.kt`、`FixChoicesUi.kt` | 选错修正建议（试验）：每次整段选词，原生管线把所选词和同页候选登记到客户端（`fix_note`），上屏时由 `SuzuFix` 领取。停顿 1.5 秒后补上右侧已打的文字，给句中最近的几个词与各自的候选打整句分（经单独的连接请求守护进程），某个候选高出门控时在工具栏提示“A → B”，点了才核对并替换。门控：选了 AI 改过的首位为 5，其他为 8。光标换词：光标点到文字上时，在候选栏列出可替换的同音候选，点了只替换对应的一段。词库分不清光标处是词还是单字，要改的文字也可能本身有错，所以不判断边界：原生管线查出从光标处开始和跨过光标的 1 到 4 字各段的同音词，`SuzuFix` 逐段打整句分，统一按“比原文高多少”排序。替换结果相同的只留范围小的，比原文低 8 分以上的不列（暂定值），至少列 3 个，最多 8 个。最近整段选过的词还会列出选词时的同页候选。领取、定位、打分、出现、采纳、忽略等事件只记数字，写入用户目录的 `fix_stats.tsv`。密码框和无痕模式不查 |
| `trime/app/src/main/java/com/osfans/trime/suzu/SuzuFeatures.kt`、`settings/SuzuFeatureFragment.kt` | “设置 → 输入功能”与“设置 → AI 与排序”：各功能的开关。开关写入共享核心的设置文件 `suzu_rank.yaml`，字段与桌面端相同，由原生管线直接读取。AI 重排以 `ai_status.json` 为准，条件不满足时开关为关且不可点。诊断记录的三个 `.enabled` 文件由“高级与诊断”页开关，切换后重新部署。密码框、数字框、电话框和无痕模式下不写诊断记录 |
| `trime/app/src/main/java/com/osfans/trime/suzu/SuzuPredict.kt` | 上屏后联想（实验性）：由“设置 → 输入功能”中的“联想”开关控制，上屏后在候选栏推荐后续词语 |
| `trime/app/src/main/java/com/osfans/trime/suzu/kbd/` | 虚拟键盘层（1.0.0 重写）。不依赖 Android 的部分：`InputSession.kt` 是输入会话，处理按键、组字、上屏和宿主配色请求。`KeyboardController.kt` 与 `KeyboardState.kt` 管理当前页、Shift 和面板状态。`KeyboardTheme.kt` 与 `ThemeSelector.kt` 是纯数据的主题和深浅色判断。`EngineGateway.kt` 是 Rime 引擎的接口。`KeyboardCore.kt` 把以上各部分组装起来。`android/` 是 Rime、输入框、取色和视图的 Android 实现，`android/view/panel/` 是符号、剪贴板、分词、菜单、编辑和展开候选面板 |
| `trime/app/src/main/java/com/osfans/trime/ime/keyboard/` | 按键与布局：`KeyModel.kt` 是按键数据、类型化的动作和纯函数的布局计算，`MainPages.kt` 是主键盘、数字页和数字小键盘的布局，`KeyPageView.kt` 摆放一页按键，`KeyCapView.kt` 只负责手势和绘制。数字页和小键盘用 `AsciiPolicy.Follow`：进出时不改中英文状态，中文模式下进入时先上屏未完成的输入，避免数字键选中候选 |
| `trime/app/src/main/java/com/osfans/trime/ime/symbol/` | 符号数据：`SymbolData.kt` 的符号取自 `symbols_v.yaml` 与旧主题数据并按分类去重，表情按 Unicode 标准顺序分组。面板本身是 `suzu/kbd/android/view/panel/SymbolPanel.kt`，把符号、表情和颜文字合成一个面板，每组记住上次的分类和最近用过的条目。条目原样上屏，不经 Rime 的标点映射，与中英文状态无关。`PanelBottomBar.kt` 是符号面板的底栏 |
| `trime/app/src/main/java/com/osfans/trime/data/theme/BuiltinTheme.kt` | 内置主题、工具栏和深浅两套配色。跟随应用时，`ServiceHostColorSource.kt` 读取输入框文字颜色，读不到时经 `HostAppearance.kt` 用 Shizuku 判断宿主深浅色，`ThemeSelector.kt` 据此选择配色。重新部署后键盘会重新取色 |
| `trime/gen_assets.py` | 构建时生成 `assets/shared` 和词库包，由 `build_apk.sh` 调用 |
| `trime/build_apk.sh` | 从源码到签名 APK 的完整流程；`trime/sign_apk.sh` 仅负责对齐和签名 |
| `docs/preview.png` | README 使用的 Android 预览图 |

覆盖安装改版 APK 后，键盘首次弹出时才会启动输入法服务。部署广播只有在服务运行时才会被接收，因此安装后须先打开任意输入框，再发部署广播。

**更换签名密钥须先卸载原有的 Trime。** 卸载会清空其数据目录，应事先备份用户词库。

## 模型

引导页和“设置 → 模型与推理”默认推荐使用联合推理（Syzygy）的“综合增强”组合；切到单模型推理时，按芯片指令集自动推荐默认项：支持 i8mm 的设备优先推荐高精度模型 [Suzu-UER12-PG100](https://huggingface.co/IzumiThe3rd/Suzu-UER12-PG100)，其余设备推荐轻量模型 [Suzu-UER6-PG200](https://huggingface.co/IzumiThe3rd/Suzu-UER6-PG200)。在“设置 → 模型与推理”点按组合或模型即可切换。下载时一并安装对应的权重和词表，并写入该模型的首位门控（PG100 与 PG200 都是 1.5）。切换模型时，此前已下载的模型会归档保存在用户目录的 `.suzu-models/` 下，再次切回时无需重新下载，可在“管理已下载的模型”中单独删除。AI 服务正在运行时会自动重启，载入新模型。手动更换时同时替换 Trime 用户目录中的 `suzu.gguf` 和 `suzu.vocab.txt`，再点 AI 徽标启动服务，守护进程发现模型与用户目录中的不同时会重启。

模型列表来自仓库根目录的 [models.json](../models.json)。App 打开模型页时拉取 main 分支上的这个文件并缓存，拉取失败时用缓存或安装包内置的列表。每个条目写明 Hugging Face 仓库、固定的 revision、文件名、权重与词表的 SHA-256 和大小，以及首位门控。仓库必须在 `IzumiThe3rd/` 名下，revision 必须是 40 位提交号，不合格的条目不显示。`min_app` 可选，高于 App 版本号（`versionCode`）的条目不显示。发布新模型时，把条目加到列表最前面。已有明显更好替代的旧模型从列表中撤下，`SuzuModels.kt` 的 `RETIRED` 只保留它的名字，用于徽标显示。

长按 AI 徽标可查看已加载的模型。列表中的权重显示版本名，其他权重显示 GGUF 模型名和 SHA-256 的前 8 位。

缺少模型或词表时，AI 服务不启动，启动提示会引导到“设置 → 模型与推理”重新下载，输入不受影响。

模型的输入格式、上文长度和打分方式见 [推理核心设计说明](../docs/design/core-design.md)。`tests/daemon/test_student.py` 可在手机上另起一个守护进程（端口 17921），核对几组同音词的排序并测量延迟。

## 构建与测试

### 从旧包名迁移

新版显示为 `suzu-ime`，包名是 `izumiii.suzu.ime`。v0.5.2 过渡版沿用旧包名 `com.osfans.trime`。两个版本可同时安装。

1. 在旧版中检查更新，覆盖安装 [v0.5.2 过渡版](https://github.com/1zumiii/suzu-ime/releases/tag/android-v0.5.2)。请保留过渡版及其数据。
2. 若使用 Shizuku，可直接下载新版。也可以在过渡版的“配置与迁移”中导出 Rime 数据 ZIP 和设置 JSON。
3. 在过渡版中检查更新，打开发布页下载并安装新版。收起旧版键盘，打开新版，选择“迁移旧版数据”。可向新版授予 Shizuku 权限，或选择导出的 ZIP。
4. 启用并选中新版键盘。确认词典、模型和设置可用后，再按需卸载过渡版。

迁移会复制 Rime 配置、用户词典、已下载的词库和模型，并保留新版已有的同名条目。同签名的新版会读取旧版设置，也可以手动导入 JSON。旧版仍安装时，可在新版的“配置与迁移”重新打开迁移入口。来自上游同文输入法的 Rime 数据同样可以迁移，应用设置须在新版重新配置。

没有 Shizuku 且旧版无法导出时，可用 ADB 备份旧版 Rime 目录，并将目录内的文件打包成 ZIP。

```bash
adb pull /sdcard/Android/data/com.osfans.trime/files/rime ./suzu-rime-backup
(cd ./suzu-rime-backup && zip -r ../suzu-rime-backup.zip .)
adb push ./suzu-rime-backup.zip /sdcard/Download/
```

首次打开新版时，选择“导入 ZIP 备份”，再选择下载目录中的 ZIP 文件。

### 备份应用设置

从设置首页进入“配置与迁移”。设置 JSON 包含键盘外观、按键反馈、剪贴板规则和 AI 功能开关等设置。导入时先校验备份，确认后覆盖对应设置。“导出 Rime 数据”另存包含词库、用户词典、候选映射和模型的 ZIP。

正常卸载并删除数据时，Android 会移除该包名下的应用数据和模型原件。保存在下载目录等共享位置的备份会保留。Shizuku 启动的 AI 服务若仍在运行，会在 Rime 目录消失约 10 分钟后退出并尝试清理副本。服务若已停止或设备在清理前重启，`/data/local/tmp/suzu_ai/` 可能留下模型副本或日志。卸载前可在 Shizuku 已授权时，从模型页删除 Suzu 模型以同时清理模型副本。

### 编译安装包

整套产物（改版 APK、守护进程、推理服务）由 `trime/build_apk.sh` 一次完成。前提：JDK 17、Android NDK r28c（`28.2.13676358`，默认取 Android SDK 的 `ndk/` 目录）、CMake 3.31.6，以及 llama.cpp 源码（布局见 [core/README.md](../core/README.md)）。CMake 和 llama.cpp 源码默认放在 `~/Dev/ime-deps`，可用环境变量 `IME_DEPS` 指定。工作目录默认是仓库旁边的 `rime-android-port/`，可用 `WORK` 指定。推理部分默认按通用指令集 `armv8.2-a+dotprod+fp16` 编译。只装支持 i8mm 的手机时，可用环境变量 `ARM_ARCH` 指定更高的指令集，如骁龙 8 Gen 2 用 `ARM_ARCH=armv8.6-a+dotprod+fp16+i8mm`。没有 i8mm 的芯片运行这种包会直接崩溃。

单独编译守护进程的命令见 [core/README.md](../core/README.md) 的 Android 一节。交叉编译 `core/` 时只构建 `suzud` 与 `suzu_ai_service`。客户端随 Gradle 的 CMake 编进 `libsuzu_jni.so`，不需要预先解出 `libsuzu_jni.so`。

没有 NDK 时，守护进程与客户端可以在 Linux 上做主机构建并测试（`tests/run_all.sh`、`tests/daemon/test_daemon.py --host`），协议与行为与手机上相同。

`elfsyms.py` 用于在没有 `nm` 时读取 ELF 动态符号表。

推理线程数按大核数自动选择，并为界面保留一个大核。手动指定时，线程数不得超过绑定的核数，否则推理会无响应。

三端的延迟与内存见 [技术报告](../docs/technical-report.md)。
