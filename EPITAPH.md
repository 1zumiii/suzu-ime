<div align="center">

# 墓志铭

*谨纪念那些曾支撑 Suzu 前行，却未能陪伴它抵达未来的组件。*

IN MEMORIAM

---

### 🪦 Lua

<sub>曾经的候选处理层 · 1.3.0 退役</sub>

旧月落键间<br>一朝原生破樊笼<br>从此不相逢

**退役原因**：每次按键都要先等脚本处理完候选，拖慢出词。改用 C++ 后，Android 普通按键的处理耗时中位数由 11.2 ms 降至 5.9 ms。

---

### 🪦 librime

<sub>曾经的输入引擎 · 3.0.0 退役</sub>

昔日借君舟<br>今朝自渡千重浪<br>空舟泊旧岸

**退役原因**：限制了模型的上限。模型只能在它给出的候选上重排和补充，拼音稍有打错就容易无词可选。多打一个键时，正确答案进入首页的比例仅为 20.5%，换用自研引擎后为 92.8%。[对照数据](docs/retired/librime.md)

---

### 🪦 万象语法模型

<sub>398 MB 的旧日荣光 · 3.2.0 退役</sub>

万象藏千言<br>双星既出照长夜<br>旧卷无人翻

**退役原因**：占用 398 MB，约为默认模型组合的四倍。在默认组合之外再启用它，聊天整句的首选准确率仅由 82.3% 升至 83.3%，日常输入和困难长句均未见提升。[消融数据](docs/retired/wanxiang-grammar.md)

---

### 🪦 局域网同步

<sub>曾经的跨设备通信方式 · 3.0.0 退役</sub>

昔日守端口<br>蓝牙无声渡千词<br>城门不复开

**退役原因**：设备必须处于同一网络，代理和虚拟网卡可能使连接中断，Windows 还需放行防火墙。改用蓝牙后不再受这些限制。

---

### 🦙 Project Epitaph

<sub>此处预留，尚未入住。</sub>

---

感谢 [Lua](https://www.lua.org)、[librime](https://github.com/rime/librime) 与[万象](https://github.com/amzxyz/rime-wanxiang-data)的作者和贡献者。<br>完整署名见 [NOTICE.md](NOTICE.md)。

</div>
