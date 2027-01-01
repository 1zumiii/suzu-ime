# 场景主题

每个 `.json` 文件是一份主题。渲染器只处理形状、模型、材质和光源，代码中不得出现主题名。新增主题只需新增数据。

- **面板和选中框**：尺寸随文字变化，由布局器给出矩形，主题指定材质和形状。
- **装饰**：在外部工具中建模，导出为 `.glb`，放在主题文件旁边。

长度单位为 dp，角度单位为度，颜色格式为 `#RRGGBB`。使用 `write` 时，`scene` 必须包含完整的 JSON 对象。顶层的 `version` 固定为数字 1，`name` 为场景名称。两项均必填。常规场景还须提供 `materials` 和 `slots`。使用 `pixel` 时可省略这两项。

以下示例可直接作为 `scene` 的值。底板通过名称引用材质。

```json
{
  "version": 1,
  "name": "浅色示例",
  "materials": {
    "paper": { "base": "#FAFAFA" },
    "accent": { "base": "#1557B0" }
  },
  "slots": {
    "panel": { "material": "paper" },
    "selected": { "material": "accent" }
  },
  "text": { "text": "#202124", "selected": "#FFFFFF" }
}
```

## 场景字段

场景文件最大为 256 KB。`models[].file` 引用 glTF 2.0 二进制模型（`.glb`）。单个模型最大为 8 MB，最多包含 20,000 个顶点和 60,000 个索引。使用三角网格，不支持纹理贴图、骨骼和压缩扩展。引擎忽略模型内嵌的动画，可通过场景属性控制运动。

