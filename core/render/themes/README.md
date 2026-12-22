# 场景主题

每个 `.json` 文件是一份主题。渲染器只处理形状、模型、材质和光源，代码中不得出现主题名。新增主题只需新增数据。

- **面板和选中框**：尺寸随文字变化，由布局器给出矩形，主题指定材质和形状。
- **装饰**：在外部工具中建模，导出为 `.glb`，放在主题文件旁边。

长度单位为 dp，角度单位为度，颜色格式为 `#RRGGBB`。未知键、越界数值和缺失的引用都会报错，并指明位置。

| 键 | 内容 |
|---|---|
| `materials.<名称>` | `base`（必填）、`opacity`、`roughness`（0 光滑，1 漫射）、`thickness`（0–40）、`grain`（磨砂或纸纹）、`emission`（`color`、`intensity`） |
| `slots.panel`、`slots.item`、`slots.selected` | `material`（必填）、`shape`（`rounded` 或 `chamfer`）、`elevation`（决定投影）。`item` 仅在卡片模板中生效 |
| `lights[]`（最多 4 盏） | `anchor`（`panel` 或 `selected`）、`position`（`[u, v, 高度]`，u、v 为锚点矩形内的比例）、`size`、`color`、`intensity`、`motion`（`amplitude`、`period` 秒） |
| `models[]`（最多 8 个） | `file`、`anchor`、`position`（`[u, v]`）、`size`（直径）、`rotation`、`spin`（度/秒）、`layer`（`front` 或 `back`） |
| `ambient` | `color`、`intensity` |
| `glare` | 泛光强度，0–1 |
| `text` | `text`、`selected`、`preedit`、`label`、`comment`、`marker`、`badge` 的颜色 |

带 `emission` 的表面会自动照亮周围，无需另外配置光晕。

## 模型要求

支持 glTF 2.0 二进制文件（`.glb`）中的三角网格、节点变换、底色、粗糙度和自发光。文件不超过 8 MB，顶点不超过 20000 个，索引不超过 60000 个。

不支持贴图、骨骼、动画和压缩扩展。贴图、骨骼和压缩扩展会报错，动画会被忽略。金属度目前也会被忽略。模型不产生投影。

## 预览

```
suzu_render_headless --theme core/render/themes/frosted_glass.json --dpi 2 --out out.png
```
