# 场景主题

每个 `.json` 文件是一份主题。渲染器只处理形状、模型、材质和光源，代码中不得出现主题名。新增主题只需新增数据。

- **面板和选中框**：尺寸随文字变化，由布局器给出矩形，主题指定材质和形状。
- **装饰**：在外部工具中建模，导出为 `.glb`，放在主题文件旁边。

长度单位为 dp，角度单位为度，颜色格式为 `#RRGGBB`。未知键、越界数值和缺失的引用都会报错，并指明位置。

| 键 | 内容 |
|---|---|
| `template` | 主题要求的排版模板：`classic`、`pill`、`card_grid` 或 `minimal_inline`。省略时使用用户的设置 |
| `colors` | `theme`（默认）使用文件里的颜色；`user` 跟随用户的配色和深浅色。跟随时，`base` 只用于表示材质内部的明暗关系，`text` 可省略 |
| `materials.<名称>` | `base`（必填）、`opacity`、`roughness`（0 光滑，1 漫射）、`thickness`（0–40）、`grain`（磨砂或纸纹）、`metal`（0–1，上亮下暗的反光和横向拉丝）、`reflect`（0–1，像釉面一样映出模型和光环自带的灯；与 `metal` 同用时为抛光金属）、`lit`（光照响应，写 `false` 即不受光源影响，只显示底色和自发光，需要 3.3.0 及以上版本）、`emission`（`color`、`intensity`）、`gradient`（另一端的 `base`、`emission` 和方向 `angle`；要两种以上的颜色或自己排位置时写 `colors`（2–4 个看上去的颜色，第一个与 `base` 相同）和 `stops`（0–1，由小到大，省略时均匀排开），需要 3.4.0 及以上版本）、`dots`（可带 `color`，规则纹理：`shape` 为 `dot`（默认）、`square` 方格或 `hex` 蜂窝，`spacing`、`radius`、`strength`；画网时 `radius` 是线宽的一半。`layer` 为 `back`（默认，在文字后面提亮）或 `front`（只用于网，挡在文字和光的前面，`strength` 是遮掉多少光），`shape` 和 `layer` 需要 3.3.0 及以上版本） |
| `slots.panel`、`slots.header`、`slots.item`、`slots.selected` | `material`（必填）、`shape`（`rounded` 或 `chamfer`）、`elevation`（决定投影）、`outline`。`header` 是拼音行的底板；`item` 仅在卡片模板中生效；`selected` 另有 `lift`（上浮距离，文字随之移动）。省略 `panel` 时没有整块底板 |
| `slots.base` | 实体边框。`align`（`inside` 默认、`center`、`outside`，画在候选框的边的哪一侧）、`fill`（`true` 时同一种材质垫在候选卡片后面，填满卡片之间的缝，没有 `item` 时不起作用）、`corner`（外沿的圆角或切角，不写时按粗细自动）、`sides`（上、右、下、左的粗细，0–24，0 为没有）、`pager`（右边加宽，把翻页箭头包进去），其余同上。需要 3.3.0 及以上版本 |
| `slots.pager` | 翻页箭头的底板，字段同 `slots.item`。需要 3.3.0 及以上版本 |
| `slots.*.shadow` | 自己指定的投影，写了就不按 `elevation` 和灯光算。`color`（默认 `#000000`）、`opacity`（0–1，默认 0.35）、`blur`（0–40，默认 8，向外散开多远）、`spread`（0–20，默认 0）、`x`、`y`（−40–40，默认 0 和 3，向下为正）。需要 3.4.0 及以上版本 |
| `slots.*.glass` | 罩在文字前面的一层玻璃，外形与底板相同。`thickness`（1–40，默认 6，边缘鼓起的宽度；到半个高度就成了圆管）、`bend`（0–1，边缘把底下的字折弯多少）、`shine`（0–4，表面映出的光）、`soft`（0–1，默认 0.07，映出的光边界有多柔和）、`tint` 与 `color`（染色的程度和颜色，边缘更重）。用到它时文字由场景画。需要 3.4.0 及以上版本 |
| `slots.*.outline` | `width`、`opacity`、`colors`（1–4 个，沿渐变方向排列）、`stops`（每个颜色的位置，0–1，由小到大，个数与 `colors` 相同；省略时均匀排开，用到它时需要 3.4.0 及以上版本）、`angle`、`speed`（度/秒，颜色绕边缘流动）、`segments`、`align`（`inside` 默认、`center`、`outside`） |
| `slots.*.outline.segments` | 四边和四角分别设置，写了就不看 `width`。`sides`（上、右、下、左的粗细）、`corners`（左上、右上、右下、左下的粗细）、`spans`（每条边占多长，0–1，默认 0.8，其余归两头的角）、`caps`（`flat` 或 `round`，断开处的形状）。需要 3.1.0 及以上版本，旧版会拒绝整个场景 |
| `lights[]`（最多 4 盏） | `anchor`（`panel` 或 `selected`）、`position`（`[u, v, 高度]`，u、v 为锚点矩形内的比例）、`size`、`color`、`intensity`、`motion`、`pulse` |
| `models[]`（最多 8 个） | `file`、`anchor`、`position`（`[u, v]`）、`offset`（`[x, y]`，再平移的固定距离，不随面板大小变）、`size`（直径）、`rotation`、`spin`（度/秒）、`layer`（`front` 或 `back`）、`z`、`motion` |
| `rings[]`（最多 8 个） | 椭圆环，上半圈在后，下半圈在前。`anchor`、`position`、`size`（均为锚点矩形的比例）、`tilt`、`width`、`color`（必填）、`opacity`（`[后, 前]`）、`count`（等分段数）、`start`、`arc`（每段的角度）、`trail`（渐隐拖尾）、`ticks`（大于 0 时改画此长度的刻度）、`glow`、`speed`、`z` |
| `halos[]`（最多 8 个） | 柔光斑，默认在形状之后。`anchor`、`position`、`offset`、`size`（锚点矩形的比例）或 `diameter`（固定大小）、`color`（必填）、`opacity`、`z`、`motion`、`pulse` |
| `transitions.select` | 换选动效。`style`（`jump` 直接跳、`slide` 滑过去、`glow` 原地亮起，旧的留残辉）、`feel`（`smooth`、`bounce`、`snappy`）、`duration`（滑动用时）、`rise`、`fade`（亮起和暗下的用时），均为 0.01–2 秒；`snap_after`（动到一半卡住超过这么多秒就直接到位，0–5）；`pulse`（刚选中时亮一下：`duration`、`outline_bloom`、`glow` 0–8、`scale` 0–0.25）；`tremor`（选中的文字颤动：`amount` 0–4 pt、`flicker` 0–1、`rate` 每秒 0.5–20 下）。需要 3.3.0 及以上版本 |
| `ambient` | `color`、`intensity` |
| `glare` | 泛光强度，0–1 |
| `environment` | 周围的环境，让材质映出东西。写 `{}` 即打开，各项都可省略：`intensity`（0–2，默认 1）；`sky`、`ground`、`window`，上方、下方和斜上方一扇窗的颜色，省略时取主题自己的光（天光随 `ambient`，窗随第一盏灯，只取色相）；`turn`，窗的方位（度）；`size`（0.2–3，默认 1），窗的大小；`soft`（0–1，默认 0），把映出的光再抹开多少。只对 `metal`、`reflect`、模型的 `gem` 和光滑材质的边缘起作用，平放的非金属底板颜色不变。需要 3.4.0 及以上版本，旧版会拒绝整个场景 |
| `contact` | 接触阴影，0–1。高处的边缘在旁边低处压出的暗，高度取 `elevation` 加 `thickness`。需要 3.4.0 及以上版本 |
| `frost` | 底板透出多少背后模糊过的画面，0–0.9。平台不能模糊背景时底板保持不透，按 `base` 显示 |
| `text` | `text`、`selected`、`preedit`、`label`、`comment`、`marker`、`badge` 的颜色 |