| 键 | 内容 |
|---|---|
| `template` | 主题要求的排版模板：`classic`、`pill`、`card_grid` 或 `minimal_inline`。省略时使用用户的设置 |
| `colors` | `theme`（默认）使用文件里的颜色；`user` 跟随用户的配色和深浅色。跟随时，`base` 只用于表示材质内部的明暗关系，`text` 可省略 |
| `materials.<名称>` | `base`（必填）、`opacity`（0–1）、`roughness`（0 光滑，1 漫射）、`thickness`（0–40）、`grain`（0–1，磨砂或纸纹）、`metal`（0–1，上亮下暗的反光和横向拉丝）、`reflect`（0–1，像釉面一样映出模型和光环自带的灯；与 `metal` 同用时为抛光金属）、`lit`（光照响应，写 `false` 即不受光源影响，只显示底色和自发光，需要 3.3.0 及以上版本）、`emission`（`color`、`intensity`）、`gradient`（另一端的 `base`、`emission` 和方向 `angle`；要两种以上的颜色或自己排位置时写 `colors`（2–4 个看上去的颜色，第一个与 `base` 相同）和 `stops`（0–1，由小到大，省略时均匀排开），需要 3.4.0 及以上版本）、`dots`（可带 `color`，规则纹理：`shape` 为 `dot`（默认）、`square` 方格或 `hex` 蜂窝，`spacing`、`radius`、`strength`；画网时 `radius` 是线宽的一半。`layer` 为 `back`（默认，在文字后面提亮）或 `front`（只用于网，挡在文字和光的前面，`strength` 是遮掉多少光），`shape` 和 `layer` 需要 3.3.0 及以上版本） |
| `slots.panel`、`slots.header`、`slots.item`、`slots.selected` | `material`（必填）、`shape`（`rounded` 或 `chamfer`）、`elevation`（决定投影）、`outline`。`header` 是拼音行的底板；`item` 仅在卡片模板中生效；`selected` 另有 `lift`（上浮距离，文字随之移动）。省略 `panel` 时没有整块底板 |
| `slots.base` | 实体边框。`align`（`inside` 默认、`center`、`outside`，画在候选框的边的哪一侧）、`fill`（`true` 时同一种材质垫在候选卡片后面，填满卡片之间的缝，没有 `item` 时不起作用）、`corner`（外沿的圆角或切角，不写时按粗细自动）、`sides`（上、右、下、左的粗细，0–24，0 为没有）、`pager`（右边加宽，把翻页箭头包进去），其余同上。需要 3.3.0 及以上版本 |
| `slots.pager` | 翻页箭头的底板，字段同 `slots.item`。需要 3.3.0 及以上版本 |
| `slots.*.shadow` | 自定义投影，覆盖由 `elevation` 和光照计算的投影。`color`（默认 `#000000`）、`opacity`（0–1，默认 0.35）、`blur`（0–40，默认 8，向外散开多远）、`spread`（0–20，默认 0）、`x`、`y`（−40–40，默认 0 和 3，向下为正）。需要 3.4.0 及以上版本 |
| `slots.*.glass` | 罩在文字前面的一层玻璃，外形与底板相同。`thickness`（1–40，默认 6，边缘鼓起的宽度；到半个高度就成了圆管）、`bend`（0–1，边缘把底下的字折弯多少）、`dispersion`（0–1，默认 0，边缘的色散强度，`bend` 为 0 时不起作用，需要 4.1.1 及以上版本）、`shine`（0–4，表面映出的光）、`soft`（0–1，默认 0.07，映出的光边界有多柔和）、`tint` 与 `color`（染色的程度和颜色，边缘更重）。用到它时文字由场景画。需要 3.4.0 及以上版本 |
| `slots.*.surface` | 表面的花样，在底板上、文字下面，三种可以同时用。`lines` 扫描线：`spacing`（1–40）、`width`、`strength`（0–1）、`color`、`speed`（dp/秒，向下为正）；`noise` 噪点：`strength`、`size`（0.5–10）、`rate`（每秒换几次，0 为静止）；`sweep` 斜着扫过的一道光：`strength`、`width`（占底板宽度的比例）、`angle`、`color`、`period`（多少秒扫一次，0 为停在 `at`）、`at`（0–1）。需要 3.7.0 及以上版本 |
| `slots.*.outline` | `width`、`opacity`、`colors`（1–4 个，沿渐变方向排列）、`stops`（每个颜色的位置，0–1，由小到大，个数与 `colors` 相同；省略时均匀排开，用到它时需要 3.4.0 及以上版本）、`angle`、`speed`（度/秒，颜色绕边缘流动）、`segments`、`align`（`inside` 默认、`center`、`outside`） |
| `slots.*.outline.segments` | 分别指定四边和四角的描边，覆盖 `width`。`sides`（上、右、下、左的粗细）、`corners`（左上、右上、右下、左下的粗细）、`spans`（每条边占多长，0–1，默认 0.8，其余归两头的角）、`caps`（`flat` 或 `round`，断开处的形状）。需要 3.1.0 及以上版本，旧版会拒绝整个场景 |
| `lights[]`（最多 4 盏） | `anchor`（见“部件的通用属性”，不能用 `item`）、`position`（`[u, v, 高度]`，u、v 为锚点矩形内的比例）、`size`、`color`、`intensity`、`motion`、`pulse` |
| `models[]`（最多 8 个） | `file`、`anchor`、`position`（`[u, v]`）、`offset`（`[x, y]`，再平移的固定距离，不随面板大小变）、`size`（直径）、`rotation`、`spin`（度/秒）、`layer`（`front` 或 `back`）、`z`、`motion` |
| `rings[]`（最多 8 个） | 椭圆环，上半圈在后，下半圈在前。`anchor`、`position`、`size`（均为锚点矩形的比例）、`tilt`、`width`、`color`（必填）、`opacity`（`[后, 前]`）、`count`（等分段数）、`start`、`arc`（每段的角度）、`trail`（渐隐拖尾）、`ticks`（大于 0 时改画此长度的刻度）、`glow`、`speed`、`z` |
| `sprites[]`（最多 12 个） | 像素贴图，每格对应一个字符。`palette`（1–48 种颜色，键是一个字符）、`rows`（每行一个字符串，空格和 `.` 为透明）或 `frames`（1–64 帧，每帧写法同 `rows`，大小相同），最大 128×64 格；`fps`（帧率，0–30）、`unit`（像素格尺寸，0.25–20，默认 2）、`opacity`、`bloom`、`anchor`、`position`、`offset`、`z`（默认 5）、`motion`。需要 3.7.0 及以上版本 |
| `halos[]`（最多 8 个） | 柔光斑，默认在形状之后。`anchor`、`position`、`offset`、`size`（锚点矩形的比例）或 `diameter`（固定大小）、`color`（必填）、`opacity`、`z`、`motion`、`pulse` |
| `transitions.select` | 换选动效。`style`（`jump` 直接跳、`slide` 滑过去、`glow` 原地亮起，旧的留残辉）、`feel`（`smooth`、`bounce`、`snappy`）、`duration`（滑动用时）、`rise`、`fade`（亮起和暗下的用时），均为 0.01–2 秒；`snap_after`（动到一半卡住超过这么多秒就直接到位，0–5）；`pulse`（刚选中时亮一下：`duration`、`outline_bloom`、`glow` 0–8、`scale` 0–0.25）；`tremor`（选中的文字颤动：`amount` 0–4 pt、`flicker` 0–1、`rate` 每秒 0.5–20 下）。需要 3.3.0 及以上版本 |
| `ambient` | `color`、`intensity` |
| `glare` | 泛光强度，0–1 |
| `environment` | 环境反射。设为 `{}` 即启用，各项都可省略：`intensity`（0–2，默认 1）；`sky`、`ground`、`window`，上方、下方和斜上方一扇窗的颜色，省略时取主题自己的光（天光随 `ambient`，窗随第一盏灯，只取色相）；`turn`，窗的方位（度）；`size`（0.2–3，默认 1），窗的大小；`soft`（0–1，默认 0），把映出的光再抹开多少。只对 `metal`、`reflect`、模型的 `gem` 和光滑材质的边缘起作用，平放的非金属底板颜色不变。需要 3.4.0 及以上版本，旧版会拒绝整个场景 |
| `contact` | 接触阴影，0–1。相邻表面因高度差产生的阴影。高度取 `elevation` 加 `thickness`。需要 3.4.0 及以上版本 |
| `frost` | 模糊背景的可见程度，0–0.9。平台不能模糊背景时底板保持不透，按 `base` 显示 |
| `pixelate` | 把整个场景（含 3D 模型）画成像素。`cell`（像素格尺寸，0.5–12，默认 2）、`levels`（明暗分几级，2–64，默认 8）、`text`（每个字画成几格高，8–32，默认 0，即文字按原分辨率画）。格子随字号放大缩小，任何字体都能用，黑体建议 16 以上，宋体建议 20。自带的 `Fusion Pixel 12px Prop zh-Hans` 固定 12 格，字号取 12 的整数倍或 1.5 倍时边缘最清楚。写 `{}` 即打开。需要 3.7.0 及以上版本 |
| `text` | `text`、`selected`、`preedit`、`label`、`comment`、`marker`、`badge` 的颜色 |

