# 码表方案

五笔、仓颉、郑码这类按码表打的方案。核心只有一个通用的码表引擎，方案全是数据，新增方案不用改代码。

## 新增一个方案

在本目录（随安装包分发）或用户目录的 `tables/`（自己用）放两个文件，设置里就会多出这个方案：

| 文件 | 内容 |
|---|---|
| `<标识>.schema.yaml` | 名称与上屏规则 |
| `<词典>.dict.yaml` | 码表，以及造词的取码规则（`encoder`） |
| `<拆字>.txt` | 可选。每行“字<Tab>字根”，用拼音反查时显示 |

格式与 [Rime](https://rime.im) 相同，现成的 Rime 码表方案一般可以直接放进来。

## 读取的设置

其余设置忽略，标点、快捷键、每页候选数等沿用拼音的。

| 设置 | 作用 |
|---|---|
| `schema/name` | 显示的名称 |
| `speller/alphabet`、`speller/initials` | 编码用到的键、能作第一码的键。大写字母忽略，留给英文和输入工具 |
| `speller/max_code_length` | 最长几码。打满后再按一键，先上屏选中的字（顶字） |
| `speller/auto_select` | 候选唯一时自动上屏。默认要打满最长码 |
| `speller/auto_select_pattern` | 自动上屏限于符合这条正则的编码 |
| `speller/auto_clear` | 没有候选时丢掉编码：`auto` 立即，`manual` 再按一键时，`max_length` 打满后再按一键时 |
| `translator/dictionary` | 词典名 |
| `translator/enable_completion` | 列出没打完的字词，默认开 |
| `reverse_lookup/prefix` | 引导拼音的键（单个字符），候选后面显示编码。用当前的拼音词库，不看方案里写的词典 |
| `suzu/parts` | 拆字文件的名字，不带 `.txt` |

词典读 `columns`、`sort`、`import_tables` 和 `encoder`。没有 `encoder` 的方案不会自动造词。

## 来源

| 方案 | 来源 | 许可 |
|---|---|---|
| 五笔 86 | 极点五笔 [rime-wubi86-jidian](https://github.com/KyleBing/rime-wubi86-jidian)，改动见文件开头 | MIT |
| 五笔 86 的补字（`wubi86_rare.dict.yaml`） | [rime-wubi](https://github.com/rime/rime-wubi) | LGPL-3.0 |
| 五笔 86 的拆字（`wubi86_parts.txt`） | 由 [cjkvi-ids](https://github.com/cjkvi/cjkvi-ids)（源自 CHISE）的汉字结构推出 | GPL-2.0-or-later |
