# 共享外观配置

外观文件的键表、校验、默认值与迁移，以及场景的编辑规则。Windows 和 Mac 用同一份，设置界面只负责显示、传递操作。这里不画东西，也不读写文件。

接口在 `suzu/appearance/c_api.h`：`suzu_appearance_call(method, args_json)`，JSON 进、JSON 出，没有状态，可以在任何线程调用。出错时返回 `{"error":"…"}`。Windows 的设置程序经 `SuzuControl.dll` 的 `suzu_win_control_appearance` 调用；服务端直接用 `suzu/appearance/appearance.h`。

## 边界

- 每页候选数归输入核心（`suzu_settings.yaml` 的 `menu/page_size`）。外观文件里仍有这一项，由服务端在它变化时写给核心。
- 外观文件留在用户目录里，不收进引擎：可以备份、导出，也方便排查。
- 普通候选框（“无”）用平台自己的 2D 绘制，改材质或添加部件时才起一份场景。
- 安卓暂不接。

## 外观

外观文件是一层的键值（`flat`），键表在 `schema.cpp`。`sparse` 的键取默认值时不写出，这样没用到新功能的外观，内容和指纹都与旧版相同。

| 方法 | 参数 | 返回 |
| --- | --- | --- |
| `schema` | | 键表：每个键的类型、分组、默认值 |
| `nodes` | | 候选框的节点、每种节点能用的属性、各状态下存在哪个键、没设时跟随谁。界面与 MCP 照它列出属性 |
| `coerce` | `key`、`value` | `value`：收进范围，不合法时取默认值 |
| `normalize` | `flat` | 补全缺的键、整理每一项 |
| `set_decorations` | `flat`、`on` | 显示或隐藏装饰图片，其余样式不变 |
| `adopt` | `imported`、`current` | 换上导入的外观，本机的使用习惯和另一套样式留着 |
| `from_package` | `package` | 外观包里的 `appearance.json` 换成 `flat` |
| `to_package` | `flat`、`colors`、`names` | 反过来。用到旧版不认识的描边时带 `minAppVersion` |
| `border_mode` | `flat`、`name`（`border`、`highlight_border`）、`mode`（`whole`、`segments`、`left_bar`） | 要改的键 |

## 场景

场景文件的格式见 `core/render/themes/README.md`。`scene` 是文件内容，`view` 是界面要显示的取值（没写的按引擎默认值补上）。

| 方法 | 参数 | 返回 |
| --- | --- | --- |
| `scene.view` | `scene` | `view` |
| `scene.edit` | `scene`、`ops` | `scene`、`view`，新增了部件时有 `added`（`[种类, 序号]`） |
| `scene.blank` | `name`、`style`（`flat`） | 一份看上去和普通样式一样的场景 |
| `scene.identity` | `id` | `kind`、`base`、`draft`、`own_prefix` |

`view.needs` 是能完整显示它的最低版本，空串表示不限。`view.traced` 表示用到了光线追踪（透光的模型，或灯的追踪阴影），画廊据此显示角标。

`view.layers` 从前到后列出除灯光以外的部件，`[0, 0]` 是候选框。`view.parts` 里这些部件带 `z`、`frontmost`、`backmost`。

`view.outline` 是大纲里的每一行，界面照着画即可：`row` 为 `group`（组名 `group`、成员数 `count`）、`part`（`part`、所在的组 `group`）或 `box`（候选框）。灯光在上，其余从前到后。一组排在它最前面的部件那里，成员紧跟其后。空的组排在最上面。

### 编号

编号就是不含扩展名的文件名。

- `draft-<来源>`：对只读场景的修改，每个场景最多一份。“无”的来源是 `blank`。
- `my-<来源>-<六位十六进制>`：自己保存的，直接改。
- 其他：内置的或别人的，只读。

草稿的编号只在本机有意义，打进外观包时换成 `my-` 开头的。

### 操作