写了 `environment` 时，`metal` 不再画固定的上亮下暗，改为映出环境：没有 `reflect` 时是横向拉丝，`reflect` 越大越像抛光。

没有灯光和 `environment` 时，表面只受环境光照射，按原色显示，此时粗糙度、厚度和颗粒感看不出来；`elevation` 仍会产生向下的柔和投影。

带 `emission` 的表面会自动照亮周围，无需另外配置光晕。描边、环和光斑按指定的颜色显示，不受灯光影响。

- `motion`：来回摆动。`amplitude` 为 `[x, y]` 摆幅，灯光按锚点矩形的比例，模型和光斑按 dp（最大 400，超过 100 时需要 3.1.0）；`period` 为周期（秒）；`phase` 为 `[x, y]` 相位，相差 90 度时沿椭圆移动。模型和光斑还可以写 `z`（前后摆幅，dp）和 `phase_z`：`phase_z` 与 x 的相位相差 90 度时，就是绕着候选框转。
- `light`：模型或光环自带的灯，跟着一起动，只照亮附近的形状。`color`、`intensity`、`height`（离表面的高度，越低越集中）、`pulse`。光环的灯在每段的起点，有 `trail` 时整条拖尾都发光，绕到后面时熄灭。
- `shadow`：模型或光环落在形状上的软影，0–1。光环只有前半圈投影，刻度没有影子。
- `gem`：模型的宝石效果强度，0–1。各切面随朝向明暗分明，颜色更浓，转到合适角度时闪光。
- `refract`：让模型透光，按模型自己的三角面折射和反射背后的候选框、环境与灯光。写 `{}` 即启用，省略的字段依次取模型文件中的值和默认值，写出的字段对整个模型生效。需要 4.1.1 及以上版本，旧版会拒绝整个场景。
  - `amount`：透光的比例，0–1，默认 1，其余的光按底色漫反射。模型文件里只有一部分材质透光时，省略它即可保留不透光的部分。
  - `ior`：折射率，1–2.5，默认 1.5。水约 1.33，冰约 1.31，玻璃约 1.5，宝石约 1.75，钻石约 2.4。
  - `dispersion`：色散强度，0–1，默认 0。
  - `tint`、`density`：光穿过模型后染上的颜色和浓度。`density` 为 0–4，光走过与模型半径相等的距离时染到 `tint` 的程度，1 为完全染成该颜色，默认 0.6。省略 `tint` 时使用模型的底色。

  封闭的模型按实心处理，圆环、带孔和凹形的模型均可使用；没有封闭的面按一层薄玻璃处理。模型超出候选框的部分会透出窗口背后的内容，但无法折射它。透光的部分不使用 `gem`。模型较大或面数较多时，会自动减少光线数量，细节相应变少。
