# 场景主题

每个 `.json` 文件是一份主题。渲染器只处理形状、模型、材质和光源，代码中不得出现主题名。新增主题只需新增数据。

- **面板和选中框**：尺寸随文字变化，由布局器给出矩形，主题指定材质和形状。
- **装饰**：在外部工具中建模，导出为 `.glb`，放在主题文件旁边。

长度单位为 dp，角度单位为度，颜色格式为 `#RRGGBB`。未知键、越界数值和缺失的引用都会报错，并指明位置。

| 键 | 内容 |
|---|---|
| `template` | 主题要求的排版模板：`classic`、`pill`、`card_grid` 或 `minimal_inline`。省略时使用用户的设置 |
| `colors` | `theme`（默认）使用文件里的颜色；`user` 跟随用户的配色和深浅色。跟随时，`base` 只用于表示材质内部的明暗关系，`text` 可省略 |
| `materials.<名称>` | `base`（必填）、`opacity`、`roughness`（0 光滑，1 漫射）、`thickness`（0–40）、`grain`（磨砂或纸纹）、`metal`（0–1，上亮下暗的反光和横向拉丝）、`emission`（`color`、`intensity`）、`gradient`（另一端的 `base`、`emission` 和方向 `angle`）、`dots`（点阵的 `spacing`、`radius`、`strength`） |
| `slots.panel`、`slots.header`、`slots.item`、`slots.selected` | `material`（必填）、`shape`（`rounded` 或 `chamfer`）、`elevation`（决定投影）、`outline`。`header` 是拼音行的底板；`item` 仅在卡片模板中生效；`selected` 另有 `lift`（上浮距离，文字随之移动）。省略 `panel` 时没有整块底板 |
| `slots.*.outline` | `width`、`opacity`、`colors`（1–4 个，沿渐变方向排列）、`angle`、`speed`（度/秒，颜色绕边缘流动）、`segments` |
| `slots.*.outline.segments` | 四边和四角分别设置，写了就不看 `width`。`sides`（上、右、下、左的粗细）、`corners`（左上、右上、右下、左下的粗细）、`spans`（每条边占多长，0–1，默认 0.8，其余归两头的角）、`caps`（`flat` 或 `round`，断开处的形状）。需要 3.1.0 及以上版本，旧版会拒绝整个场景 |
| `lights[]`（最多 4 盏） | `anchor`（`panel` 或 `selected`）、`position`（`[u, v, 高度]`，u、v 为锚点矩形内的比例）、`size`、`color`、`intensity`、`motion`、`pulse` |
| `models[]`（最多 8 个） | `file`、`anchor`、`position`（`[u, v]`）、`offset`（`[x, y]`，再平移的固定距离，不随面板大小变）、`size`（直径）、`rotation`、`spin`（度/秒）、`layer`（`front` 或 `back`）、`z`、`motion` |
| `rings[]`（最多 8 个） | 椭圆环，上半圈在后，下半圈在前。`anchor`、`position`、`size`（均为锚点矩形的比例）、`tilt`、`width`、`color`（必填）、`opacity`（`[后, 前]`）、`count`（等分段数）、`start`、`arc`（每段的角度）、`trail`（渐隐拖尾）、`ticks`（大于 0 时改画此长度的刻度）、`glow`、`speed`、`z` |
| `halos[]`（最多 8 个） | 柔光斑，默认在形状之后。`anchor`、`position`、`offset`、`size`（锚点矩形的比例）或 `diameter`（固定大小）、`color`（必填）、`opacity`、`z`、`motion`、`pulse` |
| `ambient` | `color`、`intensity` |
| `glare` | 泛光强度，0–1 |
| `text` | `text`、`selected`、`preedit`、`label`、`comment`、`marker`、`badge` 的颜色 |

没有灯光时，表面只受环境光照射，按原色显示，此时粗糙度、厚度和颗粒感看不出来；`elevation` 仍会产生向下的柔和投影。

带 `emission` 的表面会自动照亮周围，无需另外配置光晕。描边、环和光斑按指定的颜色显示，不受灯光影响。