写了 `environment` 时，`metal` 不再画固定的上亮下暗，改为映出环境：没有 `reflect` 时是横向拉丝，`reflect` 越大越像抛光。

没有灯光和 `environment` 时，表面只受环境光照射，按原色显示，此时粗糙度、厚度和颗粒感看不出来；`elevation` 仍会产生向下的柔和投影。

带 `emission` 的表面会自动照亮周围，无需另外配置光晕。描边、环和光斑按指定的颜色显示，不受灯光影响。

- `motion`：来回摆动。`amplitude` 为 `[x, y]` 摆幅，灯光按锚点矩形的比例，模型和光斑按 dp（最大 400，超过 100 时需要 3.1.0）；`period` 为周期（秒）；`phase` 为 `[x, y]` 相位，相差 90 度时沿椭圆移动。模型和光斑还可以写 `z`（前后摆幅，dp）和 `phase_z`：`phase_z` 与 x 的相位相差 90 度时，就是绕着候选框转。
- `light`：模型或光环自带的灯，跟着一起动，只照亮附近的形状。`color`、`intensity`、`height`（离表面的高度，越低越集中）、`pulse`。光环的灯在每段的起点，有 `trail` 时整条拖尾都发光，绕到后面时熄灭。
- `shadow`：模型或光环落在形状上的软影，0–1。光环只有前半圈投影，刻度没有影子。
- `gem`：模型像宝石的程度，0–1。各切面随朝向明暗分明，颜色更浓，转到合适角度时闪光。
- `react`：模型每换选一次绕竖轴多转多少度，−360 到 360，半秒内转完；转到一半又换选时接着转。需要 3.4.0 及以上版本。
- `bloom`：发亮的地方向四周散出多少光，0–8。可用于模型、光环和描边，光的形状与颜色取自画面本身。只加亮背后，不遮挡，因此浅色窗口上几乎看不出。
- `depth`：光环的远近差别，0–1。越远越细，不透明度在 `opacity` 的两个值之间连续变化。
- `z`：前后位置（dp，−200 到 200），候选框的表面为 0，数值大的在前。只决定遮挡，不改变大小；候选文字始终在最上面。默认：光斑 −20，光环 0，`front` 模型 5，`back` 模型 −5；写了 `z` 就不看 `layer`。光环绕着自己的 `z` 转，后半圈在 `z − 10`，前半圈在 `z + 10`，所以与它相差不到 10 的部件被它环绕。`z`、`phase_z` 需要 3.1.0 及以上版本，旧版会拒绝整个场景。
- `pulse`：明暗呼吸。`amount` 为变化幅度（0–1），另有 `period` 和 `phase`。