- `react`：模型每换选一次绕竖轴多转多少度，−360 到 360，半秒内转完；转到一半又换选时接着转。需要 3.4.0 及以上版本。
- `bloom`：发亮的地方向四周散出多少光，0–8。可用于模型、光环和描边，光的形状与颜色取自画面本身。只加亮背后，不遮挡，因此浅色窗口上几乎看不出。
- `depth`：光环的远近差别，0–1。越远越细，不透明度在 `opacity` 的两个值之间连续变化。
- `z`：前后位置（dp，−200 到 200），候选框的表面为 0，数值大的在前。只决定遮挡顺序，不影响大小。文字通常位于部件上方，前景网格和玻璃可以覆盖文字。默认：光斑 −20，光环 0，`front` 模型 5，`back` 模型 −5；写了 `z` 就不看 `layer`。光环绕着自己的 `z` 转，后半圈在 `z − 10`，前半圈在 `z + 10`，所以与它相差不到 10 的部件被它环绕。`z`、`phase_z` 需要 3.1.0 及以上版本，旧版会拒绝整个场景。
- `pulse`：明暗呼吸。`amount` 为变化幅度（0–1），另有 `period` 和 `phase`。

会动的主题每秒重画约 32 次。灯光、描边、环、光斑，以及候选框前面不发光模型的运动开销较小；发光模型或候选框后面的模型运动时需要重画整个场景。

`lights`、`models`、`rings`、`halos`、`sprites` 的每一项还可以写 `name`（设置页里显示的名称）和 `hidden`（为 `true` 时不画，仍会检查内容，也计入数量上限）。

## 部件的通用属性

`anchor` 指定部件的定位基准：`panel` 整个候选框（默认）、`selected` 选中的候选、`item` 每个候选各画一个、`pager` 翻页箭头、`header` 拼音行。锚点不存在时不绘制部件。`item` 不能用于 `lights`。`item`、`pager`、`header` 以及下面的键都需要 3.7.0 及以上版本，其中 `lights` 和 `rings` 使用下面的键、`rings` 使用 `item` 需要 4.1.1 及以上版本，旧版会拒绝整个场景。

下表的键用于 `lights`、`models`、`rings`、`halos` 和 `sprites`，其中 `route` 和 `stretch` 只能用于 `models` 和 `sprites`。

| 键 | 内容 |
|---|---|
| `when` | `always`（默认）、`horizontal`（只在横排时画）、`vertical`（只在竖排时画） |
| `selected` | 锚点为 `item` 时指定选中项的外观。`ease` 为选中与未选中之间的过渡时长（秒，默认 0.12） |
| `follow` | 锚点为 `selected` 时，指定部件跟随选中项的时间（秒，默认 0，立即移动） |
| `on` | 事件触发的一次性动画。`appear` 在候选框出现时从指定外观过渡到默认外观。`select`（换选）和 `page`（翻页）先过渡到指定外观，再恢复默认外观。除外观属性外，每项还可设置 `rise`（去程，默认 0.1）、`fall`（回程，默认 0.25）、`delay`、`stagger`（挂在每个候选上时，后一个比前一个晚多少秒，最多 0.5）、`directional`（往回换选或翻页时，横移和转动反过来）、`feel`（`smooth`、`bounce`、`snappy`） |
| `route` | 沿锚点矩形的边缘移动。`along`（`top` 默认、`bottom`、`left`、`right`、`around` 绕四边、`none`）、`period`（单程时长，单位为秒，默认 6，0 为静止）、`back`（到达终点后原路返回，默认 `true`）、`flip`（返回时水平翻转）、`inset`（两端留白，单位为 dp）、`start`（0–1，起点位置） |
| `stretch` | 随锚点矩形伸缩，保持两端形状，仅缩放或重复中段。`axis`（`x` 默认、`y`、`both`）、`fit`（`[宽, 高]`，矩形的几倍，默认 1）、`pad`（`[宽, 高]`，再加多少 dp）、`cut_x`、`cut_y`（中段的起止，占原来大小的比例，默认 `[0.4, 0.6]`）、`middle`（`stretch` 拉长，`repeat` 重复排列） |