- `motion`：来回摆动。`amplitude` 为 `[x, y]` 摆幅，灯光按锚点矩形的比例，模型和光斑按 dp（最大 400，超过 100 时需要 3.1.0）；`period` 为周期（秒）；`phase` 为 `[x, y]` 相位，相差 90 度时沿椭圆移动。模型和光斑还可以写 `z`（前后摆幅，dp）和 `phase_z`：`phase_z` 与 x 的相位相差 90 度时，就是绕着候选框转。
- `z`：前后位置（dp，−200 到 200），候选框的表面为 0，数值大的在前。只决定遮挡，不改变大小；候选文字始终在最上面。默认：光斑 −20，光环 0，`front` 模型 5，`back` 模型 −5；写了 `z` 就不看 `layer`。光环绕着自己的 `z` 转，后半圈在 `z − 10`，前半圈在 `z + 10`，所以与它相差不到 10 的部件被它环绕。`z`、`phase_z` 需要 3.1.0 及以上版本，旧版会拒绝整个场景。
- `pulse`：明暗呼吸。`amount` 为变化幅度（0–1），另有 `period` 和 `phase`。

会动的主题每秒重画约 32 次。灯光、描边、环、光斑，以及 候选框前面不发光模型的运动开销较小；发光模型或候选框后面的模型运动时需要重画整个场景。

`lights`、`models`、`rings`、`halos` 的每一项还可以写 `name`（设置页里显示的名称）和 `hidden`（为 `true` 时不画，仍会检查内容，也计入数量上限）。

## 安装位置

安装包只带 `.glb` 模型，不带场景主题。本目录的主题用于测试和制作方寸画廊的外观包，用户从画廊下载。

候选窗和设置从以下目录读取主题，同名时用户目录优先：

| | Windows | macOS |
|---|---|---|
| 用户目录 | `%LOCALAPPDATA%\Suzu\rime\scenes\` | `~/Library/Application Support/Suzu/scenes/` |
| 安装目录 | `<安装目录>\share\scenes\` | `Suzu.app/Contents/Resources/scenes/` |

主题引用的模型先在主题文件所在目录查找，找不到时再到安装目录查找。

在设置页里改动场景的灯光、模型、光环或光晕时，会在用户目录另存一份 `my-<原主题>-<编号>.json`，之后都改这一份，原主题不变。这份文件引用安装目录里的模型，因此安装目录里的 `.glb` 不要改名或删除。

文件名（不含 `.json`）只能使用字母、数字和 `. _ -`，写入 Windows 的 `suzu_appearance.json`（`scene_theme`）或 macOS 的 `appearance.json`（`sceneTheme`）。`name` 是设置页中的显示名称。修改主题或模型后，下次弹出候选窗时生效。文件有误时，设置页会给出提示；具体原因可用下面的预览命令查看。

旧配置中的 `experimental_shader` 会自动改为同名的 `scene_theme`。

启用场景后，背景图、描边和投影由场景决定，边缘装饰和挂件照常显示。

用户可以在设置页覆盖场景的颜色，并调节灯光强度、投影大小和动画速度。自发光材质的主色取 `emission.color`，其余取 `base`；换过颜色的材质不再使用渐变；`colors` 为 `user` 的场景例外，渐变的另一端保持文件里的颜色；没有 `panel` 时，与 `item` 颜色不同的 `header` 也保持不变。

## 模型要求

支持 glTF 2.0 二进制文件（`.glb`）中的三角网格、节点变换、底色、粗糙度和自发光。文件不超过 8 MB，顶点不超过 20000 个，索引不超过 60000 个。

不支持贴图、骨骼、动画和压缩扩展。贴图、骨骼和压缩扩展会报错，动画会被忽略。金属度目前也会被忽略。模型不产生投影。

在设置页导入的模型存放在用户目录的 `scenes/`，文件名为 `model-<内容指纹>.glb`。没有任何场景引用时，设置程序会在下次启动后清理；其他文件名的模型不会清理。

## 随外观包分享

导出外观或存进方寸画廊时，如果用的是用户目录里的场景，会把它和其中的模型一起放进外观包的 `scenes/`，并计入外观包指纹。安装目录自带的模型不打包，只记文件名。

导入时总是另存为 `my-<原主题>-<编号>.json`，不覆盖已有的场景；本机已有内容相同的场景时直接使用。Windows 与 macOS 的外观包可以互相导入，签名指纹包含这些文件。不认识 `scenes/` 的版本会忽略它们，按普通样式显示。

## 预览

```
suzu_render_headless --theme core/render/themes/frosted_glass.json --dpi 2 --out out.png
```