会动的主题每秒重画约 32 次。灯光、描边、环、光斑，以及候选框前面不发光模型的运动开销较小；发光模型或候选框后面的模型运动时需要重画整个场景。

`lights`、`models`、`rings`、`halos` 的每一项还可以写 `name`（设置页里显示的名称）和 `hidden`（为 `true` 时不画，仍会检查内容，也计入数量上限）。

## 像素装置

写了 `pixel` 的主题把每个候选画成一节容器，再用管路、接头和贴图把它们连成一台装置。此时 `materials` 与 `slots` 可以省略。画面画在粗网格上，光照连续计算，最后量化到每种材质的八级色阶。`pixel` 内的长度单位是格。

| 键 | 内容 |
|---|---|
| `cell` | 一格的大小，dp，1–6 |
| `ramps.<名称>`（最多 8 种） | `colors`（8 个颜色，由暗到亮）、`shine`（高光强弱）、`sharp`（高光集中程度，2 的幂）、`dither`（相邻两级的交错）、`through`（透光，背着光的一面也能照亮） |
| `vessel` | 候选容器用的色阶：`wall`、`liquid`、`cap`，以及选中时的亮度 `power` |
| `pour` | 换选时药液怎么动，都可省略。`rise` 注入新容器、`flow` 流动、`drain` 旧容器消退、`linger` 最后一层的余韵、`calm` 恢复平静，单位为秒；`stir` 晃动幅度 [0, 2] |
| `sky`、`halo` | 天光强弱。光源周围空气的 `color` 与 `opacity`，只加亮背后，不遮挡 |
| `parts[]`（最多 48 个） | `kind` 为 `pipe`（沿 `points` 折线的圆管）、`collar`（接头）、`orb`（装着液体的球形容器）、`sprite`（用 `rows` 与 `keys` 写成的贴图，`fire` 处是跳动的火）、`channel`（装着液体的横向玻璃管）、`hanger`（把拼音行挂在候选下面的吊杆）或 `light` |

`parts` 按书写顺序绘制，`layer` 为 `front` 的在容器前面。`each` 为 `row` 或 `joint` 时，每一行或每两节容器之间各画一份。`when` 为 `row` 或 `column` 时，只在候选排成一行或多行时画。`items` 限定候选个数。

`points` 的每一项是 `[位置, x, y]`。位置由空格分开的几个词组成：

- 横向：`first`、`last`（第一个、最后一个候选的外侧）、`end`（包括翻页箭头）、`gap:n`（第 n 条缝）、`cell:n:u`（第 n 个候选内的横向比例）、`joint`（正在重复的那条缝）。n 从 0 起，负数从末尾数。
- 纵向：默认为容器中线，`over` 与 `under` 为上沿与下沿。
- `row:n`：第几行。

所指的候选或缝不存在时，这个部件不画。

`layout` 是主题要求的最小间距，dp：`item_gap`、`item_height`、`item_padding`、`row_gap`（横排的行距）、`column_gap`（竖排与换行的行距）、`pager_shift`。用户设置得更大时以用户的为准。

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

不支持贴图、骨骼、动画和压缩扩展。贴图、骨骼和压缩扩展会报错，动画会被忽略。金属度（`metallicFactor`）只在主题写了 `environment` 时起作用，没写按 glTF 的规定算全金属。模型不产生投影。

在设置页导入的模型存放在用户目录的 `scenes/`，文件名为 `model-<内容指纹>.glb`。没有任何场景引用时，设置程序会在下次启动后清理；其他文件名的模型不会清理。

## 随外观包分享

导出外观或存进方寸画廊时，如果用的是用户目录里的场景，会把它和其中的模型一起放进外观包的 `scenes/`，并计入外观包指纹。安装目录自带的模型不打包，只记文件名。

导入时总是另存为 `my-<原主题>-<编号>.json`，不覆盖已有的场景；本机已有内容相同的场景时直接使用。Windows 与 macOS 的外观包可以互相导入，签名指纹包含这些文件。不认识 `scenes/` 的版本会忽略它们，按普通样式显示。

## 预览

```
suzu_render_headless --theme core/render/themes/frosted_glass.json --dpi 2 --out out.png
```