以下属性可用于动作和状态，省略的属性保持不变：`move`（`[x, y]`，dp）、`turn`（`[x, y, z]`，度，贴图只看 z）、`scale`（0–3）、`squash`（`[x, y, z]`，三个方向各自的倍数，0.05–3，贴图只看前两个）、`bend`（`[前后, 左右]`，度，底边不动，越往上弯得越多，正数往前、往右，仅适用于模型）、`bright`（0–4，亮度倍率）、`opacity`（0–1）、`tint`（颜色，乘在原来的颜色上）、`glow`（`color`、`intensity`，另外加上的光）。灯光只看 `move`、`scale`、`squash`（两者改变光源大小）、`bright`、`opacity`（与 `bright` 一样改变亮度）、`tint` 和 `glow`；光环不看 `bend`，`turn` 只看 z。

模型的静态形状也支持以下属性：`squash`、`bend` 同上，`perspective`（0–1，近大远小，默认 0）。旋转模型时，适当提高 `perspective` 可增强立体感。

使用 `stretch` 时，模型中段的截面应保持一致。将圆角、螺丝等细节放在两端。

### 状态机

`states` 列出部件的几种状态（最多 12 个），`next` 列出什么时候从一种换到另一种（最多 32 条），五种部件都可以使用。第一个状态是起始状态，候选框收起 30 秒内再弹出时接着原来的状态，收起的时间也计入；更久则从起始状态开始。挂在每个候选上的部件总是从起始状态开始。

```json
"states": [
  { "name": "待机", "frames": [0, 0, 0, 1], "fps": 2 },
  { "name": "瞌睡", "frames": [2, 3], "fps": 1, "move": [0, 2], "ease": 0.4 },
  { "name": "惊醒", "frames": [4], "move": [0, -6], "ease": 0.08 }
],
"next": [
  { "from": "待机", "after": 4, "to": "瞌睡" },
  { "from": "瞌睡", "on": "type", "to": "惊醒" },
  { "from": "惊醒", "after": 0.6, "to": "待机" }
]
```

| 状态的键 | 内容 |
|---|---|
| `name` | 名称，不能重复 |
| 外观属性 | 与动作的写法相同，省略的属性保持不变 |
| `ease`、`feel` | 过渡时长（秒，0–5，默认 0.12）和缓动方式（`smooth`、`bounce`、`snappy`） |
| `frames` | 只用于贴图。依次放哪几帧，从 0 数起，可以重复，默认为全部。贴图的 `frames` 最多 64 帧 |
| `fps` | 只用于贴图。帧率，默认与贴图相同 |
| `loop` | 只用于贴图。`false` 为放一遍后停在最后一帧，默认 `true` |

`next` 的每一条写 `to`，再写 `on` 或 `after` 中的一个。`from` 省略时为任意状态。几条同时符合时，用排在前面的。

| 条件 | 什么时候发生 |
|---|---|
| `"on": "type"` | 继续打字，候选变了 |
| `"on": "select"` | 换选。挂在每个候选上时，只有刚选中的那格发生 |
| `"on": "leave"` | 不再选中，只在挂在每个候选上时发生 |
| `"on": "page"` | 翻页 |
| `"on": "appear"` | 候选框弹出 |
| `"on": "end"` | 画面放完一遍。画面不动的状态为过渡完成 |
| `"after": 秒数` | 在当前状态停留指定时间，0.05–600 秒。如果打字、换选或翻页会让目标状态再换走，而当前状态不响应，这项操作会重新计时，例如一直打字时不会进入“瞌睡” |

锚点为 `item` 时，每个候选独立维护状态。换了一批候选后各格从起始状态重来，已选中的那格直接换到 `select` 所指的状态。

状态的外观与 `selected`、`on` 叠加。系统开了减少动态效果时停在起始状态，候选的选中样式仍会更新。候选框按起始状态给光标让位，其他状态不要伸出太远。含有 `after` 或多帧画面的主题会一直重画。

## 像素装置