用 `edit` 批量编辑场景。`ops` 是按顺序执行的操作数组。任一步骤失败，整批操作均不生效。以下示例为面板添加玻璃效果并关闭折射。

```json
[
  {"op": "effect", "slot": "panel", "name": "glass", "on": true},
  {"op": "slot.glass", "slot": "panel", "key": "bend", "value": 0}
]
```

- `slot` 指定底板，可选 `panel`、`item`、`header`、`selected`、`base`（实体边框）或 `pager`（翻页箭头）。
- `part` 为 `[种类, 索引]`。种类为 1（灯光）、2（模型）、3（光环）、4（光斑）、5（贴图）或 6（粒子）。各类索引均从 0 开始。
- 用 `show` 的 `view="layers"` 查询当前图层。`parts` 列出部件信息，`kind` 和 `index` 组成 `part`。`layers` 从前到后排列，包含候选框 `[0, 0]`，不含灯光。候选框只用于定位，不能作为 `part` 编辑。

| 操作 | 参数 |
| --- | --- |
| `part.set` | `part`、`key`、`value`；`null` 或 `false` 即删掉这个键 |
| `part.set_item` | `part`、`key`、`index`、`value`、`defaults` |
| `part.put`、`slot.put`、`scene.put` | `part`；`slot`；无。另加 `path`（一到四个键，由外到里）、`value`，`null` 即删掉。改数组里的一个数时再给 `index`、`defaults`。只收通用属性：部件的 `anchor`、`when`、`selected`、`ease`、`follow`、`on`、`route`、`stretch`、`states`、`next`（`states` 和 `next` 分别写入完整数组。`route` 和 `stretch` 仅适用于模型和贴图），模型自己的 `squash`、`bend`、`perspective`、`refract`、`texture`，贴图自己的 `unit`、`fps`、`palette`、`rows`、`frames`，粒子除 `name`、`hidden`、`z` 外的全部键，底板的 `surface`，场景的 `pixelate`、`hdr` |
| `part.move` | `part`、`x`、`y`、`w`、`h`，另可加 `snap`：离正中不到这么远时吸附过去，默认 3 |
| `part.center` | `part`、`axis` |
| `part.depth` | `part`、`value`：前后位置，灯光没有 |
| `part.arrange` | `part`、`to`（`front`、`forward`、`backward`、`back`）：置顶、上移、下移、置底 |
| `part.place` | `part`、`row`：移动到 `layers` 中的目标行，从 0 开始，0 表示最前方 |
| `part.group` | `part`、`group`：归到这一组，没有时新建，空字符串为移出。另给 `near`（`[种类, 索引]`，候选框为 `[0, 0]`）和 `side`（`front`、`back`）时，顺带挪到它前面或后面。灯光只归类 |
| `group.add`、`group.rename`、`group.remove` | `group`；`group`、`to`；`group`、`parts`（`true` 为连部件一起删，省略时只解散）。分组只用来收纳，不影响画面 |
| `part.animate` | `part`、`group`（`pulse`、`motion`）、`on` |
| `part.animate_number` | `part`、`group`、`key`、`value`、`index` |
| `part.light`、`part.light_color`、`part.light_number`、`part.light_pulse`、`part.light_pulse_number` | 模型和光环自带的灯：`part`、`on`；`color`；`key`、`value`；`on`；`key`、`value` |
| `part.add`、`part.add_model` | `kind`，粒子可再给 `preset`（默认 `sparks`）；`file`、`name`、`refract`（`true` 即启用透光，模型文件里有透光材质时写上）、`texture`（`true` 即使用贴图，模型文件带贴图时必须写上） |
| `part.preset` | `part`、`preset`：粒子换成一组现成的参数，`sparks`（火花）、`stardust`（星屑）、`bubbles`（气泡）、`snow`（飘雪）、`petals`（花瓣）。名字、前后、显示时机和种子不变 |
| `part.duplicate`、`part.delete` | `part`、`suffix`；`part` |
| `main_light` | `name`。已经有灯时不动 |
| `effect` | `slot`、`name`（`glow`、`gradient`、`texture`、`reflect`、`outline`、`shadow`、`scanlines`、`noise`、`sweep`，实体边框以外还有 `glass`，选中项还有 `lift`）、`on`。加上或移除一种效果。改强度的操作带 `keep` 时，调到 0 也保留 |
| `slot.enable`、`slot.number`、`slot.chamfer`、`slot.pager`、`slot.side` | `slot`、`on`；`key`、`value`；`on`；`on`（仅 `base`，右边框把箭头包进去）；`index`（上、右、下、左）、`value`（仅 `base`） |
| `slot.glass`、`slot.glass_color` | 罩在文字前面的玻璃：`slot`、`key`（`thickness`、`bend`、`dispersion`、`shine`、`soft`、`tint`）、`value`；`slot`、`color`。先用 `effect` 加上 |
| `slot.fill` | `slot`（只能是 `base`）、`on`。边框填满候选卡片之间的缝 |
| `slot.corner` | `slot`（只能是 `base`）、`value`。边框外沿的圆角或切角，负数为自动 |
| `slot.align`、`outline.align` | `slot`、`value`（`inside`、`center`、`outside`）。描边方式，前者用于实体边框 |
| `outline.width`、`outline.number`、`outline.color`、`outline.middle`、`outline.ramp` | `slot`、`value`；`key`、`value`；`end`、`color`；`colors`；`colors`、`stops`（整个换掉，`stops` 省略时均匀排开） |
| `material.ramp` | `slot`、`colors`、`stops`；填充的颜色整个换掉，一种颜色即纯色 |
| `slot.shadow`、`slot.shadow_number`、`slot.shadow_color` | `slot`、`on`（投影自己指定，不看灯光）；`key`（`opacity`、`blur`、`spread`、`x`、`y`）、`value`；`color` |
| `outline.segmented`、`outline.segment`、`outline.round`、`outline.left_bar` | `slot`、`on`；`group`、`index`、`value`；`on`；无 |
| `material.number`、`material.color` | `slot`、`key`、`value`；`color` |
| `material.glow`、`material.glow_color` | `slot`、`value`；`color` |
| `material.gradient`、`material.gradient_color`、`material.gradient_angle` | `slot`、`on`、`color`；`color`；`value` |
| `material.map` | 给底板铺贴图：`slot`、`file`（带贴图的 `.glb`，空字符串即去掉），另可给 `size`、`offset`、`relief`。第一次铺上时底色改为白色，并去掉渐变，之后用 `material.color` 染色 |
| `files.rename` | `from`、`to`：把模型和底板贴图引用的文件名换掉。用到的文件名见 `show` 里的 `files` |
| `material.lit`、`part.lit` | 受不受光：`slot`、`on`；`part`（仅模型）、`on` |
| `material.dots_color` | `slot`、`color`。纹理的颜色，空字符串为不着色 |
| `material.dots`、`material.texture`、`material.texture_layer`、`material.dots_number` | `slot`、`on`；`shape`（`none`、`dot`、`square`、`hex`）；`layer`（`back`、`front`）；`key`、`value` |
| `name`、`template`、`ambient`、`ambient_color`、`glare`、`layout`、`text_color` | 整个场景：`name`；`template`；`value`；`color`；`value`；`key`、`value`；`key`、`color` |
| `contact`、`environment`、`environment_color` | 接触阴影：`value`。环境反射：`key`（`intensity`、`turn`、`size`、`soft`）、`value`，强度调到 0 即移除；`key`（`sky`、`ground`、`window`）、`color`，空字符串为跟随主题自己的光 |
| `select.style`、`select.feel`、`select.number`、`select.pulse`、`select.tremor` | 换选动效：`style`；`feel`；其余为 `key`、`value`。`tremor` 是选中后的微颤：`amount`（pt）、`flicker`、`rate` |
| `pour.number` | 像素装置换选时药液的动法：`key`、`value`。仅适用于像素装置 |
