# EzEQ

**Windows 上的系统级参数均衡器界面 —— 一个能直接拖曲线的 Equalizer APO 前端。**

> 当前版本 **0.2.9** · Windows 10/11 x64 · 需要 [Equalizer APO](https://sourceforge.net/projects/equalizerapo/) 1.4.x

EzEQ 自己**不处理音频**。它把曲线变成 Equalizer APO 的配置文件，由 APO 在系统音频端点里完成滤波；EzEQ 只负责“看得见、拖得动、切得快”的那一层。因此它既能覆盖**所有系统声音**（音乐、视频、游戏、直播、会议），又保持 APO 原有的低延迟。

![EzEQ 主界面：17 个频段、动态段选中时的浮岛面板](docs/screenshot.png)

---

## 为什么是 EzEQ

Windows 上“低延迟 + 全系统生效”这件事，Equalizer APO 已经做对了；它最弱的一环是界面——Editor 是一列数字加一张静态图，不是能直接拖的曲线。EzEQ 把这一层补上：

- **系统级**：不是 DAW 插件，不挑播放器；装一次，所有声音都过同一条曲线。
- **0 采样音频延迟**：IIR 最小相位，APO 的滤波链不额外加采样（WASAPI/系统缓冲另计）；参数生效是 APO 整份重载，实测 5.7–6.2 ms，拖动时限速约 14 Hz。
- **画出的曲线 = 实际系数**：绘制和写配置共用同一份 `Biquad[]`，不存在“图对、声不对”的第二套实现。
- **24 段 / 8 形状 / 6–96 dB/oct**：奇数阶（6/18/36）也能发，因为直接下发原始 IIR 系数，不依赖 APO 内建类型。
- **动态 EQ**：最多 24 段逐段可开；每段自身 2 秒参考包络，阈值以“本段平时”为 −24，一个阈值服务全频段；曲线上的范围手柄、行程带、实时小圆点和 THR 双条都能看见它在怎么动。
- **现场工作流**：A/B/C 三槽落盘、预设就在 exe 旁可随文件夹带走、按住试听、单实例发布版。
- **三种视图**：完整 / 沉浸（隐藏浮岛与动态面板）/ 极简（只剩控制条，并停掉频谱采集）。三个按钮在控制条左侧，激活的会点亮，悬浮有说明；视图是偏好，存 `EzEQ.ini`，不随预设走。
- **轻**：约 490 KB，C++/Win32/GDI+，零第三方库；1135×665、动态段 + 音乐 + 频谱约 2% 单核，空闲 0.2%。

## 设计亮点

| 亮点 | 具体做法 | 带来的结果 |
|---|---|---|
| 只有一份真相 | UI 画曲线和 `EzEQ.txt` 发射器读同一个 `Biquad[]` | “图不对声”在结构上不可能发生 |
| 原始系数，不用内建类型 | 所有滤波器发 `Filter: ON IIR ... Coefficients` | 6/18/36 dB/oct、带 Q 的搁架、96 dB/oct 都能精确表达 |
| 96 dB/oct 用 8 个 biquad | Butterworth 低通经带通变换的陡 bell | 比旧双架法的 16 个少一半，峰值精确、半增益宽度不随斜率变 |
| 自身参考动态检波 | 每段自己的 2 s 包络做参考，阈值 −24 = 本段平时 | 跨 60 Hz–3.3 kHz 各段 p50 散布 1.07 dB；绝对阈值是 17.92 dB |
| 动态段 = 节点 + 行程 | 静态 base IIR + VST 行程，静止时就是曲线上的节点 | 曲线与声音在静止位置对齐；触发到底 = 节点 + 范围 |
| 单实例发布版 | `Local\EzEQ.SingleInstance`，第二份前置已有窗口后退出 | 两份 EzEQ 不会互相覆盖配置/状态/窗口几何/日志 |
| 不重绘就不耗电 | 定时器按状态自适应（10/33/100/250 ms），只在画面真的变时工作 | 播放 + 频谱从 20% 降到约 1%，空闲 0.2% |

## 适合谁

| 用户 | 典型场景 | 为什么用 EzEQ |
|---|---|---|
| **Windows 耳机 / IEM 用户** | 系统全局听歌、看电影、打游戏 | 一次调好，所有播放器生效；不依赖 DAW |
| **DJ / 小型现场** | 笔记本接 USB 声卡/耳机，需要低延迟、快速切曲线 | 0 采样 IIR、A/B/C 三槽、预设随文件夹带走 |
| **主播 / 录屏 / 会议** | 系统声音统一音色，不想每个软件单独调 | APO 端点级生效，切换软件不用重设 |
| **现有 Equalizer APO 用户** | 已经用 APO，但嫌 Editor 不好拖 | 直接拖曲线、滚轮跟随指针、动态段可视化 |
| **低功耗/小体积偏好者** | 笔记本、长时间挂机 | 490 KB、零依赖、空闲 0.2% 单核 |

**不适合**：需要线性相位、过采样、外部侧链、W-Band/并行多段压缩、宿主自动化的母带/混音工作流；macOS/Linux；不想安装 Equalizer APO 的用户。EzEQ 的定位是“系统级、低延迟、现场优先的 24 段 EQ”，不是“功能最全的混音插件”。

## 功能一览

- **参数 EQ**：24 段，8 形状（Bell、Low/High Shelf、Low/High Cut、Notch、Band Pass、Tilt），频率 20 Hz–20 kHz，增益图 ±20 dB，Q 0.025–40，斜率 6/12/18/24/36/48/96 dB/oct。
- **动态 EQ**：逐段开关，范围手柄 + 行程带 + 实时曲线 + 小圆点；THR 电平/增益双条；Attack 0.5–100 ms、Release 20–2000 ms、Ratio 0–1 dB/dB；阈值 −80…0（−24 = 本段平时）。
- **交互**：拖点改频率/增益、滚轮跟随指针、双击加点、Shift 微调、右键菜单、形式/斜率下拉、浮岛式控制面板。
- **试听**：按住耳机键在完整链末尾追加一段独奏 biquad，松开写回；Tilt/关电源的段明确不可用。
- **预设与槽位**：A/B/C 三槽落盘；`presets\<name>.fzeq` 就在 exe 旁，整个文件夹可复制到另一台机器。
- **显示**：曲线 + 频谱（默认渲染端点 loopback，96 kHz）；峰值/削波提示；输出增益。
- **视图**：完整 / 沉浸 / 极简三档，单选切换，激活点亮、悬浮说明；极简模式只留控制条并停止 loopback 采集，是本程序最省电的状态。
- **发布版单实例**：默认只允许一个进程；开发用 `EzEQ.exe --multi`。

## 快速开始

### 用发布包

1. 安装 Equalizer APO（安装时勾选你的播放设备）。
2. 解压 `EzEQ-0.2.9-win64.zip` 到任意目录（包内有 `EzEQ.exe`、`EzDynVST.dll`、`install.cmd`、`uninstall.cmd`、`README.txt`、`tools\ezeq_setup.ps1`）。
3. 运行 `install.cmd`，或 `powershell -File tools\ezeq_setup.ps1 install`。
4. 运行 `EzEQ.exe`，拖曲线即可；它会把 `EzEQ.txt` 写到 APO 的 `config` 目录。

> 动态段需要 `EzDynVST.dll` 与 `EzEQ.exe` 同目录；发布包已包含，不要只拷 exe。

### 从源码构建

需要 Windows 10/11 x64、Visual Studio 的 C++ 工具链（MSVC + Windows SDK）、PowerShell 5.1。

```powershell
# 主程序 + DSP 自检
powershell -File tools\build.ps1

# 动态 EQ 的 VST2 插件
powershell -File tools\dyn-eq\build-dyn.ps1 -Only EzDynVST

# 打包（需要 build\EzEQ.exe 与 build\EzDynVST.dll）
powershell -File tools\make_package.ps1 -ExePath build\EzEQ.exe
```

产物在 `build\`（`EzEQ.exe`、`EzDynVST.dll`）和 `dist\`（zip）。`tools\build.ps1` 默认会跑 `ez_verify`；当前 210 项全过、最差 0.0000 dB。

## 架构一句话

```
编辑曲线 → State → ez_apo.h 生成 IIR/VSTPlugin 行 → 原子写 EzEQ.txt
                                                   ↓
                                     Equalizer APO 重载（5.7–6.2 ms）
                                                   ↓
                                           系统音频端点
```

- `src\ez_biquad.h`：零依赖的 RBJ 系数设计与级联（含斜率档位）。
- `src\ez_model.h`：State / Band / 无锁快照。
- `src\ez_apo.h`：State → APO 配置文本（IIR 原始系数 + 动态段 VSTPlugin 行）。
- `src\ez_ui.cpp`：GDI+ 曲线、旋钮、预设、浮岛、频谱、按住试听。
- `src\ez_host.cpp`：`wWinMain`、DPI、WASAPI 采样率、状态持久化、单实例。
- `tools\dyn-eq\`：`EzDynVST.dll`（VST2）与 `ez_dyn.h` 动态段 DSP；`src\ez_dyn_law.h` / `ez_dyn_params.h` 是插件与编辑器共用的律/参数映射。

更细的组件、数据流和测试见 [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)；APO 滤波器语法契约与逐类型实测见 [`docs/FILTER-GRAMMAR.md`](docs/FILTER-GRAMMAR.md)。历史工程日志与 0.2.4 时代审计在 [`docs/history/`](docs/history/)（已脱敏，数字属于记录当时）。

## 项目状态

- **0.2.9**：修掉「部分机型暂停/停止播放后频谱不复位」（分析器保留一窗历史，判据因此恒真，设备停止送包时每帧重跑同一段旧样本）；新增完整 / 沉浸 / 极简三种视图（极简停掉 loopback 采集，实测 0.03–0.23% 单核、内存减半；沉浸与完整同量级——复测三轮中位数 1.67% vs 1.71%，差 0.04 点，因为浮岛只是两张缓存位图加一条动态条，省的是绘制不是采集）；新增全局 Bypass 开关（开启后配置文件只剩注释：不发滤波器、不发输出增益、不发 Device、不发 VSTPlugin，等于这一层不存在；旁路是层属性而不是曲线属性，切槽与载预设都改不动它，存预设时被剥掉；开关上的圆点是 live 指示，绿=在音频路径里、红=不在）；点字标把窗口置顶（字标点亮为琥珀色，状态存 EzEQ.ini，下拉列表与「另存为」对话框跟着置顶）；最小窗口宽度 660 → 780（视图按钮 126 px + Bypass 开关 90 px 都从标签的宽度里出，780 时每个标签 44 px）。空闲与播放时的占用与 0.2.8 同量级。
- **0.2.8**：拖动这条路上的四处修复——拖动期由鼠标消息驱动同一个 tick（原来 `WM_TIMER` 被绘制饿死，整个手势 0 帧分析/0 次写盘）；动态段计量器只在结构变化时重新认领（原来拖动中每秒被重置 30–60 次，动态等于失效）；曲线缓存层改成 epoch 不变量，猛拖后主曲线不再落后于点位；点位优先于动态行程柄的命中（两圈重叠 6 px）。平时行为与占用不变。
- **0.2.7**：按住试听、色带污染修复、旋钮列 132→112、发布包补 `EzDynVST.dll`；同日重打包补完动态 EQ 四项（每实例 VST、base 增益、旧阈值迁移、prime 启动修正）与发布版单实例。
- **已知边界**：动态段下侧阈值/ratio 字段在律里但 UI 未暴露；每段 L/R/M/S 路由、撤销/多选/复制粘贴尚未做；无外部侧链、W-Band/并行、过采样/线性相位、宿主自动化。
- **平台**：Windows 10/11 x64；APO 1.4.x（VST2 动态段）。
- **体积/性能**：约 490 KB；1135×665、动态段 + 音乐 + 频谱约 2% 单核，空闲 0.2%。

## 参考与致谢

- [Equalizer APO](https://sourceforge.net/projects/equalizerapo/)：音频链路与配置宿主；没有它就没有 EzEQ。
- Robert Bristow-Johnson 的 Audio EQ Cookbook：`ez_biquad.h` 的系数公式来源。
- TDR Nova、FabFilter Pro-Q、EQuart：交互与动态 EQ 的设计参照；本项目没有复制它们的代码。动态律的对照结论只用于验证数学，不构成代码复用。

## 许可

EzEQ is free software: you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation, either version 3
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with this program.
If not, see <https://www.gnu.org/licenses/>.

Copyright (C) 2026 pNew666.

源码仓库：<https://github.com/pNew666/EzEQ>。完整许可证文本见 [`LICENSE`](LICENSE)。简单说：可以自由使用、修改、分发；但**分发衍生作品时必须按 GPL-3.0 开放对应源码**，且不提供担保。动态段依赖的 Equalizer APO 是独立程序，不在本仓库内，按它自己的许可证分发。

## English summary

EzEQ is a Windows front end for Equalizer APO: a draggable, 24-band parametric EQ with dynamic bands, A/B/C slots and portable presets, while the audio stays in Equalizer APO (zero added samples, system-wide). It is not a DAW plugin; it targets system-wide listening, DJ/live and low-power setups rather than linear-phase/oversampling mastering workflows. See `docs/ARCHITECTURE.md` for the signal-flow and `docs/FILTER-GRAMMAR.md` for the measured APO filter contract.