写了 `pixel` 的主题把每个候选画成一节容器，再用管路、接头和贴图把它们连成一台装置。此时 `materials` 与 `slots` 可以省略。画面画在粗网格上，光照连续计算，最后量化到每种材质的八级色阶。`pixel` 内的长度单位是格。

| 键 | 内容 |
|---|---|
| `cell` | 一格的大小，dp，1–6 |
| `ramps.<名称>`（最多 8 种） | `colors`（8 个颜色，由暗到亮）、`shine`（高光强弱）、`sharp`（高光集中程度，2 的幂）、`dither`（相邻两级的交错）、`through`（透光，背着光的一面也能照亮） |
| `vessel` | 候选容器用的色阶：`wall`、`liquid`、`cap`，以及选中时的亮度 `power` |
| `pour` | 换选时的液体动画，各项均可省略。`rise` 注入新容器、`flow` 流动、`drain` 旧容器消退、`linger` 最后一层的余韵、`calm` 恢复平静，单位为秒；`stir` 晃动幅度 [0, 2] |
| `sky`、`halo` | 天光强弱。光源周围空气的 `color` 与 `opacity`，只加亮背后，不遮挡 |
| `parts[]`（最多 48 个） | `kind` 为 `pipe`（沿 `points` 折线的圆管）、`collar`（接头）、`orb`（装着液体的球形容器）、`sprite`（用 `rows` 与 `keys` 写成的贴图，`fire` 处是跳动的火）、`channel`（装着液体的横向玻璃管）、`hanger`（把拼音行挂在候选下面的吊杆）或 `light` |

`parts` 按书写顺序绘制，`layer` 为 `front` 的在容器前面。`each` 为 `row` 或 `joint` 时，每一行或每两节容器之间各画一份。`when` 为 `row` 或 `column` 时，只在候选排成一行或多行时画。`items` 限定候选个数。

`points` 的每一项是 `[位置, x, y]`。位置由空格分开的几个词组成：

- 横向：`first`、`last`（第一个、最后一个候选的外侧）、`end`（包括翻页箭头）、`gap:n`（第 n 条缝）、`cell:n:u`（第 n 个候选内的横向比例）、`joint`（正在重复的那条缝）。n 从 0 起，负数从末尾数。
- 纵向：默认为容器中线，`over` 与 `under` 为上沿与下沿。
- `row:n`：第几行。

所指的候选或缝不存在时，这个部件不画。

## 布局

`layout` 指定主题的布局参数，dp：`item_gap`、`item_height`、`item_padding`、`row_gap`（横排的行距）、`column_gap`（竖排与换行的行距）、`pager_shift`。`compact`（0–1，默认 0）：横排卡片右侧为了让字居中会空出与序号等宽的地方，1 为全部去掉，候选更窄。用户设置得更大时以用户的为准。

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

支持 glTF 2.0 二进制文件（`.glb`）中的三角网格、节点变换、底色、粗糙度、自发光和透光材质。文件不超过 8 MB，顶点不超过 20000 个，索引不超过 60000 个。

不支持贴图、骨骼、动画和压缩扩展。贴图、骨骼和压缩扩展会报错，动画会被忽略。金属度（`metallicFactor`）只在主题写了 `environment` 时起作用，没写按 glTF 的规定算全金属。可在场景的 `models[]` 中用 `shadow` 指定投影强度。

透光材质读取 `KHR_materials_transmission`、`KHR_materials_ior`、`KHR_materials_volume` 和 `KHR_materials_dispersion`，场景的 `models[]` 写了 `refract` 才会生效。在 Mac 版设置中导入带透光材质的模型时，会自动写上 `refract`。这些扩展带贴图时会报错。

在设置页导入的模型存放在用户目录的 `scenes/`，文件名为 `model-<内容指纹>.glb`。没有任何场景引用时，设置程序会在下次启动后清理；其他文件名的模型不会清理。

## 随外观包分享

导出外观或存进方寸画廊时，如果用的是用户目录里的场景，会把它和其中的模型一起放进外观包的 `scenes/`，并计入外观包指纹。安装目录自带的模型不打包，只记文件名。

导入时总是另存为 `my-<原主题>-<编号>.json`，不覆盖已有的场景；本机已有内容相同的场景时直接使用。Windows 与 macOS 的外观包可以互相导入，签名指纹包含这些文件。不认识 `scenes/` 的版本会忽略它们，按普通样式显示。

## 预览

```
suzu_render_headless --theme core/render/themes/frosted_glass.json --dpi 2 --out out.png
```
