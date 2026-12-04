# 历史工程日志（PORT-LOG，脱敏）

> 这是 EzEQ 开发期的移植/调试日志，保留每个 bug 的根因、实测数字与失败路径。
> 本机绝对路径、账号名与内部工具名已替换为占位符；与 EzEQ 无关的内部工具排障段已删除。
> 数字属于当时版本，当前行为以 README / CHANGELOG / docs 为准。

# EzEQ 移植日志

按时间顺序记录把 `foo_ezeq` 的核心搬到 EzEQ.exe 的过程。**每条结论都带实测证据。** 发现并修掉的每个 bug 都记下来，包括我自己工具链里的 —— 那些最容易在下一次浪费半天。

---

## 阶段 0：搬运零 SDK 核心（2026-10-14）

### 做了什么

从 `<foo_ezeq>\` 搬三个文件到 `src\`，**逐字节哈希校验**：

| 文件 | 哈希（前16位） | 依赖 |
|---|---|---|
| `ez_biquad.h` | `4254360B7C2ACC0C` | 仅 `<cmath>` `<cstdint>` |
| `ez_model.h` | `A8A1AB6458EE7DCB` | `ez_biquad.h` + `<atomic>` `<cstdint>` `<cstddef>` `<cstring>` |
| `test\ez_verify.cpp` | `0DEB7BCFF4E30E65` | 上述二者 + 标准库 |

三个都是 **零 foobar2000 SDK**，`#include` 清单就是全部证据。目录布局必须保持（`ez_verify.cpp` 用 `../ez_biquad.h`）。

**注意命名空间：核心全部在 `namespace ezeq` 里**（`ez_biquad.h:7`）。

### 结果

```
passed 104, failed 0; worst curve-vs-output error 0.0000 dB
```

自检里两条直接对应需求的硬数据：

- **零延迟**：`impulse sample 0 = 1.043953` —— 块处理 EQ 在这个位置输出 0。这是"延迟要低"在 DSP 层的证明。
- **交付陡峭度**：6→5.83 / 12→12.03 / 18→17.66 / 24→24.08 / 36→36.13 / 48→48.17 dB/oct。档位是真实兑现的。

**已知成本**：24 点 1600 px 宽重绘 **2573.8 µs**（占 60 fps 预算 15%）。

**编译器**：MSVC 19.50.35730（VS 18 Professional）。构建脚本用 `vswhere` 定位 `vcvars64.bat`，不写死路径。

**踩过的坑**：MSVC 不加 `/Zc:__cplusplus` 时 `__cplusplus` 永远报 `199711`（C++98 的值），会静默改变头文件里的条件分支。已加进 `build.ps1`。

---

## 发射契约的确定

### 为什么不用内建滤波器类型

原计划发 `PK`/`LP`/`HP`/`LS`/`HS`。实测后发现两处硬伤：

1. **Equalizer APO 没有一阶 LP/HP。** `HP Fc 1000 Hz` 当二阶验 PASS 0.112 dB，当一阶验 FAIL 2.754 dB。DLL 的 RTTI 里只有 `BiQuadFilterFactory`，没有任何一阶滤波器类。**⇒ 奇数阶切分（6/18/36 dB/oct）无从表达。**
2. **搁架带 `Q` 时不是 RBJ 搁架。** `+6 dB @ 2000 Hz` 在 Fc 处实测：无 Q 是 3.017 dB，Q=0.707/2.0/0.5 都是 ~3.99 dB。而 RBJ 搁架在 Fc 处**恒为半个搁架量且与 Q 无关**（3.000）。**任何 Q 都补不出这个差** —— 所以 Butterworth Q 级联下发不了，24/48 dB/oct 搁架也做不出来。

发现 `config\iir_lowpass.txt` 里的原始系数语法后，两条约束同时消失。

### 决定：数值系数，不用 `Eval:` 符号形式

`Eval:` 符号形式实测可用，与数值系数只差 **0.0024 dB**（A/B 比两次渲染），且解析开销无差别（5.90 vs 5.95 ms）。**但仍然不采用它。**

理由：符号形式要求把 `designSections` 的公式用字符串再写一遍 —— **那就是制造第二份真相**，而整个架构的价值恰恰在于"只有一组数"。代价是需要 EzEQ 自己查设备采样率（WASAPI），但那是很短的代码，而且采样率变化本来就该被侦测和记日志。

**符号形式留作无采样率信息时的退路，不进默认路径。**

### 系数顺序陷阱

**Equalizer APO 把分子叫 `a`、分母叫 `b`，与 RBJ 相反。** 行格式 `a0 a1 .. aN b0 b1 .. bN`。`Biquad` 是已归一化形式（隐式 `a0=1`），所以二阶节写成 `b0 b1 b2 1 a1 a2`。**写反了不报错，只是滤波器变成另一个东西。**

已实测确认：`IIR Order 2` 下发 RBJ PK 与内建 `PK` 在 1 kHz 处同为 11.977 dB，一致到 0.020 dB。

---

## 阶段 1：序列化器

`src\ez_apo.h`（零 SDK，只用 `<string>`）+ `src\test\ez_emit.cpp`。

### 关键设计：同时输出配置和"UI 会画的那条曲线"

`ez_emit` 写两份文件：

1. 给 Equalizer APO 的 `IIR` 滤波器行 —— **实际出声的东西**；
2. 期望曲线 CSV —— 由 `Biquad::magDb()` 从**同一组系数**算出，**即 UI 画出来的那条线**。

验证时比对的是 **实测音频 vs UI 曲线**。**故意不用"发射出的文本自己描述自己"这种自指检查** —— 系数顺序写反了，自指检查会欣然同意自己。只有拿音频去比画出来的曲线才能抓到那类错误。

### 自动余量

`apoAutoHeadroomDb()` 在 20 Hz–20 kHz 上按 1/24 倍频程扫出复合最大提升，写成负的 `Preamp:`。Equalizer APO 从不自己衰减，+12 dB 的 bell 会直接削波。

---

## 移植过程中发现并修掉的 bug

### 1. 命名空间错位（编译期，立刻发现）
`ez_apo.h` 最初写成 `namespace ez`，而核心在 `namespace ezeq` —— 于是 `Biquad` 在作用域外，级联报错几十条。已对齐。

### 2. 预设点数超过 `MAX_BANDS`（自己抓到的）
`MAX_BANDS = 24`，而"所有形状 × 所有斜率"是 **26 点**。第一版会**静默丢掉尾部**。
修法：`setBand` 计数放置尝试（`g_attempted`），程序把 `placed / attempted` 打出来，不等就 `RESULT: FAIL`。
预设按形状拆成 `bell` / `cuts` / `shelves` / `mixed` / `flat` 五套，各自装得下。

### 3. 期望曲线漏了 Preamp（会让验证必然失败）
自动余量算出 `Preamp: -5.703 dB` 作用在 WET 上，而期望曲线没有它 —— 两者会差一个常数，**看起来像发射器错了整整一个余量**。期望曲线现在把 `Preamp` 算进去，因为它必须描述那个文件做的**全部**事情。

### 4. `measure_transfer.py` 参数解析顺序依赖（症状指向完全错误的地方）
原来是一串 `if args[0].startswith(...)`。`--expect=` 排在 `--filterfile=` 前面时，**后者被整个跳过**，`args` 变成 `["--filterfile=..."]`，滤波器列表为空，报出 **"no enabled filters found"** —— 这个症状完全指不到参数解析上。已改成顺序无关的循环。

### 5. 行内注释被当成系数
发射器给每行加 `# band N`（可读性），Equalizer APO 当注释，**我的解析器却把词数算进系数里**，报 "IIR Order 2 needs 6 coefficients, got 9"。已在解析前剥掉 `#` 之后的内容。

### 6. 30 Hz 顽固偏差（激励覆盖范围问题，不是滤波器问题）
默认回归里**每组滤波器都在 30 Hz 报 +0.247 dB**，加了 Low Cut 后涨到 +0.763。

根因：2 秒窗口下 `df = 0.5 Hz`，而 **30 Hz 处的 1/12 倍频程带宽只有 0.87 Hz —— 不到 2 个 FFT bin**，带平均在这里没有意义。

修法：**给更多数据，不是少判几段** —— 激励时长默认 2 s 改成 **6 s**，`df` 降到 0.167 Hz。30 Hz 假象消失（`mixed` 的最差点从 30 Hz 移到 3107 Hz），默认回归从 0.247 改善到 **0.160 dB**。

### 7. 深陷波假失败（判定口径问题）
`mixed` 里 Q=4 @ 3200 Hz 的陷波报出 +0.980 dB 失败。逐点摊开后证据极其干净：

| 频率 | delta | 湿信号相对电平 |
|---|---|---|
| 3034 | +0.090 | −33.8 |
| 3083 | +0.152 | −35.2 |
| 3132 | +1.102 | **−42.1** |
| 3182 | +1.209 | **−47.0** |
| 3390 | +0.094 | −34.8 |

**偏差完全跟随湿信号电平，与滤波器参数无关，信号一恢复就归零** —— 陷波把信号挖掉后 `Y/X` 只剩激励自身的泄漏。

**原来的判定阈值看的是滤波器自身增益（`H < -45`），而 Q=4 陷波在 1/12 倍频程带平均下只读到 −25 dB，阈值永远不触发，于是那个洞被拿去判定了。**

修法：改看**实际到达分析器的电平** `wet = dry + H`，阈值 **−35 dB**（取自实测污染起点）。这不隐藏真错误：低通在 −34 dB 处实测仍准确到 0.06 dB，值得判的全留在里面。

### 8. 我诊断脚本自己的 bug（看起来像 13 dB 的发射器错误）
`_diag.py` 把期望曲线**直接插值**，而 `measure_transfer.py` 对期望**也做了 1/12 倍频程带平均**。深陷波里"带平均"比"点值"浅得多 —— 拿平均后的实测去比未平均的期望，**在 3182 Hz 处造出 +13.097 dB 的假偏差**。

两边统一口径后，同一位置的偏差是 +1.322 dB，**性质和量级完全不同**。

**教训：比对的两侧必须经过完全相同的处理。** 差一步，误差就从 1 dB 变成 13 dB，而且方向看起来很合理。

---

## 验证架构

`tools\verify_all.ps1` 一条命令跑完三层，写一份自查日志到 `LOG\verify-all-<时间戳>.log`：

| 层 | 问的问题 | 当前结果 |
|---|---|---|
| `ez_verify` | `designSections()` 算出的系数，其响应**是不是我们想画的那条曲线**？ | **104 项全过，0.0000 dB** |
| 发射矩阵 | Equalizer APO 拿到我们发的文本，**在音频里产生的还是那条曲线吗**？ | **5/5 通过** |

**两层回答不同的问题，互不蕴含。** 第一层全绿说明设计对，第二层全绿说明下发对；合起来才闭合"从鼠标到声音"这条链。

发射矩阵实测：

| 预设 | 最差带偏差 | 内容 |
|---|---|---|
| `bell` | **0.037 dB** | 全部 6 档 Bell 斜率 |
| `cuts` | **0.205 dB** | 全部 12 档切分斜率，**含奇数阶（一阶节）** |
| `shelves` | **0.138 dB** | 全部搁架斜率 + Tilt + Notch + BandPass |
| `mixed` | **0.320 dB** | 9 点真实风格预设 |
| `flat` | **0.000 dB** | 只有 Preamp，无滤波器 |

**每次都校验用户 `config.txt` 的哈希，结束时报告是否逐字节未变。**

---

## 已知限制

- **奇数阶切分依赖 `IIR Order 1`。** 实测可用（Fc 处 −3.015 dB），但这是 Equalizer APO 未在 `demo.txt` 里列出的用法。已在 `cuts` 预设里覆盖。
- **采样率变化尚未处理。** 目前 `ez_emit` 假定 48000 Hz。EzEQ.exe 必须查设备混合格式并在变化时重新下发，且要记日志。
- **`Eval:` 符号形式未进默认路径**，作为采样率不可知时的退路保留（已实测可用）。
- 深于 −35 dB 的响应区不被判定；这是测量底噪，不是滤波器精度。

---

## UI 移植（2026-10-14 第二轮）

`EzEQ.exe` 独立可执行，6 个翻译单元，`/SUBSYSTEM:WINDOWS` + `gdiplus/ole32/advapi32`。
`pfc` 用一个 170 行的替身（`ez_pfc.h`）顶掉，而不是改写约 30 处字符串调用点 —— 于是 `ez_ui.cpp`
的改动收敛成 **10 处结构性编辑**，其余全部原样。

### 新增工具（都是"让界面可被验证"这件事的一部分）

| 工具 | 作用 |
|---|---|
| `tools\capture_window.ps1` | 用 `PrintWindow` + `PW_RENDERFULLCONTENT` 抓窗口，再裁掉边框只留客户区 |
| `tools\ui_probe.ps1` | 合成点击曲线，然后读 Equalizer APO 正在监视的配置文件 |
| `src\ez_log.cpp` | 追加式 `EzEQ.log`，记 DPI / 窗口矩形 / 采样率 / 配置目录 / 写入耗时 |

### 实测事实（`build\EzEQ.log`，本次运行）

```
dpi: GetDpiForWindow=144  IsProcessDPIAware=1
apo: ready=1  configOk=1  include=1
apo: configDir=C:\Program Files\EqualizerAPO\config
apo: sampleRate=96000 known=1
ui: window 940x640  client 918x584
ui: graph 20,66..898,394   panel 8,450..910,546
exit: writes=1 errors=0
```

`tools\ui_probe.ps1` 的结果：

```
clicked 240,171  -> boost ~+7 dB, ~200 Hz
clicked 503,283  -> cut ~-4 dB, ~1.5 kHz
clicked 722,213  -> boost ~+3 dB, ~8 kHz
config file changed: True      bytes before/after : 120 / 638
Filter: lines Emitted = 3
RESULT: PASS - the UI changed what Equalizer APO reads
```

`EzEQ.txt` 实际写出（**按设备真实采样率 96000 Hz 设计**）：

```
# EzEQ - generated file, edits are overwritten
# 3 of 3 points, designed at 96000 Hz
Preamp: -6.43067616308 dB
# point 0: Bell 114.2 Hz 6.45 dB Q 1.000, 12 dB/oct
Filter: ON IIR Order 2 Coefficients 1.00283128441 -1.99480029419 0.992024742461 1 -1.99480029419 0.994856026876   # band 0
# point 1: Bell 860.1 Hz -1.07 dB Q 1.000, 12 dB/oct
Filter: ON IIR Order 2 Coefficients 0.996618386952 -1.93880730676 0.945265144368 1 -1.93880730676 0.94188353132   # band 1
# point 2: Bell 4642.6 Hz 3.63 dB Q 1.000, 12 dB/oct
Filter: ON IIR Order 2 Coefficients 1.05610927033 -1.70176636556 0.727357112464 1 -1.70176636556 0.783466382796   # band 2
```

### 移植期抓到的缺陷（全部有证据）

#### 1. 进程没有声明 DPI 感知 —— 界面只画了窗口的三分之二
`dpi: GetDpiForWindow=144  IsProcessDPIAware=0`。系统 150% 缩放，进程被 Windows **虚拟化**：
它按 504×601 的逻辑空间排版，却画进 918×584 的物理客户区，右侧和下侧留黑。

**这个症状极易误判成布局 bug** —— 第一张截图看起来就是"右面板被切掉了"。直到让进程量自己的
`GetClientRect`（504）和外部 DPI 感知进程量同一个窗口（918），两者不一致才定位到。

修法：`wWinMain` 第一件事调 `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)`，并且**必须在
创建任何窗口之前**。修后进程内外的测量完全一致。

顺带：截图探针和 UI 探针也必须声明 DPI 感知，否则探针的 940 会被虚拟化成 1410 物理像素 ——
`EzEQ.ini` 里就出现过 `width=1410`。

#### 2. `Include: EzEQ.txt` 没装，页脚却显示绿色 "LIVE"
`apo: ... include=0`，同时页脚写着 `LIVE - Equalizer APO`。

**这是整个项目最容易骗过自己的一处**：EzEQ 的写入全部成功、日志健康、曲线照画，
**而音频里什么都没有**。只看"写成功了吗"永远发现不了。

修法：页脚改成 `dirFound && includeInstalled` 才亮绿，否则红字
`INCLUDE NOT INSTALLED - nothing below is audible` + 橙字 `NOT IN THE AUDIO PATH`。

#### 3. `WM_CLOSE` 里先 `DestroyWindow`，之后 `closeWindow()` 拿到已销毁的句柄
`WM_CLOSE` 销毁窗口 → 消息循环退出 → `wWinMain` 调 `closeWindow()` → 它对该句柄调
`GetWindowRect`。**这个调用失败时不写 `rc`、也不报错**，于是未初始化的矩形被持久化成窗口尺寸：
940 px 的窗口下次以钳制下限 **520 px** 打开，界面里没有任何东西解释为什么。

修法：`WM_CLOSE` 只 `PostQuitMessage`，拆除路径收敛到 `closeWindow()` 一条（那时窗口还活着），
并给 `GetWindowRect` 加返回值检查。

#### 4. `onSave` 的名字时序（原代码就有的老 bug）
`a.presets.save(name, s)` 在 `copyName(s.name, name.get_ptr())` **之前**调用，于是落盘的 State 带的是
**上一个名字**：文件按新名存，里面的名字还是旧的，重新载入就把旧名带回来了。
修法：先 `copyName` 再 `save`。

#### 5. `build.ps1` 的运算符优先级把参数拆散了
```powershell
@('/I', $SrcDir, '/Fe:' + $exe, '/Fo:' + $obj, $t.Src)   # 不是想的那样
```
在数组字面量里**逗号比 `+` 结合更紧**，表达式退化成数组拼接，`cl` 依次收到 `/Fe:`、路径、`/`
三个独立参数。`/Fe` 只产生警告 D9024，`/Fo` 直接 LNK1181，症状指向链接器而不是脚本。
修法：每个 `'/X:' + 值` 先算进独立变量。

#### 6. `pfc::string8` 替身缺 `operator const char *`
约 15 处调用点把 `string8` 直接交给 `string_wide_from_utf8()` / `PresetStore::exists()` /
`PresetStore::save()`。补一个隐式转换运算符，比手改 15 处 `.get_ptr()` 稳妥得多。

#### 7. 页脚中间栏容不下它必须显示的那句话
中栏宽度原来是 `footer.left+470 .. footer.right-250`，918 px 客户区下只有 182 px，
而 `INCLUDE NOT INSTALLED - nothing below is audible` 约 270 px —— 恰好是被截断的那条。

#### 8. 旋钮的标签和数值画在同一个位置
`knobGeometry()` 算**一个**盒子，然后标签画在 `box.bottom - 14`（= panel.top+57）、
数值画在 `cyc + 4`（= panel.top+41..58）—— **两者重叠**，而且都压在环的下缘之下。

这个症状看起来像"旋钮太小"，于是很自然会去调字号；但**没有任何字号能修好两个矩形在同一点**。
修法：把旋钮列显式分成三段（环 / 环内数值 / 环下标签），面板 74 → 96 px。

#### 9. 数值文字压在弧线上
值弧扫 270°，底部缺口只有约 `2·r·sin45° ≈ 48 px`（r=34），而 `5.01 kHz` 宽约 60 px。
修法：数值移到环心（`cyc - 9`）而不是环的下部。

#### 10. 写入计数与耗时只在 UI 路径上记
启动那次写入由宿主直接调 `bridgeWrite()`，不经过 `writeConfig()`，于是页脚显示
`n=0` / `wrote 0.00 ms` —— 而写入明明成功了。修法：计数与计时都收进 `bridgeWrite()`，
那里是唯一知道"到底写没写"的地方。

#### 11. 原代码里一处靠巧合通过的字符串拼接
```cpp
FB2K_console_formatter() << "Foo_EzEQ: failed to save preset "" << name.get_ptr() << """ ;
```
作者想写 `\"`，写成了 `""`。相邻字面量拼接让它**合法通过编译**，输出里缺一对引号。
（字节级确认：引号位置是 `34,34` / `34,34,34,59`。）已改成正常的转义写法。

#### 12. 频谱分析器被移除
`SpectrumTap::feed()` 与 `setSampleRate()` 在原代码里**没有任何调用点**，分析器一直在画一个
全零缓冲区的退化多边形。而新架构下这**在原理上无法修复**：EzEQ 根本不经过音频，
没有东西可以喂给它。删掉，并在原处写明为什么、以及将来要恢复的话该怎么恢复
（宿主里用 WASAPI loopback 抓默认渲染端点）。

### 回归

- `ez_verify`：**passed 104, failed 0**，最差 0.0000 dB，exit 0
- 发射矩阵：**5 passed, 0 failed**
  - `bell` 0.066 dB / `cuts` 0.304 dB / `shelves` 0.402 dB / `mixed` 0.317 dB / `flat` 0.000 dB
- `config.txt`：**逐字节未变**（每次预设后都还原并校验哈希）
- 用户原始 `config.txt` 基线：157 B，`6DCCCE92C8FE2E244CF7440CF51B4163F87E57BD3DFBF8E2CE7F2636F53AEF91`
  - 装 include 后 263 B = **该 157 字节逐字节相同的前缀** + 106 字节追加块（已逐字节比对确认）
  - 备份留在 `out\config.txt.before-include`

---

## 第三轮：三个"用起来不对"的问题（2026-10-14，用户实机反馈）

用户报了两件事，查下去是三件：

> 1. 延迟感还是很明显。 2. 听感有问题：当我拉起一个点（抬高某个频段时）音乐整体听感反而变轻。

### 1. 延迟 —— 不是管线慢，是**拖动期间一次都没写文件**

`ez_ui.cpp` 原来写的是：

```cpp
const ULONGLONG kSettleIdleMs = 1200;
...
if (GetTickCount64() - a.lastEditMs >= kSettleIdleMs) writeConfig(a);
```

拖动时 `lastEditMs` 被每个 `WM_MOUSEMOVE` 刷新，**这个条件永远不成立**。
所以整个拖动过程配置文件写入次数 = **0**；你要停手并保持不动 1.2 秒，才轮到那 ~6 ms 的重载。
"1–2 秒延迟"完全是**我方产生的**，不是 Equalizer APO 的。

我当初的推理是把"一次重载 5.65–6.19 ms"读成了"必须等 1.2 秒"。**6 ms 的真正含义恰恰相反**：
每秒可以重载 150 次。6 ms 支持的是一个**限速**，不是**静默**。

修法：`kWriteThrottleMs = 70`（每秒最多约 14 次）+ `kSettleIdleMs = 120` 只作为"最终状态一定会落盘"
的保险，定时器 400 → 25 ms。

**实测（`tools\latency_probe.ps1`，用合成拖动 + 应用自己的计数）：**

| | 修复前 | 修复后 |
|---|---|---|
| 拖动期间每秒写入 | **0** | **11.3**（3.79 s 拖动写了 43 次） |

新增 `tools\latency_probe.ps1`：做一次已知时长的合成拖动，从应用日志里读回写入计数。
指标不是毫秒而是**每秒写入次数** —— 因为这条链上没有任何一环慢，慢的是"我们什么时候开始"。

### 2. 抬高频段反而变轻 —— 自动余量把整轨压下去了

`ez_apo.h` 的 `apoAutoHeadroomDb()` 算出复合峰值，然后：

```cpp
if (opt.autoHeadroom) preamp -= apoAutoHeadroomDb(st, srate);
```

抬一个 +10 dB 的峰 → **整条轨道减 10 dB**。对防削波是对的，对"把这个频段抬起来"这个动作是错的。

修法：**改成用户可见的开关，默认关闭**（与 FabFilter 的 Auto Gain 默认关闭一致），
存 `EzEQ.ini` 的 `[output] autoheadroom`，面板里一个复选框。
关闭时页脚用红字报出复合峰值 `peak +6.0 dB, will clip`，因为此时 Windows 会直接削波而不报警。

数值取自**图形所画的同一条级联**，所以不可能和画面不一致。

**实测：**

| ini | `EzEQ.txt` |
|---|---|
| `autoheadroom=0`（默认） | **无 `Preamp:` 行** —— 抬升就是抬升 |
| `autoheadroom=1` | `Preamp: -5.98028866054 dB` |

### 2b. 顺带抓到的：持久化开关在启动时根本没生效

第一版的加载写在 `CreateWindowExW` **之后**（`ez_ui.cpp:1697`）。但 `CreateWindowExW` 会跑
`WM_CREATE` → `createControls()`，那里用 `a.autoHeadroom` 设置复选框 —— 那时它还是默认值。
结果是：**保存了"开"，重启后复选框显示未勾选，配置文件里也没有 `Preamp` 行**，
而 `<exe>\EzEQ.ini` 里明明写着 `autoheadroom=1`。没有任何东西看起来是坏的，它只是安静地和
用户的选择不一致。

修法：加载移到 `CreateWindowExW` 之前；宿主首次写入（在窗口存在之前发生，窗口无法纠正它）
也读同一个 ini 值，而不是硬编码 `false`。

### 3. 写入失败 —— 你的拖动有一部分根本没生效

日志里用户自己的两段会话：

```
exit: writes=18 errors=6
exit: writes=23 errors=11
```

**25%–48% 的写入失败了。** 根因：`MoveFileExW` 覆盖 `EzEQ.txt` 时，Equalizer APO 正在读同一个文件
（它监视该目录并对每次变化重新读取），于是返回 `ERROR_ACCESS_DENIED` / `ERROR_SHARING_VIOLATION`。
**`MoveFileExW` 不等读者。**

这也会被听成"延迟"：失败的写入直接丢了，你听到的是**下一次成功写入**，也就是松手之后。

修法：只对这两种错误重试，8 次 × 2 ms（最多 ~14 ms），其余错误立即上报。
保留"临时文件 + 原子替换"而不是改成原地覆写 —— 读者窗口只有几毫秒宽，
而原子替换是"Equalizer APO 永远解析不到半截滤波器表"的保证。
新增 `ApoStatus::lastRenameAttempts` 记录上次成功写入用了几次尝试。

**实测：0 错误。**

### 这一轮的教训

三个问题的共同点：**它们都不在"我以为的性能路径"上。**
- 延迟不在重载里，在一个 `if` 条件里；
- 变轻不在滤波器里，在一行 `preamp -=`；
- 丢写不在原子性设计里，在一个没有重试的 `MoveFileExW` 上。

我前两轮把注意力放在"6 ms 重载"和"DSP 正确性"上，而用户感知到的三件事没有一件在那里。

### 回归

- `ez_verify`：**passed 104, failed 0**，最差 0.0000 dB
- 发射矩阵：**5 passed, 0 failed**（最差 0.291 dB）
- `config.txt`：**逐字节未变**
- 拖动写入率：**11.3 次/秒，0 错误**

### 仍未量化的

`audiodg.exe` 侧"文件变化 → 音频真的变"这一段仍然测不到，因为需要捕获音频。
`tools\latency_probe.ps1` 量的是**写入频率**（我方），不是**听到延迟**（含下游缓冲）。
用户 foobar2000 的输出缓冲也在这条链上，且不在 EzEQ 控制范围内。

---

## 第四轮：五个使用中的问题（2026-10-14，用户看着截图逐条提）

> 1. Freq 旋钮界面文字有截断（实际上除了 Band，括号中文字没必要显示）
> 2. 红字处 "xxxx ms ago" 有时会一直涨，不知会有何隐患
> 3. Auto headroom 有什么用？目前没看到什么用
> 4. save/save as/delete 现在没有正确命名/重命名功能，save as 在目前条件下本身不起什么作用
> 5. 可能目前对数还不够得双对数，要不给个显示设置对数/双对数

### 1. 带信息行画在面板边框上，且塞了不该塞的东西

`ez_ui.cpp` 把这行画在 `panel.top + 2`，**而面板矩形正是从 `panel.top` 描边的** ——
文字有一半压在边框线上，看起来就是被划掉了。同时旋钮从 `panel.top + 4` 开始，
所以这行字除了压在边框上，还压在旋钮环上：**没有地方可去**。

修法：面板顶部留出一条 `kPanelInfoH = 24` 的信息带，由 `drawPanel()` 和 `knobGeometry()`
**共用同一个常量**，这样文字和旋钮不会再漂到一起。面板 116 → 122。

括号文字按用户要求删掉：
- `Bell (peak)` → `Bell`（类型表里唯一带括号的项）
- `BAND n  slope 12 dB/oct  (Ctrl+wheel)` → 去掉 `(Ctrl+wheel)`。它是工具提示，不是曲线信息，
  而且是这行最长的部分 —— 没有空间时被切掉的正好是它。快捷键仍写在 `WM_MOUSEWHEEL` 和 README 里。

### 2. "ms ago" 会一直涨 —— 没有隐患，但它读起来像故障

上限是 `sinceMs < 100000`，也就是**显示 100 秒**并逐秒递增。它唯一的意思是"上次写入是多久以前"，
几秒之后就没人关心了；而一个在状态行旁边不断变大的数字，看起来像有什么东西卡住或跟不上。

修法：只在写入后 4 秒内显示，然后消失。原来的上限没有任何东西依赖它。

### 3. Auto headroom 没用 —— 因为**少了另一半**

它是一道保险：曲线有正增益峰值时，先整体衰减那么多，避免削波。代价是**整体变轻**。
单独看，它确实就是"勾上以后音乐变小了，别的什么也没发生"。

**缺口是输出增益：页脚一直显示 `Output 0.0 dB`，却没有任何控件能改它。**
所以修法是把这一半补上 —— 面板旋钮从 3 个变 4 个：`FREQ / GAIN / Q / OUTPUT`，
OUTPUT 用中性色画（前三个属于选中频段，带该频段色相）。现在闭环了：
勾上防削波，再在这里把音量拉回来。

界面自己也会说：
- 关闭且会削波时，页脚红字 **`peak +2.0 dB - turn on Auto headroom   n=1`**
- 打开时，页脚 **`auto headroom -2.0 dB`**（直接告诉你代价是多少）

**这里踩了一个自己写过的坑。** 原本的红字是追加在写入统计后面的，字符串拼起来比中间列还宽，
被 GDI+ 切在 `turn Auto` —— 而这个代码块的注释里**恰好警告过上一次就是这么被切的**。
中间列宽是 `footer.right - kRightColW - kGap - midX = 399 px`，
而 `wrote 2.61 ms, 2749 ms ago   reload ~6 ms   n=1` 就占了约 260 px。
修法不是改短文案（两个字符串加一起就是放不下），而是**让告警替换写入统计**：
告警必须可读，写入计数是诊断信息，只保留最有用的 `n=`。

### 4. Save As 确实不起作用 —— 两个独立缺陷

**缺陷 A：控件 ID 重复，整个对话框创建失败。**

edit 控件用了 `(HMENU)1`，也就是 `IDOK`，而 "Save" 按钮也是 `IDOK`。
**同一个父窗口下两个子控件不能共用 ID**，第二个 `CreateWindowExW` 返回
`ERROR_ALREADY_EXISTS (183)`；在 `WM_CREATE` 中间发生，最终表现为整个对话框的
`CreateWindowExW` 返回 NULL 并报 `ERROR_INVALID_WINDOW_HANDLE (1400)` ——
这个错误指向 owner 句柄，一个字都没提控件 ID。改成 2001。

**缺陷 B：在 `DestroyWindow` 之后才读输入框。**

```cpp
if (LOWORD(wp) == IDOK) { g_prompt.ok = true; ...; DestroyWindow(h); return 0; }
...
if (g_prompt.ok && g_prompt.edit) { GetWindowTextW(g_prompt.edit, buf, 159); inout = buf; }
```

`DestroyWindow` **会连带销毁所有子控件**，所以后面读的是一个已死句柄：`GetWindowTextW` 失败、
缓冲区保持全零、名字变空串，调用方把空名字当成"没东西要存"直接返回。
**对话框正常打开、正常接受输入、正常关闭，然后一个文件都不写** ——
从外面看和"按钮没反应"完全一样。

修法：在 `WM_COMMAND` 里、`DestroyWindow` 之前把文本取出来存进 `g_prompt.text`。

**顺带修掉的行为问题：** 原来 Save As 从面板名字框取名字，重名就静默追加 2、3、4……
在出厂预设 "Flat" 上点它得到 "Flat 2"，没有任何输入机会。
`build\presets\` 里那两个文件（`Flat.fzeq`、`Flat 2.fzeq`）就是证据。
现在 Save As 弹命名框、重名时问一次是否覆盖；Save 在名字为空时才弹框。

### 5. 双对数（对数 dB 轴）

原来的纵轴是线性 dB，+6 dB 是 +3 dB 的两倍高。这对读数是对的，但对**实际用法**是错的：
一次 +1 dB 的微调和一次 +12 dB 的急救要共享 ±15 dB 的画面，
于是**最常做的那种修正被画得最小**。

新增 `Log dB` 开关（标签行右端），把 `|db|` 过 `log1p`（1 dB 参考）：
1 dB 落在半高的 1/4，3 dB 落在半高，6 dB 落在 70%。

| dB | 线性（半高的比例） | 对数 |
|---|---|---|
| +1 | 0.07 | **0.25** |
| +3 | 0.20 | **0.50** |
| +6 | 0.40 | **0.70** |
| +12 | 0.80 | 0.93 |

**纯显示设置**：滤波器、系数、输出文件一个字节都不变。存 `EzEQ.ini` 的 `[view] logdb`。
`dbToY`/`yToDb` 互为精确逆函数，所以"拖到某处"和"读回的数字"不可能不一致。

### 这一轮的教训

**五个里有四个不在"程序逻辑"里，在"程序怎么说话"里。**
- #1 是文字压在边框上；#2 是一个会一直涨的数字；
- #3 是功能少了一半却没有任何地方说明它是什么；
- #4 是两个各自都很小的编码错误，合起来让按钮完全无效。

**#4 的缺陷 B 尤其值得记：它的失败模式是"静默成功"。** 对话框一切正常，
只有最后那一行写文件没发生。这类 bug 不会让程序崩溃、不会留下错误码，
只会让用户觉得"这个按钮没用"。**用户的原话正是"save as 本身不起什么作用"** ——
他描述的不是崩溃，是**什么都没发生**，而这恰恰是最难从代码里看出来的症状。

### 关于测试本身的三个教训

这一轮排查 #4 时，我的探针连续三次报 FAIL，**三次都是探针自己的问题**：

1. **跨进程 `SendMessage` 不能用来点按钮。** 表头那三个是真正的子窗口，
   往父窗口投递 `WM_LBUTTONDOWN` 根本到不了它们；要用 `BM_CLICK` 发给按钮句柄本身。
2. **`DllImport` 默认 `CharSet.Ansi`。** 调 `GetWindowTextW` 时 `StringBuilder` 按单字节封送，
   `"Save As"` 读回来是 `"S"` —— 第一个宽字符后面跟一个零字节，ANSI 封送把它当终止符。
   于是 `FindWindowExW("BUTTON", "Save As")` 静默返回 0，**一个能用的功能被报成坏的**。
3. **`FindWindowW(class, $null)` 不是"按类名找"。** 非 NULL 的窗口名是过滤器，
   空字符串等于"标题为空的窗口"，永远匹配不到有标题的对话框。改用 `EnumWindows` 逐个数。
4. **`GetWindowText` 按设计读不到其他进程控件的文本**，只会返回空串。要发 `WM_GETTEXT`。

**还有一个不是探针问题的探针问题：** `ui_probe.ps1` 在删除状态文件**之前**就读了基线快照。
于是基线是上一轮的 3 点配置；而这一轮从平坦起步、在同样像素位置点击又得到同样的 3 点，
文件逐字节相同 → 判为"没变化" → **一个正常工作的构建被报成 FAIL**。
现在先停掉残留进程、删状态、等平坦曲线写下去，再取基线（实测 120 B → 612 B）。

**教训：探针报 FAIL 时，先怀疑探针。** 这一轮里如果直接相信探针，
我会去"修"一个本来是对的 Save As，然后可能把缺陷 B 越改越深。

### 回归

- `ez_verify`：**passed 104, failed 0**，最差 0.0000 dB
- 发射矩阵：**5 passed, 0 failed**（最差 0.353 dB）
- `config.txt`：**逐字节未变**
- 拖动写入率：**11.0 次/秒，0 错误**
- `ui_probe`：基线 120 B（平坦）→ 点击后 612 B（3 点），**PASS**
- `saveas_probe`（新增 `tools\saveas_probe.ps1`）：预填 `Flat` → 输入 `Vocal tilt` → 生成
  `Vocal tilt.fzeq`，**PASS**
- 编译器警告：**11 → 9**（顺手去掉 `cl /SUBSYSTEM:WINDOWS` 的 D9002；改用 `/link /SUBSYSTEM:WINDOWS`，
  PE Subsystem 仍为 2 = Windows GUI）

### 一处刻意没做

`Auto headroom` 和 `Log dB` 值得有 tooltip，但 `capture_window.ps1` 不做悬停，
**我无法用截图证明 tooltip 真的渲染出来**。不能验证的界面改动不发 ——
改成让页脚红字直接写出该做什么（`turn on Auto headroom`），并把"为什么"写在这里和 README 里。

---

## 第五轮：四条修改 + 一次提问（2026-10-14）

> 1. Auto HeadRoom 表现不如预期，可以整体删了这个功能
> 2. 双对数显示实际上指的是频段啊，db 轴最大也就 12 有啥必要做对数。这个勾选框可以放到现在 Auto HeadRoom 的地方
> 3. Output 旋钮用鼠标控制起来手感不佳，可以放在界面右边红框位置做竖向滑块（注意 UI 风格与主界面统一），单击或点住拖动控制，滚轮不起效（防止与其他旋钮冲突）
> 4. save as 配色和 ui 风格保持与主界面统一，文字可以做黄色等显眼点的颜色，并且注意现在按钮有点被截断了
>
> 追加：db 数最大我们放宽到 20db~-20db 吧

### 0. 先问，不再猜 —— 上一轮的「双对数」猜错了一整轮

第四轮把"双对数"当成了**纵轴**，做出一个 `Log dB` 模式（`log1p` 映射、ini 键、复选框、一张实测表）。
用户这一轮指出：**"双对数显示实际上指的是频段啊，db 轴最大也就 12 有啥必要做对数。"**

纵轴 ±20 dB 做对数确实没有意义 —— 那条推理在第四轮就成立，我只是没去检验自己的前提。
**代价是一整轮的工作量，所以这一轮开工前先问清了"频段轴要什么形状"再动手**，
而不是第二次猜。用户的回答把方向也定了：

> 搞反了，我想要的是低频少占点宽度，中高频多占点宽度让我可以细致调整。
> 并且这个显示勾选不用删而是占现在 Auto Headroom 的位置

### 1. Auto headroom 整体删除

第四轮的修法是"把它变成用户可见的开关，默认关闭"，并补上 `OUTPUT` 旋钮形成闭环。用户实测后
要求**整个删掉**。理由和第四轮 #3 记录的一致，只是结论更进一步：

> 抬一个 +10 dB 的峰 → 整条轨道减 10 dB。对防削波是对的，对"把这个频段抬起来"这个动作是错的。

删除范围（这一条改到的每个文件）：

| 位置 | 动作 |
|---|---|
| `ez_apo.h` | `ApoEmitOptions::autoHeadroom` 删除；`const double preamp = st.outputGainDb;` |
| `ez_bridge.h/.cpp` | `bridgeWrite(const State&, bool)` → `bridgeWrite(const State&)` |
| `ez_platform.h/.cpp` | `iniLoad/SaveAutoHeadroom`、`iniLoad/SaveLogDbAxis` 删除，换成 `iniLoad/SaveWideHighs` |
| `ez_ui.cpp` | `App::autoHeadroom`、`g_logDbAxis`、两个复选框、两个命令分支、启动 ini 块全部删除 |
| `ez_emit.cpp` | 不再设 `opt.autoHeadroom`；`preampDb = st.outputGainDb` |

**`apoAutoHeadroomDb()` 保留**，只给页脚"这条曲线会削波"用。它给出的解法现在是
**`peak +X.X dB - lower Output   n=N`** —— 指向第 3 条做出来的那个滑块，一个真的够得着的控件。

### 2. 频段轴：低频压缩、中高频放宽

线性映射下每个十倍频程各占 1/3，低频区被画得和 10 kHz 一样宽，而**实际需要精细调整的是中高频**。

`t = log10(f/20)/3`（0..1）再取 `t^1.5`：

| 区间 | 线性占比 | `t^1.5` 后 |
|---|---|---|
| 20–200 Hz | 33.3% | **19.2%** |
| 200–2 kHz | 33.3% | **35.3%** |
| 2–20 kHz | 33.3% | **45.5%** |

10 kHz 附近一个倍频程比 30 Hz 附近的宽约 **1.4 倍**，而 20–40 Hz 仍保留约 **4.8%** 的宽度 ——
低切仍然拖得动，只是不再占掉三分之一屏。`freqToX`/`xToFreq` 用 `t^1.5` 与 `t^(1/1.5)`
互为精确反函数，**拖动中的点不会漂移**。

**纯显示**：滤波器、系数、输出文件一个字节都不变，存 `EzEQ.ini` 的 `[view] widehighs`。
复选框 `Wide highs` 占的就是 Auto headroom 让出来的那个位置，纵轴 `Log dB` 整体删除。

### 3. OUTPUT：第四个旋钮 → 图右侧竖滑块

旋钮是**相对**拖动（累加 `dy`），松手后只知道数字变了、不知道它在哪。滑块是**绝对**的，
手柄就在数值所在的位置。它也不是频段属性，混在三个频段旋钮里会让人以为它跟着选中频段走。

实现要点：

- `kOutSliderW = 34`，在 `computeLayout` 里从 `L.graph.right` **减掉**，所以滑块列和曲线
  永不重叠（不是"画在上面"）。
- 手绘 GDI+（`drawOutSlider`），与主界面同一套颜色/圆角/字体，不是一个系统控件贴在深色窗口里。
- 中点画 0 dB 挡位刻度 —— 能 0.1 dB 移动的滑块需要一个归位点。
- **单击即跳**：`onLButtonDown` 命中后立刻调 `onMouseMove`，所以一次点击就能设值；
  拖动用 `SetCapture`，快速拖到屏幕边缘也落在端挡上。
- **滚轮显式忽略**（`onMouseWheel` 开头直接 return）。滚轮已被 Q（和 Ctrl 的斜率）占用，
  指针恰好停在窗口右缘就悄悄改了总音量，那是陷阱不是捷径。

滑块矩形由 `outSliderHit()` / `outSliderTrack()` 统一给出，绘制和命中判定共用，
**不可能画在一处、点另一处**。两个矩形连同量程都写进 `EzEQ.log`，探针直接读回来用。

**新增 `tools\outslider_probe.ps1`：**

```
slider hit   : 866,66 .. 898,350
slider track : 877,76 .. 887,340   (range +/-24 dB)
click y=76  (near the top)  -> Preamp 24 dB
click y=208 (at the middle (0 dB detent))  -> Preamp <no Preamp line>
click y=339 (near the bottom)  -> Preamp -23.8181819916 dB
wheel over slider x4     -> Preamp -23.8181819916 -> -23.8181819916
```

中间那行 `Preamp <no Preamp line>` 本身就是断言：`ez_apo.h:188` 在 `preamp == 0.0` 时
**整行不发**，所以"没有 Preamp 行"正是 unity 的证据。

### 4. Save As：暗色、黄字、按钮不再被截断

**按钮被截断的根因不是布局，是 DPI。** 原来写死一个 `386×146` 的窗口，然后在**客户区坐标**里
摆子控件 —— 只有在外框恰好是假设的那个尺寸时才等价。本机 150% 缩放，**光标题栏就约 40 px**，
客户区比布局需要的矮，Save / Cancel 沿底边被切掉。

修法：**从客户区反推外框** —— `AdjustWindowRectEx` 问 Windows 外框要多少，客户区永远是设计尺寸。

配色统一（原来是一个深色应用里弹出一个白色系统对话框）：

- 背景、按钮全部 GDI+ 手绘，与主窗口同一套色板；
- 标签 **`Save this curve as:` 用暖黄 `RGB(240,200,90)`**（用户要求"文字可以做黄色等显眼点的颜色"）；
- Save 按钮暖色描边 + 暖色文字，Cancel 保持安静；
- **按钮不再是子控件，因此不可能再被裁**：矩形由 `promptBtnRect()` 给出，绘制和命中判定共用；
- 唯一的原生控件是 EDIT（文本输入和 IME 不值得重造），用 `WM_CTLCOLOREDIT` 上暗色；
- **`IsDialogMessageW` 整个去掉**：它的职责是驱动对话框模板的 Tab 顺序和默认按钮，
  而这里的按钮是画出来的、没有对话框机制可驱动。Enter/Escape 改为在模态循环里直接处理，
  顺带解决了"焦点在 EDIT 里时按 Enter 没有默认按钮可触发"。
- **暗色标题栏**：客户区是手绘深色，唯一还亮着的就是 DWM 画的系统标题栏。
  `DwmSetWindowAttribute(DWMWA_USE_IMMERSIVE_DARK_MODE=20)`，失败回落属性号 19
  （1809 时代未公开的编号），再失败就保持原样。新增 `dwmapi.lib`。

**`tools\saveas_probe.ps1` 同步更新，并新增对话框截图**（`out\saveas-<时间戳>.png`）。
它原来 `PostMessage(WM_COMMAND, IDOK)` —— 而那个机制随着按钮改成手绘**已经不存在了**。
现在它发 `WM_LBUTTONDOWN`/`UP` 到按钮中心，坐标**从 `ez_ui.cpp` 里读回常量再算**
（`kPromptClientW/kPromptPad/kPromptBtnW/...`），布局一改探针就会在正则处**响亮地失败**，
而不是点在一片空白背景上然后报一个幽灵 bug。

### 5. 纵轴放宽到 ±20 dB，以及随之暴露的两个真缺陷

用户追加："db 数最大我们放宽到 20db~-20db 吧"。`kDbRange` 15 → 20。

**截图立刻暴露两件事：**

1. **网格线仍然只画到 ±12。** `for (int db = -12; db <= 12; db += 3)` 没跟着改，
   于是上下各 1/8 的画面**没有网格线也没有数字** —— 曲线能拖到一个轴不描述的位置。
   改成 ±18（20 以内 3 的倍数最大值）。
2. **`20k` 和 `OUTPUT` 打成了一个词。** 频率刻度标签的矩形是以刻度为中心 44 px 宽，
   最后一个刻度正好在图的右边缘，于是它**向右探出 22 px 进入滑块列**。
   两处一起修：标签矩形夹在图内；`kGraphBotPad` 22 → 40，给 `OUTPUT` 单独一行
   （原来它和频率标签同一基线，夹紧之后两者仍然贴着）。
   已按 918×584 和 1258×764 两种窗口尺寸截图确认。

### 6. 编译警告 9 → 0

`ez_biquad.h` 的 `A` 确实未被使用，直接删。`drawHeader` 的 `a`、`ez_verify.cpp` 的 `srate`
是**真的没用到**，加 `(void)` 并写明为什么签名保留。`ez_ui.cpp` 的 `n` 遮蔽改名为 `nsec`。
`(RectF&)RectF(...)` 那个把右值绑到非 const 引用的非标准扩展，改成一个具名临时量。

三个目标现在 **0 警告**。

### 7. 发射矩阵从 5/5 掉到 2/5 —— 又是测试台，不是产品

删警告之后跑全量回归，发射矩阵从 5/5 变成 **2/5**（0.864 / 1.220 / 1.776 dB）。
第一反应是找自己刚改的东西，`ez_verify` 仍然 104 项全过、最差 0.0000 dB。

**决定性实验：同一个预设连跑三次。**

```
run 1 : PASS   max 0.313 dB at 27 Hz
run 2 : PASS   max 0.313 dB at 27 Hz
run 3 : PASS   max 0.313 dB at 27 Hz
```

**确定性，而且是通过的。** 所以失败与预设无关，与**状态**有关。

根因：`config.txt` 末尾有 `Include: EzEQ.txt`，而 `EzEQ.txt` 是 EzEQ 自己的输出文件。
`run_transfer_test.ps1` 读 `config.txt` 当渲染前缀，于是每个预设都在**串接一条不受控的滤波链
和它的 Preamp** 之后再测量。而我在这轮回归之前刚跑过三个探针，最后一个把 **−23.8 dB 的 Preamp**
留在了那里。

**它不会在 `H = wet/dry` 里约掉**：干参考同样被衰减，某些频段直接掉到测量动态范围以下，
被判定的频段集合随之改变。表现为 0.31 → 1.78 dB 的"曲线失配"，
**看起来完全像滤波器设计回归。**

修法：渲染前缀剥掉 EzEQ 的标记块，并且**剥不掉就抛异常**，不静默继续测。

**修这个 bug 的过程里我自己造了一个更坏的 bug。** 第一版就地改了 `$original`，
而 `finally` 正是用 `$original` 写回 `config.txt`：

```powershell
$original = [regex]::Replace($original, '...', '')   # 就地剥掉
...
finally { [IO.File]::WriteAllText($cfg, $original) }  # 把剥掉版写回去
```

**于是"还原"永久删掉了用户音频配置里的 EzEQ Include 行。** 对备份的比较抓到了它（`$ok=False`
→ `config.txt: CHANGED` → 整轮 FAILED），但那时文件已经写坏了。现在
**`$original`（还原来源）和 `$renderPrefix`（渲染模板）是两个变量**，注释里写明不许合并。

`config.txt` 已按已知正确的哈希逐字节还原：

```
size : 263 B   (want 263)
sha  : 40B3C905CC8F7ADF44643A995D977C5AB05813427B487F3A66F7EFC174C4840B
match: True
```

还原方法是**对着已知哈希反解**：从标记处向前试删 0/1/2/3 字节，取命中
`40B3C905…4840B` 的那个（`trim 2` = 263 B）。不是手改内容去"看起来对"。

**再验一次，这次故意把状态弄脏**（跑 `outslider_probe -KeepOpen` 留下 −23.8 dB）：

```
[include] EzEQ Include stripped from the RENDER config only (the user's file is untouched)
emitter matrix : 5 passed, 0 failed (of 5 presets)
config.txt     : unchanged (byte-identical)
```

### 8. 探针污染了用户的系统 —— 同一根因的另一面

上面那个 −23.8 dB 是哪来的？**`outslider_probe` 自己留下的。** 它驱动的是 `EzEQ.txt`，
那是 Equalizer APO **此刻正在读**的文件。最后一击把音量留在 −23.8 dB ——
这不是临时文件，这是**真的把用户的整个系统衰减了 24 dB**，直到他打开窗口把滑块拖回去。

修法：跑完把 0 dB 挡位点回去（走应用本身，不手改 `EzEQ.txt`），并且
**没恢复成功就判 FAIL**：

```powershell
if (-not $KeepOpen -and $null -ne $restored -and [Math]::Abs($restored) -gt 0.01) {
    $ok = $false; $why += "the output trim was left at $restored dB instead of unity"
}
```

**"探针污染被测对象"和"测试台读到了被测对象自己的输出"是同一个病的两种表现。**

### 9. 摘要文字和退出码互相矛盾

那次 2/5 的运行，日志最后打印的是：

```
emitter matrix : 2 passed, 3 failed (of 5 presets)
config.txt     : unchanged (byte-identical)
RESULT: ALL PASSED          <-- 同时 exit code 是 1
```

`verify_all.ps1:174` 判的是 `$script:Problems.Count -gt 0 -or $fail -gt 0`（**退出码是对的**），
但摘要那行只读 `$script:Problems` —— 而矩阵失败只 `$fail++`、从不进 `Problems`。
**只看日志的人被告知的正好是反的。** 修法：摘要也判 `$fail`，并把失败数列进 `Problems`。

规律：**一个数字有两处判据时，两处都得改。**

### 这一轮的教训

1. **上一轮猜错的前提，这一轮要先用一句话问清楚。** 纵轴 vs 频段轴猜错了一整轮工作量。
2. **"通过/失败"变了，先问"是确定性的吗"，再问"我改了什么"。** 连跑三次同一输入
   就把"回归"和"脏状态"分开了 —— 这一次它直接排除了整条错误方向。
3. **同一个东西有两个判据（退出码 / 摘要文字、还原来源 / 渲染模板）时，两处都要改。**
   这一轮两个最严重的缺陷都是这个形状。
4. **测试可能伤害被测对象。** 驱动 `EzEQ.txt` 的探针会把状态留在用户的实时音频上；
   读 `config.txt` 的夹具会把产品的输出当成自己的输入。
   修复方式不是"注意点"，是**让污染变成一次 FAIL**。

### 回归

- `ez_verify`：**passed 104, failed 0**，最差 0.0000 dB
- 发射矩阵：**5 passed, 0 failed**（最差 0.313 dB）—— 且在**故意弄脏**的状态下同样 5/5
- `config.txt`：**逐字节未变**（263 B，`40B3C905…4840B`）
- 拖动写入率：**11.1 次/秒，0 错误**
- `ui_probe`：基线 120 B（平坦）→ 点击后 613 B（3 点），**PASS**
- `outslider_probe`（新增）：`+24 / unity / −23.82 dB`，滚轮 ×4 **不变**，跑完**恢复 unity**，**PASS**
- `saveas_probe`：预填 `Flat` → 输入 `Probe Curve` → 生成 `Probe Curve.fzeq`，**PASS**，
  并写出对话框截图 `out\saveas-<时间戳>.png`
- 编译器警告：**9 → 0**（三个目标）
- 界面截图：`out\ui-20261014-190836.png`（918×584）、`out\ui-20261014-191630.png`（1258×764）

### 仍未量化的

`audiodg.exe` 侧"文件变化 → 音频真的变"这一段仍然测不到，因为需要捕获音频。
`tools\latency_probe.ps1` 量的是**写入频率**（我方），不是**听到延迟**（含下游缓冲）。
用户 foobar2000 的输出缓冲也在这条链上，且不在 EzEQ 控制范围内。

`Auto headroom` 与 `Log dB` 的 tooltip 仍然没做 —— 理由同第四轮：
`capture_window.ps1` 不做悬停，**我无法用截图证明它是画出来的**。

---

## 第六轮：删掉面板里的预设名（2026-10-14）

> 左下的显示逻辑中当前设置名没必要显示，本身直接在界面上方下拉框中就有显示了

一句话的排版请求，做起来发现**这句话的前提不成立** —— 下拉框当时并没有在显示预设名。

### 1. 那个输入框和下拉框说的不是同一件事

用户看到的截图里，下拉框写 `<current>`，正下方的输入框写 `Tango01`。**两个控件在同一个窗口里
互相矛盾。** 顺着这条线查 `fillPresetCombo()`：

```cpp
int sel = 0;                                   // 硬编码
...
SendMessageW(a.cboPreset, CB_SETCURSEL, sel, 0);
```

列表每次重建（启动、保存后、删除后）都把选中项设回 0，也就是 `<current>`。**下拉框从来没有
显示过当前载入的预设**，那个输入框是全屏唯一说明这件事的地方。所以「下拉框里已经有了」是用户
的合理预期，而不是当时的实情。

**这意味着两件事必须一起做**：删掉重复的输入框，**并且**让下拉框真的显示当前预设。
只做前者会删掉唯一的指示器 —— 比原来的重复更糟。

现在按名字匹配 `State`：

```cpp
int factoryMatch = -1;
for (...) {
    if (wcscmp(buf, wantW.get_ptr()) != 0) continue;
    if (data & 0x40000000) { if (factoryMatch < 0) factoryMatch = i; }   // 工厂预设，先记着
    else { sel = i; break; }                                            // 自己存的，优先
}
if (sel == 0 && factoryMatch >= 0) sel = factoryMatch;
```

**为什么同名时优先选自己存的那个：** 把工厂的 `Flat` 存一份副本，列表里就有两个同名条目。
`onDelete` 拒绝删工厂条目（`data & 0x40000000`），所以停在工厂那个上，用户对着自己刚存出来的
预设按 `Delete` 会**什么都不发生**。这一点是探针跑出来的 —— 它报告 `after Save: cursel=2`
（工厂 `Flat`）而不是新建的那个。

### 2. 删掉的东西

| 位置 | 动作 |
|---|---|
| `App::edName` | 删除 |
| `kIdNameEdit` | 删除（其后的控件 ID 全部前移一位） |
| `layoutChildren` | 删掉 `edName` 那行；`Wide highs` 从 `py+74` 提到 `py+56` 补上缺口 |
| `refreshControls` | 删掉 `SetWindowTextW(edName, …)` |
| `onKeyDown` | 删掉 `a.edName == GetFocus()` 这个守卫 —— 主窗口现在没有任何 EDIT 了 |
| `createControls` / 字体表 / 空指针清理 | 一并删除 |

`Save` **不受影响**：`onSave` 读的是 `State::name`，从来不读那个输入框（`ez_ui.cpp:1796`）。
载入着预设时 `Save` 覆盖它，停在 `<current>` 时弹框问名字。

新增 `tools\presetname_probe.ps1`：启动 → 选工厂预设 → 点 `Save`（**这一步重建列表，正是旧代码
把它打回 `<current>` 的地方**）→ 读回下拉框文字，并断言主窗口里 `Edit` 控件数为 0。

```
at startup     : cursel=2  text='Flat'
after selecting: cursel=2  text='Flat'
after Save     : cursel=9  text='Flat'      <-- 自己存的那个，不是工厂那个
Edit controls  : 0  (want 0 - the name field is removed)
RESULT: PASS - the header combo names the loaded preset by itself
```

**这个探针第一次运行报 FAIL，而错的是探针。** 它断言「启动时下拉框应是 `<current>`」——
但 `ez_model.h:113` 明明写着 `copyName(s.name, "Flat")`，默认状态就叫 `Flat`，
所以启动时显示 `Flat` **正是修复生效的样子**。断言改成「不是 `<current>`」。

### 3. 顺带挖出来的：探针在对着一个已经不存在的布局点击

回归时 `ui_probe` 报 `120 / 260`、**1 个点**，而它一贯是 `120 / 613`、3 个点。两次运行用的是
同一个探针。看着像是我删控件删坏了。

先说结论：**不是**。`ui_probe.ps1:97` 把窗口缩到 940×640，然后从 `EzEQ.log` 里读回图形矩形 ——
但应用**只在启动时记录一次布局**，而启动尺寸取自 `EzEQ.ini`。我在这一轮之前用
`capture_window.ps1 -Width 1280 -Height 820` 截过图，于是 ini 是 1280×820：

- 应用启动 → 记下 `ui: graph 20,66..1204,530`（1280×820 的布局）
- 探针缩到 940×640 → **应用不再记录**，日志里还是上面那行
- 探针按 `1204,530` 算点击坐标 → 真实图形只有 `864,350`
- 三次点击里两次落在图形外：`(671,354)` 掉在图形下沿以下，`(967,261)` **掉进 OUTPUT 滑块列**
- 结果只有第一个点，而那次点击其实还顺手把输出增益改了

**验算对上了。** 真实布局 + `widehighs=1` 时，x=316 → `u=(316-20)/844=0.3507` →
`t=u^(2/3)=0.4973` → `f=20·10^1.4919=`**620.8 Hz**，正是日志里那个孤零零的点。
不是巧合，是同一套映射。

**它当时仍然报 PASS**，因为断言只有 `changed AND filters > 0` —— 对「点中图形」和「点空」
都成立。**断言太弱，等于没有断言。**

两处都修了：

1. **应用侧**：把布局记录抽成 `logLayout(App&)`，在 `WM_SIZE` 里也调一次。日志本来就该描述
   **现在这个窗口**，而不是启动时的那个窗口 —— 这是日志存在的意义。
2. **探针侧**：取**最后一行** `ui: graph`，并断言 **3 次点击 = 3 个点**。

修完在**故意把 ini 设成 1280×820**（即复现条件）下验证：

```
graph 20,66 .. 864,350   (844x284)   [4 layout log line(s), using the last]
points on the curve   = 3  (three clicks were posted)
RESULT: PASS - the UI changed what Equalizer APO reads
```

日志里 4 行布局：3 行是启动时 1280×820 的（窗口建立 + 恢复 ini 尺寸各触发一次 `WM_SIZE`），
第 4 行是探针缩放后的 940×640。旧代码取第 1 行，新代码取第 4 行。

### 这一轮的教训

1. **用户对界面的描述是一手证据，但「已经有显示了」可能是他以为有。** 那个下拉框和输入框在
   同一屏上互相矛盾，这条矛盾本身就是线索 —— 顺着它才找到 `sel = 0`。
2. **删掉一个重复的东西之前，先确认被保留的那个真的做了这件事。** 差一点就把唯一的指示器
   删了，只剩一个永远显示 `<current>` 的下拉框。
3. **探针报 FAIL（或数字变了）时先怀疑探针 —— 但也要真的去算。** 这次不是靠"感觉像 flake"
   收场的，是把 `620.8 Hz` 从点击坐标反算出来对上了，才敢说不是回归。
4. **「某种变化发生了」不是断言。** 一个探针必须断言它自己制造的那件事。

### 回归

- `ez_verify`：**passed 104, failed 0**，最差 0.0000 dB
- 发射矩阵：**5 passed, 0 failed**（最差 0.313 dB）
- `config.txt`：**逐字节未变**（263 B，`40B3C905…4840B`）
- `ui_probe`：**3 次点击 = 3 个点**，613 B，**PASS**（并在 ini=1280×820 的复现条件下同样 PASS）
- `presetname_probe`（新增）：`Flat` 存活列表重建，`Edit` 控件 = 0，**PASS**
- `saveas_probe` / `outslider_probe` / `latency_probe`：**PASS**（写入 11.2 次/秒，0 错误）
- 编译器警告：**0**（三个目标）
- 界面截图：`out\ui-20261014-192842.png`（1280×820，选中 High Shelf 的面板）、
  `out\ui-20261014-193613.png`（940×640，默认尺寸）

---

## 第七轮：图标，以及一次性能自查（2026-10-14）

> 下一步给咱们的 EzEQ 打个 icon，不要裸奔对吧。同时你运行一次自查审阅，重点是性能方面，
> 包含有无内存泄漏等长期运行问题。

### 1. 图标：54 KB → 6.4 KB

用户给的是 `icon\eq_icon.ico.zip`，里面一个 6 帧的 ICO（16/32/48/64/128/256，全 32bpp），
54199 B。用户接着要求压缩，"压成像素的都没关系"。

**第一版做法是错的，而且错得有价值。** 我写了个脚本把每帧用 `System.Drawing` 重新编码成 PNG，
以为能小很多。实测结果**每一帧都变大了**（16×16：399 → 1158 B），128 那帧还直接抛异常。

原因是我把目录项里的 `32 bpp` 当真了。**64×64 的 32bpp 原始 DIB 是 64×64×4 = 16384 B，
而那一帧只有 3003 B** —— 所以这些帧**本来就是 PNG 压过的**，`bpp` 字段对 PNG 帧没有意义。
一个已经压好的文件，重新压一遍只会因为换了编码器而变差。

**正确的杠杆是分辨率，不是编码。** 128 和 256 两帧就占了 47778 / 54199 B。新的
`tools\make_icon.ps1` 把保留的帧**逐字节搬过来**（不解码、不重采样、不重编码），只重写长度和
偏移：

```
kept        : 16, 32, 48, 64
dropped     : 128, 256
size        : 54199 -> 6389 B  (-88%)
```

并且证明了**搬过来的东西没变**：

```
16x16   payload    399 B  字节相同=True   头部(除长度/偏移)相同=True  PNG签名=True
32x32   payload   1024 B  字节相同=True   头部(除长度/偏移)相同=True  PNG签名=True
48x48   payload   1893 B  字节相同=True   头部(除长度/偏移)相同=True  PNG签名=True
64x64   payload   3003 B  字节相同=True   头部(除长度/偏移)相同=True  PNG签名=True
```

代价说清楚：Explorer 的"大图标"(96) 和"超大图标"(256) 会拿 64 放大，会软一点。
标题栏、任务栏、Alt-Tab、文件属性页要的都是 16/32/48，**原生帧，一点没变**。

### 2. 图标进 PE：`hIcon` 不等于有图标

新增 `src\ez_app.rc` + `src\ez_res.h`（ID 共享，避免"编译用一号、加载用二号"这种
`LoadImageW` 返回 NULL 却不报错的静默失败），`tools\build.ps1` 加一步 `rc.exe`。

**关键区分：** 在窗口类上设 `hIcon` 只影响**正在运行的窗口**。Explorer、文件属性页、钉在
任务栏的快捷方式读的是 PE 里的 `RT_GROUP_ICON`。一个窗口图标完美、PE 里没有图标的 exe，
在 Explorer 里仍然是白纸。所以两者都要做，而且**不能用窗口截图去证明 Explorer 那一条**。

`hIcon` 和 `hIconSm` 也都要设：前者是 Alt-Tab 的大图标，后者是标题栏/任务栏的小图标。
不设 `hIconSm` 时 Windows 会把大图标缩下来，16×16 的位置上是一个重采样的 32×32，糊。
`LoadImageW` 带上 `SM_CXICON`/`SM_CXSMICON` 直接取对应尺寸的原生帧。

`tools\icon_probe.ps1` 三层验证：

```
[1/3] .ico 文件      6389 B, 4 frame(s)，每帧 PNG 签名 + 偏移在文件内
[2/3] shell 解析     large: 48x48 opaque 100%    small: 24x24 opaque 100%   (SHGetFileInfo)
[3/3] 窗口含外框      out\icon-window-<时间戳>.png
RESULT: PASS
```

第 2 步走 `SHGetFileInfo` —— 那是 shell 自己的答案，不是我们的推断。第 3 步必须**屏幕
BitBlt**，因为 `capture_window.ps1` 抓的是客户区（每个像素都是我们 `render()` 画的），
**永远不可能**拍到标题栏图标。放大后确认标题栏里是我们那条带节点的峰线。

体积：`EzEQ.exe` 324608 → 332800 B（+8160，即压缩后的图标）。

### 3. 性能自查：**没有泄漏**（测量，不是推断）

新增 `tools\soak_probe.ps1`，两个相位各 15 s，每 500 ms 采样 GDI / USER / 句柄 /
工作集 / 私有字节。**关键在于采样序列的走势，而不是两个端点** —— 一次性的跳变是懒初始化
（GDI+ 启动、字体加载、第一次写配置建临时文件），持续爬升才是泄漏，而只看首尾两个数字
两者长得一模一样。

结果：

| | 结果 |
|---|---|
| GDI 对象 | **25 → 25，60 次采样 min 25 max 25 spread 0**；前半 +0，后半 +0 |
| USER 对象 | 28 → 28 |
| 句柄 | 206 → 204，60 次采样里只有 1 次变化；后半 −2 |
| 工作集 | 22.8 → 22.9 MB |
| 私有字节 | 3.7 → 3.8 MB |

再加上一次更狠的：**强制 200 次重绘**，GDI 对象 24 → 25 → 25，**不涨**。
绘制路径每帧 `CreateCompatibleDC` + `CreateCompatibleBitmap` 一整个窗口大小的位图，
一次 `DeleteObject` 漏掉就会无界增长 —— 它没有漏。

### 4. 自查查出的真问题：悬停一个点，烧掉 16.6% 的一个核

重绘定时器 `kTimerRepaint = 33 ms` 的条件原来是：

```cpp
if (a.hoverBand >= 0 || a.activeKnob >= 0 || a.dragNode || a.dirty)
```

**`hoverBand >= 0` 意味着鼠标停在一个节点上就一直 30 Hz 重绘。** 而那个高亮是**常亮**的
（`drawGraph` 里的 glow 画刷是固定 alpha），所以它 30 次/秒重画的是**一张一个像素都没变的
图**。屏幕上一动不动，CPU 一直烧。

单次重绘实测：**1000×700 3.516 ms，1400×900 4.375 ms** ⇒ 30 Hz = **10.5%–13.1% 的一个核**。

A/B 实测（同机同尺寸，悬停已确认命中）：

| 条件 | 悬停时 CPU | 空闲时 CPU |
|---|---|---|
| 旧（`hoverBand >= 0` 参与） | **16.58%** | 0.13% |
| 新（去掉，改为只在真的动的时候重绘） | **0.10%** | 0.10% |

真正会自己动的东西**只有**页脚那个 `wrote ... ms ago` 计数，而且只显示
`kFooterCounterMs = 4000` 那四秒。去掉 hover 什么都不损失：高亮的出现和消失由
**转换本身**触发重绘（`onMouseMove` 里已有），不需要定时器。改完悬停 = 空闲 = **免费**。

### 5. 两个被自己测量推翻的优化猜想

我本来准备去优化"每帧分配一整张窗口位图"，**先量了一下**：

```
1000x700: 分配+释放 0.152 ms   -> 占一次重绘的 4%
1400x900: 分配+释放 0.178 ms   -> 占一次重绘的 4%
```

再量"每帧新建十几个 GDI+ Font"：

```
 4 个 Font/帧: 0.005 ms   (0%)
12 个 Font/帧: 0.010 ms   (0%)
24 个 Font/帧: 0.052 ms   (1%)     实际源码里 14 处 Font 构造点
```

**两个猜想都不成立。** 3.5 ms 基本全在 GDI+ 的抗锯齿描边/填充/ClearType 文字本身。
把它们缓存起来只值约 5%，不值得引入对象生命周期的复杂度。

**真正省下 16.5% 的那个杠杆，是"根本不要重绘"，不是"重绘得更快"。** 这也是这轮的教训。

### 6. 为了量悬停，先得让它可见

探针一开始报"悬停 0%"，而我不知道那是"悬停很便宜"还是"悬停根本没生效"——**从进程外面
这两者长得完全一样**。所以给 `onMouseMove` 加了**只在转换时**写一行的日志：

```
ui: hover band -1 -> 0   at 328,186
```

于是探针可以**断言**悬停真的命中了（`hover engaged: True`），而不是假设。

探针自己还有两个 bug，都被上面的日志抓出来：

1. **`窗口原点 + 客户区坐标` 是错的。** `GetWindowRect` 给的是含外框的窗口矩形，客户区
   原点要 `ClientToScreen`。本机 150% 缩放，偏差 **11 px（边框）和 45 px（标题栏）**，
   而节点命中半径只有 11 px ⇒ 光标永远停在节点外 31 px。改用 `ClientToScreen`。
2. **`mouse_event` 的绝对坐标和 `GetDeviceCaps(118/119)` 不是同一个量。** 改用
   `SetCursorPos` —— 它直接吃物理屏幕坐标，和 `GetWindowRect`/`ClientToScreen` 同一个空间，
   没有换算就没有换算错的机会。

还有两个我自己写的**假失败**：`hover <= idle` 当断言（那是把旧行为写进了探针），以及
`GDI 数量必须完全相等`（GDI+ 首次使用会建几个进程级对象，24→25 被判成"不恒定"）。
前者改成"悬停不得明显贵于空闲"，后者和句柄一样改看**后半段是否还在长**。

### 7. 顺手修掉的一个死分支

```cpp
if (writeConfig(a)) a.lastWriteMs = now;
else                a.lastWriteMs = now;  // 两个分支一模一样
```

语义上没错（失败也确实要退避），但写成一个 if 会让人以为两种情况被区别对待了。
合并成一句，并把"为什么失败也要盖时间戳"写清楚：不盖的话，一个写不进去的配置文件
会变成**每 25 ms 重试一次**（每秒四十次开关临时文件），而不是每 70 ms 一次。

**残留的真实风险（未改，记录在案）：** `writeConfig` 持续失败时 `dirty` 永远为真，
于是 30 Hz 重绘 + 按节流重试会**无限期**持续。有节流兜底，不是热循环，但如果
Equalizer APO 的配置目录变成只读，EzEQ 会一直重绘并把页脚停在 `pending`。
目前认为"让用户看见 pending"比"安静地放弃"更对，但这是一个有意的取舍。

### 回归（九套）

| 套件 | 结果 |
|---|---|
| `ez_verify` | passed 104, failed 0，最差 **0.0000 dB** |
| 发射矩阵 | **5 passed, 0 failed**（最差 0.313 dB） |
| `config.txt` | **逐字节未变**（263 B，`40B3C905…4840B`）全程 |
| `ui_probe` | 3 次点击 = 3 个点，613 B，**PASS** |
| `presetname_probe` | `Edit` 控件 = 0，**PASS** |
| `saveas_probe` / `outslider_probe` | **PASS**（滑块归位 unity） |
| `latency_probe` | 11.2 次写入/秒，0 错误，**PASS** |
| `icon_probe`（新） | shell 48×48 / 24×24 100% 不透明，**PASS** |
| `soak_probe`（新） | 无增长，悬停 0.31% ≈ 空闲 0.51%，**PASS** |
| 编译器警告 | **0**（三个目标） |
| `EzEQ.exe` | 332800 B（图标 +8160 B） |

**证据边界：** `soak_probe` 测的是 CPU 时间、GDI/USER 句柄、句柄数、工作集和私有字节，
没有测 GPU、磁盘 I/O 或音频线程。`latency_probe` 测的是**我们的写入频率**，
不是"感知延迟" —— 从 `audiodg.exe` 到耳朵那一段没有采集音频就量不到。

---

## 第八轮（adjacent）：动态 EQ 的可行性调研，以及 `LoudnessCorrection` 实测

> 咱们来探讨一下 Pro Q 4 里这个 Dynamic 的功能，它是如何实现的？我感觉听不太出有什么变化，
> 我们有没有必要和可能性在我们的 EzEQ 里实现这个功能？先计划给结论

**结论：不做。** 用户随后确认"价值不高，不做，先这样吧"。但调研过程带来了几条**可复用的硬事实**，
不记下来下次要重跑一遍。

### 1. Pro-Q 4 的动态是什么（官方手册）

- 本质是**多段压缩器**：按频段电平调制该频段增益
- 侧链默认取**插件输入的带限版本**（前馈，不是把滤波器输出反馈回来，所以不会自激）
- Dynamic Range 环 **−30 ~ +30 dB**，负 = 压缩，正 = 扩展；红弧是设定范围，黄条是当前实际增益变化
- **auto 模式下阈值持续跟踪信号本身**：*"threshold is constantly adjusting to the level of the
  current, band-limited trigger signal"*
- 内部软拐点；只支持 Bell / Shelving / Flat Tilt；Linear Phase 下只能用到 High 分辨率

**"听不太出变化"是设计使然，不是故障。** 四条原因：① auto 阈值自归一化，无固定参考点，
电平平稳时增益收敛成一个恒定偏移 = 静态 EQ；② 前馈 + 带限检波，窄 bell 自身频带能量少 → 检波器不动；
③ auto 的 attack/release 被**刻意**调慢调平以避免抽吸感；④ 系统级 EQ 处理的是已母带/限制过的成品，
各频段电平本就平稳 —— 动态处理器最不容易体现的场景。

截图里的 `+19.11 dB` 我**未能确定**是"设定范围"还是"实时读数"（非整数值更像
`Alt+Ctrl+滚轮`的"用增益换动态范围"联动产生的），不替它下结论。

### 2. APO 能不能做动态：不能，但 VST 门是开的

在 `EqualizerAPO.dll` 上做 **ASCII + UTF-16 双重扫描**，`Compressor` / `Dynamics` / `Limiter` /
`Envelope` / `Attack` / `Release` / `Threshold` / `Knee` **全部为 0** —— **APO 自身完全没有动态处理**
（早先在 `Editor.exe` 里命中的 `Ratio`/`Threshold` 全在 Qt6*、msvcp*、vcruntime 里，是 STL `std::ratio` 之类）。

但**`VSTPlugin:` 指令存在**，且是 `VSTPluginMain`（**VST2**，VST3 用 `GetPluginFactory`），
插件从 `<安装目录>\VSTPlugins` 加载（当前为空），**仅 64 位**
（`Library has the wrong architecture. Only %1-bit libraries are supported`），
且是**进程内宿主**（`The VST plugin %s crashed while preparing`）。Editor 侧还有 `ChunkData`。

所以真动态**技术上可行**，但代价是：VST2 SDK 已被 Steinberg 停止授权；配置里没有实时参数接口，
插件跑在 `audiodg.exe` 里，EzEQ 只能走共享内存侧信道；插件崩溃 = 音频死。
**最致命的是它会摧毁 EzEQ 现在最重要的性质** —— 画的曲线和发出的系数是同一个 `Biquad[]`，
"图和声音不一致"在结构上不可能发生；插件自带滤波器，这条不变量就没了。
**这等于复活第三轮已经放弃的那条路。**

### 3. `LoudnessCorrection` 实测（社区没有的测量）

它**官方文档为零**：配置参考只写到 1.2.1，开发者 2017 年在
[讨论帖](https://sourceforge.net/p/equalizerapo/discussion/general/thread/fb5b50cd/)里说
*"that still has to be added to the documentation"*，七年过去仍未补；
唯一描述是 Editor 的校准对话框。同一帖里开发者定性：*"The loudness correction filter
**doesn't do compression** … It is used to maintain the same perceived frequency response on
different volume levels."* 2022 年有用户质疑其曲线不对（只有质疑，**没有任何人公布过测量**）。

它唯一的输入是"主音量 vs `ReferenceLevel`"，所以**可以纯从配置侧扫**。新增
`tools\loudness_probe.ps1`（渲染）+ `tools\compare_loudness.py`（三分之一倍频程比对）。

**实测结果：**

- `(TRACE) Adding loudness correction filter` —— 真被实例化并生效，不只是字符串存在
- `State 0` 与**完全不写这行**逐带 **0.000 dB 相同** → `State` 确实是开关
- **响应与 `ReferenceLevel` 严格线性**。1.6 kHz 处：−1.22 / −2.45 / −6.11 / −12.22 dB
  对应 `ReferenceLevel` = 1 / 2 / 5 / 10，比值 **2.008 / 5.008 / 10.016**
- **形状是很宽的"中频凹陷"，不是教科书等响曲线**：20 Hz 几乎不动，1.6 kHz 挖得最深，
  16 kHz 回到最大值的约 0.83。即它拉大的是**低频与中频的相对差**：
  `ReferenceLevel`=1 时只有 **1.3 dB**，=10 时 **13.2 dB**
- **开这个功能让配置加载时间翻倍：5.6–6.5 ms → 12.5–13.5 ms**，六次运行全部一致。
  我们"重载约 6 ms"的延迟叙事在开启后会变；拖曲线每秒写 11 次时每次变成 13 ms

**边界（重要）：** 以上在 Benchmark 的**文件输出设备**上测量，该设备没有真实 Windows 主音量，
所以**无法把 `ReferenceLevel` 标定到"音量百分比 → 补偿多少 dB"**。形状与线性度是实测的，
**校准语义依然未验证**。（25 Hz 那个 +2.72 像低频端测量噪声，不为它辩护。）

### 4. 由此修正的一条建议

上一轮曾说"把 `LoudnessCorrection` 接进 EzEQ 界面性价比高" —— **降级**。因为：
① 参数语义官方从未文档化，我们也没标定出来，做成 UI 等于给用户一组**我们解释不清含义**的旋钮
（`ReferenceOffset`、`Attenuation` 尤其），与 EzEQ"每个控件都能说清它做什么"冲突；
② 它依赖声压计校准，而 EzEQ 的定位是即开即用；③ 开启后重载时间翻倍。
若要做，只能是**一个开关 + 一段校准引导**，参数留在配置文件里，并如实说明限制 —— 不该是下一件事。

### 5. 教训

1. **"听不出变化"往往就是工作原理本身。** auto 阈值自归一化 + 刻意平滑，合起来就是"没感觉"。
   在动手实现之前先问"它本该被听见吗"。
2. **官方文档的沉默不等于功能不存在。** 配置参考停在 1.2.1，`LoudnessCorrection`、
   `VSTPlugin`、`Comment` 全都没写；`(TRACE) Adding ...` 才是它真的生效的证据。
3. **扫描二进制要找两遍。** `ReferenceLevel` 做 ASCII 扫描是 0，做 UTF-16 扫描才是 1 ——
   只扫一遍会得出"这个参数不存在"的错误结论。
4. **一个退化输入也能提供信息。** PowerShell 把 `1,2,5,10,100` 当单字符串传进去（文件名成了
   `ref-12510100.00.wav`），意外反证了"`ReferenceLevel` 单调放大补偿量"。
5. **测量台会碰被测系统。** 这轮 6 次渲染，每次 2–3 秒把 `config.txt` 换成渲染前缀 ——
   用户当时正开着 EzEQ 听音，那几秒里他的音频是**没有 EQ 曲线**的。已如实告知。
   （`finally` 里恢复并校验哈希，全程 263 B / `40B3C905…4840B` 未变。）

---

# 第十轮（2026-10-19）：顶栏对半、A/B/C 配置槽、旋钮收拢 → 0.2.0

用户诉求（原话）：

> 首先咱们来看现在的预设下拉框和save/save as/delete，占用了一整个最上方的界面，缩减到一半就差不多了。剩下一半可以做一个切换配置的功能，就如proQ-4的A/B切换一样。我想要你可以有A/B/C三个配置槽让我切换，也可以沿用ProQ的这种前端切换槽样式。然后我们下方的三个旋钮现在间距有点大，实际上不需要那么大，可以向中间靠拢一点。我们优化后出的版本可以叫0.2.0，我需要它能覆盖更新（即解压到0.1.0的文件夹覆盖原文件后配置也不丢）

## 1. 顶栏：一处算几何，三处使用

原来 `layoutChildren()` 从右往左摆三个按钮、再把下拉框填满剩下的宽度，`drawHeader()` 只管画字标。
加了槽位之后，顶栏里有四组东西要排：字标、下拉框、三个按钮、三个槽。如果这三处（摆子窗口、
画槽、命中测试）各算各的，就会出现「画在一个地方、点在另一个地方」——那种故障表现成"按钮失灵"，
会把人送到错误的文件里去找。

所以新增 `headerGeometry(const Layout&)`，返回 `struct HeaderGeom { RECT preset; RECT btn[3]; RECT slot[3]; }`，
三个用途共用：

| 用途 | 位置 |
|---|---|
| 摆真实子窗口 | `layoutChildren()` |
| 画槽位标签 | `drawHeader()` |
| 命中测试 | `hitTestSlot()` |

下拉框宽度 = 顶栏宽度 × 52% − 字标宽 − 右侧固定部分，再夹在 `[120, 420]`；槽位吃掉剩下的全部。
两个半区在整个范围内都是对半的，实测：

| 窗口 | 客户区 | 预设区 | 槽位区 | 单个槽宽 |
|---|---|---|---|---|
| 940×640 | 918×584 | 116..477（**40%**） | 487..910（**46%**） | 139 px |
| 1400×820 | 1378×764 | 116..716（**44%**） | 726..1370（**47%**） | 212 px |

**字标和版本号**：副标题从 `parametric EQ` 变成 `parametric EQ    v0.2.0`。这不是装饰 ——
这个版本的安装方式是"解压覆盖"，而一次没有真正发生的覆盖，在行为改变之前和发生过的覆盖**无法区分**。
窗口里印一个构建号是验证"跑的是新程序"最便宜的手段。

## 2. A/B/C：槽不是预设

两者不能混。预设是磁盘上有名字、你主动载入的东西；槽是对比用的草稿空间。切换不碰预设库，
不写任何预设文件，预期是免费且即时的。

**最容易写错的地方是顺序**：切换时必须先把活模型折回**离开**的那个槽，再读入新槽。
反过来的话，你刚调好的曲线会被它自己的旧副本覆盖 —— 而且表面上看不出任何异常。

`switchSlot()` 的顺序：

1. `slotSet.slots[activeSlot] = model.state()`
2. `activeSlot = idx`
3. `applyState(slotSet.slots[idx])` —— 走正常 `commit`/settle 路径，所以**能听见**，不只是高亮变了
4. `fillPresetCombo()` —— 下拉框说的是"这条曲线来自哪个预设"，不跟着走就会前后矛盾
5. `logLayout()` —— 日志里的 `ACTIVE` 标记要指向真正在用的那个槽

**`currentSlots()` 必须在保存前再折一次**。编辑之后没切换过槽，模型里的东西只有模型知道；
直接从 `slotSet` 保存会把切换那一刻的旧副本写回去。这是"最后 10 秒的修改丢失"类 bug 的经典形态。

**槽从一开始就是独立的**，从没碰过的槽是平直的，不是"你离开时那条曲线的副本"。这是个取舍：
想要 B 以 A 为起点，把 A 存成预设再切到 B 载入。理由是不这么做的话，用户永远没法得到一个**空**的 B。
这条写进了 `package\README.txt`，因为它是用户会疑惑的行为，不是实现细节。

### 持久化：v1 → v2

`EzEQ.state` 从单个 `State`（644 B 内容 + 4 B 头 = 648 B）变成 `SlotSet`（8 B + 3×636 = 1916 B + 12 B 头 = 1928 B）。
`kStateVersionNewest = 2`，`kStateVersionSingle = 1`。

`loadSlots()` 的升级路径：读到 v1（`size == sizeof(State)`）就把那一个 `State` **复制进全部三个槽**，
`activeSlot = 0`。这样"解压覆盖"不会丢曲线，也不会让某个槽打开是空的。

**实测（手搓的 648 B v1 文件 → 0.2.0）：**

```
state: read v1 (single State) - copied into all 3 slots
state: slots loaded from disk=1  active=0  points=3  outGain=-2.00 dB
```

界面正确显示 3 个点（100 Hz +6、1 k −4、8 k +5）与 Output −2.00 dB。
退出后重写为 v2：**1928 B，magic `0x51457A45`，version 2，size 1916，activeSlot 0**。

## 3. 旋钮：多出来的宽度只买到距离

三列原来平分剩余宽度。940 客户区下：`left = panel.left+166 = 174`，`avail = 910-174-10 = 726`，
`each = 242` —— 相邻中心相距 **242 px**。而半径被**面板高度**钉死在 34 px（`ringSpace/2` 与 `each/2-6` 取小，
`ringSpace` 只取决于高度）。所以多出来的宽度买到的是距离，不是大小。

现在单列上限 `kKnobColMaxW = 140`，整组在**旋钮区**内居中（不是整个面板内 —— 面板左边还有类型下拉和两个勾选框，
在它们和面板右缘之间看才平衡）。

**实测（日志 `ui: knob`，客户区 978×644）：**

| 项 | 值 |
|---|---|
| 列宽 | 140 px |
| **相邻中心间距** | **140 px**（原 242 px） |
| 半径 | 34（未变，受高度限制） |

## 4. 0.2.0 的覆盖升级

`make_package.ps1` 加了**两道**闸门，因为"解压覆盖"这个安装方式有两个方向的危险：

1. **包内不得出现用户数据**（`.state` / `.ini` / `.log` / `.fzeq`）。一旦哪次构建把开发者本机的
   `EzEQ.state` 带进包里，覆盖就会把用户曲线换成开发者最后打开的那条 —— 而且是**永久**的，没有副本可回。
2. **覆盖升级必须保住用户数据**。这道闸门不是断言，是**真的做一遍**：把上一个发行版的 zip
   解到临时目录，植入真实的 648 B v1 存档 + `EzEQ.ini` + 一个预设，按文档 `Copy-Item` 覆盖，
   然后逐文件比对哈希。

实测输出：

```
upgrading from: EzEQ-0.1.0-win64.zip
seeded EzEQ.state from ...\dist\EzEQ-0.1.0  (648 B)
planted 3 user file(s): EzEQ.ini, EzEQ.state, My Curve.fzeq
[ok]   EzEQ.ini survived byte-identical
[ok]   My Curve.fzeq survived byte-identical
[ok]   EzEQ.state survived byte-identical
[ok]   EzEQ.exe was replaced with the new build
```

产出 `dist\EzEQ-0.2.0-win64.zip`（183958 B）。

## 5. 教训

1. **闸门自己会写错两次，而且第二次是"静默通过"。** 第一版把所有文件都纳入哈希，于是把
   *被正确替换掉的新 `EzEQ.exe`* 报成"被升级篡改"。改成只保护用户数据后，又用了
   `Where-Object $isUserData`，其中 `$isUserData` 写着 `param($f)` —— `Where-Object` 调用脚本块时
   **不传参数**，`$f` 恒为 `$null`，条件全假，**一个文件都没匹配**。它打印了
   `[ok] EzEQ.exe was replaced`，没有任何一行用户数据被检查，**整体通过**。
   现在闸门断言植入的文件数 ≥ 2，做不到就抛错 —— "没检查任何东西"必须表现为失败。
2. **证伪失败不等于被测对象有问题，也可能是证伪方法不成立。** 修完上面那条后我把
   `EzEQ.state` 放进 `package\` 目录做证伪，闸门没响。原因不是闸门瞎，而是
   `make_package.ps1` **只按白名单拷贝 5 个文件**，`package\` 里的杂物根本不会进 stage。
   正确做法：拿同一段表达式去跑一个**已知含脏文件的目录**（`dist\EzEQ-0.1.0`）——抓到 4 个
   （含用户真实存过的 `Tango 40s.fzeq`），对干净 stage 抓 0 个。
3. **一个什么都没检查的测试，打印出来和通过一模一样。** 这是本轮最贵的教训，两条独立的路
   都通向了它（闸门的空集合、证伪的无效输入）。判据是：**这个测试有没有可能失败？** 如果构造不出
   让它失败的输入，它就不是测试。
4. **肉眼测量不可靠，像素测量才行。** 我看截图时判断"A/B/C 字母没有居中"，还准备去改代码。
   实际扫像素：B 的字形中心 697.0 对框中心 697.5，C 是 838.5 对 839.5 —— **居中的**。
   我看到的偏差是橙色激活边框被当成了字形（A 那个"133 px 宽的字形"就是边框本身）。
5. **一次跳变不是泄漏，判据要能区分形状。** `soak_probe` 第一次跑报
   "handles 后半段涨了 23"。复跑不复现，而且失败那次**终值 206 与通过那次 208 是同一个稳态**，
   只是起点是 183 —— 也就是一次"追赶稳态"的懒初始化落在了后半段。原判据"后半段净增长 > 0"
   无法区分"一个 +25 的台阶"和"持续爬升"，现在改成数**后半段向上的样本数**，
   超过 2 个才判泄漏（干净运行全程 60 个样本里只有 0 或 1 个样本变化）。
6. **同一件事的判据写两处就会漂移。** 最小窗口原来是 `windowSizeLoad()` 里的字面量 `520`，
   现在 `WM_GETMINMAXINFO` 也要同一个数。两处各写一遍的症状是"保存的尺寸恢复出来比允许的还小"，
   看起来像布局 bug。现在只有一个 `kMinWindowW/H`（`ez_platform.h`）——
   而且 `SetWindowPos` **不**走 `WM_GETMINMAXINFO`，所以两个入口都真的会被用到。
7. **`kAppVersion` 放在副标题里，而不是 About 框。** 覆盖升级的最大风险是"以为覆盖了其实没有"，
   而这个状态在行为改变之前不可观察。印在窗口里，一眼就能确认。
8. **`SetForegroundWindow` 对后台进程是"建议"，而且会静默失败。** `soak_probe` 靠**真实光标**
   悬停来测量功耗，所以窗口必须在那个屏幕点上可见。三次运行里有一次光标落到了别的窗口上，探针报
   `the hover never engaged`。我先加了"重试 3 次 + `SetForegroundWindow`"，**仍然三次全落空** ——
   因为那个 API 只在调用者已拥有前台时才生效，其余情况返回 `FALSE`，而我忽略了返回值。
   现在改成 `ShowWindow(SW_RESTORE)` + `SetWindowPos(HWND_TOPMOST)`，确认命中后立刻
   `HWND_NOTOPMOST` 降回，桌面留给用户的样子不变。改完**首次就命中**。
   附带发现：光标从未进入窗口时句柄是 **183**，进入后稳定在 **207–208** —— 那 25 个句柄是进程级
   的输入基础设施，一次性建立后不再增长（60 个样本里只有 0 或 1 个样本变化）。所以最初那次
   "后半段 +23" 是**追赶稳态**，不是泄漏；判据也随之改成数"后半段向上的样本数 > 2"。

9. **一个探针报的 FAIL，可能既不是应用的问题、也不是探针逻辑的问题，而是环境。** 这一轮里
   同一个 `soak_probe` 报过三种 FAIL：句柄增长（判据太粗）、悬停未命中（环境 + API 语义）、
   GDI 不恒定（更早一版的端点比较）。三次都不是 EzEQ 的缺陷。**结论是：一个"性能/泄漏"类的
   FAIL，在找到可复现的因果链之前不要写进结论** —— 复跑、看形状、看它有没有可能失败。

---

## 第十一轮：顶栏比例修正 + 窗口位置记忆（0.2.1）

### 项目维护者提的三件事

1. A/B/C 占地缩到现在的 2/3，左边的预设下拉框放大。
2. 记住窗口位置，每次启动不用再拖动。

### 1. 顶栏：问题不在数值，在求值顺序

0.2.0 的公式是 `comboW = headerW * 52% - 字标 - 右侧固定`，槽位吃剩下的。这条式子**天然让槽位
缩不下去**：想加宽下拉框只能加宽整个左半区，而 52% 已经贴着中线。所以"槽位太大"不是把 52 改成
别的数能解决的 —— 是求值顺序错了。

改成先算槽位：`slotTotal = headerW * 31%`（单个槽上限 150 px），
`comboW = headerW - slotTotal - 336`，其中 336 = 字标 108 + 间隔 6 + 三按钮及间隙 218 + 槽前内缩 4。

实测（直接读日志的 `ui: header preset` / `ui: slot N rect`，不是目测）：

| 客户区 | 下拉框 | 三槽合计 | 单槽 | 槽位 ÷ 0.2.0 |
|---|---|---|---|---|
| 918 | 143 → **287**（2.0×） | 423 → **279** | 139 → 91 | **65.96%** |
| 1378 | 382 → **604**（1.58×） | 644 → **422** | 212 → 139 | **65.5%** |

两个 2/3 不是手调凑出来的：31% 来自 0.2.0 实测的 46.9% / 47.3% 乘以 2/3。

两个夹取都真的会走到：窄窗（660 窗口 = 638 客户区）下拉框触底 120，此时槽位让出宽度；宽窗单个槽
到 150 封顶，剩余宽度留给下拉框 —— 这正是"下拉框可以放大"这条要求的意思。

### 2. 窗口位置：三个容易写错的地方

**（a）`GetPrivateProfileIntW` 不能表示负数。** 坐标本来想用两个整数键，但左副屏的 x 就是负的，
而这个 API 解析失败会退回默认值 —— 结果是窗口悄悄跳回主屏，而且是**静默**的。改成存一个
`"x,y"` 字符串。尺寸那两个键能用 0 当"没存过"的标记，正因为其唯一不合法的取值就是 0；坐标
没有这个性质，这是同一个技巧不能照搬的原因。

**（b）越界校验必须用 `MONITOR_DEFAULTTONULL`。** 用 `MONITOR_DEFAULTTONEAREST` 会把"这块屏
没了"答成"最近的那块"，而那正是窗口跑到屏幕外的成因 —— 一个用来防止 bug 的调用如果选了
nearest 语义，它本身就是那个 bug。判点取标题栏中点而不是左上角：角可以合法地在屏幕外。

**（c）保存要 `GetWindowPlacement().rcNormalPosition`，不能 `GetWindowRect()`。** 最大化时后者
给的是整块屏，存下来下次会开出一个"和屏幕一样大但不是最大化"的窗口 —— 没有还原按钮，原来的
尺寸也丢了。

配套决定：校验失败时静默回退到默认位置，但**写日志**。因为"它忘了我的位置"和"那个位置已经
不存在了"这两件完全不同的事，从用户视角看一模一样，而后者值得一句解释。

`tools\winpos_probe.ps1`，18 项断言全过：移到 300,180 关闭后**精确**重开在 300,180；三个越界
坐标（`99999,99999`、`-3000,-3000`、`60000,-60000`）**都被读到并被拒**；最大化关闭后按最大化
前的 940×640 非最大化重开。每条越界用例都额外断言日志里出现了 `rejected` —— 否则"程序根本没
读 ini"和"读到并拒绝了"会得到同样的 PASS。

### 工具链又踩到两个坑

- **`FindWindowW` 在这个环境里对任何窗口都返回 0**，而 `Process.MainWindowHandle` 有效。其它
  探针全部用后者，只有新写的 `winpos_probe` 用了前者，于是 40 次轮询全落空、报"窗口从未出现"。
  类名（`EzEQ_MainWindow`）和标题都核对过是对的。原因没查清（窗口站隔离与 interop 命名细节都
  可能），但"哪个能用"这个观察足够选方法了。
- **测试替身必须保证被测代码真的读到了它。** `winpos_probe` 第一版往 ini 里写 `pos=...` 却没写
  `[window]` 段；`WritePrivateProfileStringW` 是**按段查找**的，所以那个值等于不存在，测试 3
  （越界拒收）会在什么都没验证的情况下全绿。现在 `Set-SavedPos` 会确保段头存在，并且断言日志里
  出现 `rejected`。**一个能通过的测试，和它什么都没检查，打印出来是一样的。**

---

## 第十二轮：滚轮跟随指针（0.2.2）

### 项目维护者报的现象

"鼠标悬浮在某个旋钮上（边框变色）时，我需要能用滚轮控制当前悬浮旋钮，而现在经常误调到另一个滚轮。"

### 根因：`onMouseWheel` 里根本没有旋钮分支

读代码就很清楚 —— 滚轮只有两个目标：

```
hitTestNode(...)  ->  命中曲线上的节点就用那个节点
                  ->  没命中就用"当前选中频段"，改它的 Q
```

三个旋钮一个都没被问过。所以指针停在 `GAIN` 上滚滚轮，改的是 `Q`，隔了两列。

这也解释了为什么是"经常"而不是"总是"：滚 `Q` 的时候它恰好是对的。

### 为什么这个 bug 该被当成设计问题，不只是漏写一个分支

旋钮**悬停时边框会变色**。那是界面对用户的一句承诺："你现在驱动的是这个控件。"滚轮从来没问过它
就动手改别的 —— 承诺和行为脱钩，比一个单纯没实现的快捷键更糟，因为用户会先去怀疑自己的手。

所以修法不是"加一个 if"，是把命中顺序倒过来：**先问旋钮，旋钮命中就独占滚轮并 `return`**。

| 指针位置 | 滚轮做什么 |
|---|---|
| 任一旋钮列 | 该旋钮：`FREQ` ×1.15/格、`GAIN` ±0.5 dB/格、`Q` ×1.12/格 |
| 曲线上的节点 | 那个节点的 Q（不变） |
| 图内空白 | 选中频段的 Q（不变） |
| 图外、且不在任何节点上 | **什么都不做**（新增） |

最后一行是同一类问题的另一半：原来指针停在顶栏、频段标签行、类型下拉框上滚滚轮，也会悄悄改
选中频段的 Q。"我没在碰的控件动了"这件事，发生在旋钮上和在顶栏上是同一个毛病，所以一起堵掉。
节点判定比图框稍宽容 —— 停在 20 Hz 的点仍然整颗都能抓住。

### 两个数值细节

**（a）按比例而不是按符号。** 原来 `delta > 0 ? 1.12 : 1/1.12`，只看符号。精密触控板发的是
整格的分数（如 ±30），那样会让它一次跳一整格。改成 `pow(1.12, delta/120.0)`：整格还是 1.12，
手感零变化，触控板则平滑。

**（b）`GAIN` 用加法而不是乘法。** 频率和 Q 是对数感知的量，乘法步进在天上和地下感觉一致；
dB 本来就是对数单位，再加乘法就绕了一层。所以 `GAIN` 是 `+0.5 dB/格`。

`Shift` 一律 ×0.2（与拖动一致）；`Ctrl+滚轮` 一律是斜率 —— 斜率属于频段，不属于某一个旋钮，
让它只在 `Q` 上生效反而要求用户记住一件没道理的事。

### 探针：不碰存档布局的差分法

`tools\knobwheel_probe.ps1`。难处是"怎么知道哪个参数变了"—— 正常做法是照 `ez_state.cpp` 写个
解析器，但那样每加一个字段探针就得跟着改，而**按偏移读错字段的探针会非常自信地汇报错误的
字段**。

改成差分：同一个点击跑两遍（起点都是删掉存档的平直状态，所以频段完全一致），一遍不滚、一遍滚
三次格，然后按 4 字节字比较两个 1928 B 的存档。

于是三条断言都不需要知道结构：

1. 只有**一个**字变了 —— 滚轮只动了一个参数，没顺带动曲线；
2. 三个旋钮改的是**三个不同**的字 —— 它们真是三个控件；
3. 每个字变化的**幅度**正好是那个旋钮该给的：×1.15³、+0.5×3、×1.12³。

实测（客户端 918×584，三个旋钮中心 397/537/677,483）：

| 滚轮位置 | 变化的 offset | 值变化 |
|---|---|---|
| `FREQ` | 32 | 632.4555 → 961.8858，×1.5209 |
| `GAIN` | 36 | −1.4085 → 0.0915，+1.5000 |
| `Q` | 40 | 1.0000 → 1.4049，×1.4049 |

32/36/40 正好是 `freq` / `gainDb` / `q` 三个 float，顺序与面板一致。

### 它确实能失败

拿 **0.2.1 的 exe** 跑同一个探针：

```
[1] FREQ  恰好一个字变了  offset 40: 1.0000 -> 1.4049   x1.4049 (want x1.5209)   FAIL
[2] GAIN  恰好一个字变了  offset 40: 1.0000 -> 1.4049   +0.4049 (want +1.5000)   FAIL
[3] Q     恰好一个字变了  offset 40: 1.0000 -> 1.4049   x1.4049 (want x1.4049)   PASS
[4] three distinct offsets: 40, 40, 40                                          FAIL
[5] header: changed: 40                                                          FAIL
```

三行 offset 全是 40 —— **那个 bug 被原样复现出来了**，包括"滚 Q 时是对的"这一条。一个只会在
修好之后通过的探针，和它什么都没检查，在输出上是一样的；这一步才是它可信的原因。

### 工具链

- PS 5.1 处理含中文且带引号的长 `-Command` 会解析失败（文本按 ANSI 解码后出现意外 token）。
  文档改动改用 `edit` 工具，不再用 pwsh 做字符串替换。
- `Check` 函数里 `return $ok` 会把 `True` 漏进输出；而 `Check (label -f a, b) (detail)` 这种写法，
  `-f` 会把逗号右边一起吃掉，导致布尔值根本没传到 `$ok`。断言的参数要**先算成变量再传**。

## 第十三轮：形式与斜率两个平级下拉框 + 96 dB/oct + 电源符号（0.2.2 内改）

项目维护者的原话分两段：先是"slope 12db/oct，这个在 ProQ 里实际是一个选项，最多可支持 96db/oct，
曲线也有相应变化"，然后是"曲线形式……会有个小的符号来表示，便于理解……把曲线形式和 Slope 做成
两个平级的下拉框，而 Band Enable 其实只需要做一个开关标识"。接下来补充："Band 1/Band 2 的标题
可以不要，现在本身就会在激活的点位有外框显示"。最后给了一张电源符号图："你的开/关可以用这个
符号（亮/灭表示）"。版本号**不动**，仍为 0.2.2。

### 一、96 dB/oct 是真的，不只是列表里多一项

"下拉框里能选 96"和"滤波器是 96"是两件事，中间隔着级联段数、阶数上限、以及一个很容易踩的
下标陷阱。

`src\ez_biquad.h`：

| 位置 | 原来 | 现在 | 为什么 |
|---|---|---|---|
| `MAX_STAGES` :67 | 4 | **8** | 96 dB/oct 的切分是 16 阶 = 8 段；Bell 96 也要 8 段 |
| `cutOrder` 上限 :151 | 8 | **16** | 同上；奇数阶仍在 `.5` 段用一阶节收尾 |
| Bell/Cut 斜率表 :89,:91 | 6 档，止于 48 | **7 档，96 追加在末尾** | 见下 |
| Shelf 斜率表 :90 | 4 档，止于 48 | **5 档，96 追加在末尾** | 见下 |

**96 是追加（append），不是按大小插入（insert）**，这是这一轮最容易写错的一行。斜率档位在存档
（`EzEQ.state` v2）和预设里存的是**步进下标**，不是 dB 值。若把 96 插到 48 后面变成
`{6,12,18,24,36,96,48}`，所有存过 48 dB/oct 的频段会在下次打开时变成 96 —— 一个排序上的
"整齐"换来全库预设静默变形。追加则老下标含义全部不变，新档位落在 6（原"越界"位置）上。

代价是 `MAX_POINTS(24) × MAX_STAGES(8) = 192` 个 biquad 的系数与状态，约 192 × 5 个 float 的状态
加系数，仍在几十 KB 量级，可以忽略 —— 注释写在了 :64。

实测（`ez_verify` 109 项，新增 96 两项）：

```
LowCut 80 Hz slope 96      -> 96.34 dB/oct, 8 sections
Bell +6 dB @ 1 kHz Q 1.0 slope 96 -> sec=8  max err 0.0000 dB
HighShelf 8 kHz +6 dB slope 96    -> sec=8  max err 0.0000 dB
```

### 二、两个下拉框，同一行

面板左端现在是 `[形式 ▾] [斜率 ▾] [⏻]` 一行。斜率列表**按形式重建**：

| 形式 | 档数 | 值 |
|---|---|---|
| Bell | 7 | 6 / 12 / 18 / 24 / 36 / 48 / **96** |
| Low Shelf、High Shelf | 5 | 6 / 12 / 24 / 48 / **96** |
| Low Cut、High Cut | 7 | 6 / 12 / 18 / 24 / 36 / 48 / **96** |
| Notch、Band Pass、Tilt | 1 | 12 |

`refreshSlopeCombo`（`src\ez_ui.cpp:767`）在建列表时用 `a.syncing` 挡住递归，并且**改形式时必须
把 `slopeStep` 夹紧**（`kIdTypeCombo` 分支里先 `clampi` 再 `refreshSlopeCombo` 再 `commit`）。
不夹紧的话，一个停在 96（下标 6）的 Bell 切成 Notch 会带着下标 6 去索引只有一项的表。

**只有一个档位的形状，下拉框是灰掉的，但仍然显示 12。** 第一版写的是"不可选就清空选择"
（`CB_SETCURSEL` 传 -1），`shape_probe` 直接把它抓出来了：空白且灰掉的框读起来是"这个频段没有
斜率"，而 Notch 就是 12 dB/oct，永远都是。灰掉的含义是"不能改"，不是"没有"。修完之后
`refreshSlopeCombo` 里那句注释是这么写的：`Disabled means "you cannot change it", not
"there is nothing here".`

### 三、形式下拉框前面的小图标

"Low Shelf" 和 "High Shelf" 的差别只在哪一端抬起，名字说不出来。所以每项前面画一条 20 像素的
响应缩略图，用同一套闭式公式（`shapeGlyphY`，`src\ez_ui.cpp:822`）：Bell 是高斯、搁架是 logistic、
切分是同一个 logistic 但陡一倍、Notch/BandPass 是窄的高斯、Tilt 是直线。

**这里踩了一个值得写下来的坑**：最早的版本按每像素一个采样点画，18 像素就是 18 个点。Bell 的
峰宽不到 2 像素，18 个采样点里只有一两个落在峰上，折线于是把峰切掉、两侧留下假的起伏 ——
**一个完全正确的曲线公式，被采样率画成了波浪**，看起来像"Bell 的图标画错了"。

修法是把采样提到每像素 3 个（`paintShapeGlyph`，`src\ez_ui.cpp:851`）。教训不是"多采样一点更好看"，
而是：**图标是对形状的一句断言，欠采样的图标是一句假话，不是瑕疵**。用户靠这个图标判断"这是不是
我要的形状"，所以它必须比曲线本身更保守地采样，而不是更省。

顺带把三个形状的陡度重新拉开：切分从 ×16 提到 ×26（一个台阶而不是一条斜坡），Bell 的高斯
从 0.030 放宽到 0.090（否则和 BandPass 的尖峰分不开），BandPass 收到 0.012。

### 四、`Band` 复选框改成电源符号

项目维护者给了图：圆环 + 顶上一竖，亮/灭表示开/关。做成 `BS_OWNERDRAW` 按钮而不是自绘矩形，理由是
**它仍然是一个按钮**：能拿键盘焦点、`BM_CLICK` 能点、辅助功能里是"按钮"而不是一块画。自绘
矩形要自己实现这三件事，而且已经有旋钮在手绘了，不必再加一个。

画法（`paintPowerButton`，`src\ez_ui.cpp:952`）：圆角方块 + 300° 圆弧 + 一条竖线。那 300° 的起点
是 300 而不是别的数，因为 GDI+ 里 0° 在 +x、角度顺时针走，从 300° 画 300° 正好把缺口留在 270°
（正上方）；写反了缺口跑到六点钟，竖线就穿到环的背面去了。

**状态只存在模型里**。原来的实现读 `BM_GETCHECK`，现在按钮没有 check 状态，`WM_COMMAND` 直接
翻转 `band.enabled`；`refreshControls` 也从 `BM_SETCHECK` 改成 `EnableWindow` + `InvalidateRect`。
两个地方都记着"开没开"，是它们迟早不一致的写法。

颜色用频段自己的颜色（`bandColor(selIndex(s))`），亮 = 在链路里，灭 = 不在，且灭时连边框都不画 ——
没有文字标签的情况下，"有没有边框"就是"能不能点"的唯一线索。

### 五、删掉的两样东西，和一个被它们藏住的 bug

面板顶部原来有两行：`BAND 2  slope 48 dB/oct` 的信息行，和一条按频段编号排开的标签条
（`[1 Bell][2 Bell]…`）。项目维护者说标题不要了，理由给得很准：**选中的点本身就有外框**。

两行删掉之后腾出 26 + 24 像素给曲线和旋钮，但立刻暴露了一个纯几何的 bug：旋钮环是按
`box.top` 定位的，标签是按 `box.bottom - 14` 定位的 —— 盒子一变高，**两者各走各的**，环贴到面板
顶端、标签留在面板底端。这不是删东西删坏的，是原来就有两个锚点在同一个视觉对象上。

改成把环 + 标签当成**一组**来居中（`knobGeometry`：`groupH = radius*2 + 1 + labelH`，
`groupTop = box.top + (h - groupH)/2`），标签锚在 `cyc + radius + 1`。教训：**一个视觉对象只能有
一个锚点**；两个锚点在盒子尺寸不变时看起来完全正常，所以它能一直藏到有人动高度的那天。

同一个道理也解释了信息行为什么该删：`BAND 2`、标签条的高亮、点上的外框，是三处对同一件事实
（哪个频段被选中）的陈述。上一轮预设名下拉框的 bug 教的也是这条 —— 一件事只有一个所有者，
多出来的副本迟早有人忘记更新。

### 六、探针：断言的是驱动文件，不是屏幕

`tools\shape_probe.ps1`，26 项断言。关键决定是**拿 `C:\Program Files\EqualizerAPO\config\EzEQ.txt`
当断言靶子**，而不是截图或日志：屏幕上的曲线和文件里的系数由同一套设计算出来，只验屏幕的探针
在"发射路径完全忽略斜率"时照样通过。

驱动文件里每个点都带一行注释（`src\ez_apo.h:218`）：
`# point 0: Bell 1000.0 Hz +6.00 dB Q 1.000, 96 dB/oct`，后面跟 `Filter: ON IIR …` 若干行。于是
"选了下标 6"能被验成"文件里写着 96 dB/oct 且真的级联了 8 段"。

| 下标 | 期望 dB/oct | 期望段数 | 实测 |
|---|---|---|---|
| 0 | 6 | 1 | 6, 1 段 |
| 1 | 12 | 1 | 12, 1 段 |
| 2 | 18 | 2 | 18, 2 段 |
| 3 | 24 | 2 | 24, 2 段 |
| 4 | 36 | 3 | 36, 3 段 |
| 5 | 48 | 4 | 48, 4 段 |
| 6 | 96 | 8 | 96, **8 段** |

外加：Low Cut 96 也是 8 段；Notch 列表收缩为 1 且**选中 0**；Tilt 两项段、列表 1 项；切回 Bell
后列表恢复 7 项且步进停在**被夹紧后的 6 dB/oct**（不是切走之前的 96）；电源开关关掉后文件里
`Filter: ON IIR` 归零，再开回来恢复。

### 七、它确实能失败

拿改动前的 `dist\EzEQ-0.2.2\EzEQ.exe` 跑同一个探针：

```
FAIL  the slope dropdown exists                     hwnd 0
FAIL  item 6 is 96 dB/oct with 8 section(s)         item 6 -> 12 dB/oct, 1 section(s)
PASS  item 1 is 12 dB/oct with 1 section(s)         item 1 -> 12 dB/oct, 1 section(s)
FAIL  the 96 dB/oct option emits 8 sections         1 sections
FAIL  a 96 dB/oct Low Cut is 8 sections             1 sections
```

`item 1` 那一行**在旧版上也 PASS** —— 因为旧版根本没有斜率控件，选什么都没人理，默认就是 12。
这和上一轮"只验证滚 Q 是对的那一条"是同一种现象：**一个"碰巧对"的用例不能算证据**，它的价值
只在于给其余用例当对照组。

### 八、三层的数

| 层 | 命令 | 结果 |
|---|---|---|
| 设计 | `build\ez_verify.exe` | **109 通过 0 失败**，最差曲线-输出误差 0.0000 dB |
| 发射 | `verify_all.ps1` 的 emitter matrix | 5 个预设全过，最差 0.313 dB（27 Hz，10 Hz 附近的固有误差） |
| 界面 | 11 个探针 | 全部退出码 0；`shape_probe` 26 项、`knobwheel` 11 项、`winpos` 18 项 |

`verify_all.ps1` 只跑前两层，界面探针要单独跑 —— 这一点写进了 README，因为"ALL PASSED"很容易
被读成"什么都验过了"。

### 九、工具链

- **PS 5.1 里 `(int)[Type]::Method()` 解析不了**：解析器把第二个方括号当成 `[int]` 的下标，报
  "数组索引表达式缺失"。要 `[int]([Type]::Method(...))` 或先赋给变量。探针里收成了
  `Combo-Count` / `Combo-Sel` 两个小函数。
- **`Check ("a{0}b{1}" -f $x, $y) $bool $detail` 会报格式错误**：`-f` 把逗号右边全吃掉，只剩一个
  占位符没填。标签必须先算成变量，和上一轮那个 `Check` 的坑是同一个家族。
- **`[IO.File]::ReadAllText('out\x.txt')` 不吃 `Set-Location`**：.NET 用进程工作目录，PowerShell 的
  位置是另一回事。跨目录一律写绝对路径。
- 下拉列表的展开窗口是**另一个窗口**，`PrintWindow` 永远抓不到它。要看它长什么样，只能
  `CB_SHOWDROPDOWN` 之后从屏幕 DC `CopyFromScreen` 那个矩形（`out\dropdown-open.png`）。
- 每跑一次界面探针都要备份 / 还原 `config.txt` **和** `EzEQ.txt`，并在 `finally` 里比哈希 ——
  探针改的是**正在生效的音频链路**，不是沙盘。
### 十、空状态：一个没有答案的控件不能显示答案

删掉标签条之后，平直曲线（还没点过任何点）的状态第一次变得显眼，于是三个问题一起露出来：

**（a）提示文字压在 0 dB 线上。** `单击曲线添加节点` 原来直接画在图的正中，而图的正中就是 0 dB
那条亮黄色 2 px 曲线。灰字压在黄线上，两头都读不清。改成先 `MeasureString` 量出文字，在它背后
填一块圆角底板（`Color(232,22,24,30)` + 1 px 描边），再把字居中画在板上 —— **量而不是猜**，
所以底板永远贴合这句话，换语言也不会露馅。

**（b）三个旋钮整块消失。** `drawPanel` 在没有选中频段时直接 `return`，留下 300 px 的空白矩形，
看起来像渲染失败。改成仍然画三个环，灰色的边、没有数值弧、没有指针、数值位置显示破折号 `—`。
这条和斜率下拉框那条是同一条原则：**灰掉 = 你不能改，不是 = 这里没有**。FREQ/GAIN/Q 永远是一个
频段拥有的东西，只是现在还没有频段。指针必须一起去掉 —— 停在 12 点的指针是在声称一个读数。

**（c）空白下拉框显示 "Bell"。** 这个最阴。没有频段时日志明确写着 `sel -1`（两个下拉框都是空
选择），但截图里它们显示 "Bell" 和 "6 dB/oct"。原因是 `paintComboItem` 里这一行：

```cpp
const UINT item = (dis->itemID == (UINT)-1) ? (UINT)(cur < 0 ? 0 : cur) : dis->itemID;
```

`itemID == -1` 表示"画的是收起状态的字段"，此时该显示当前选中项；而 `cur < 0` 表示**什么都没选中**，
那个 `? 0 :` 就把"没有答案"画成了"第一项"。于是一个空控件非常肯定地声称自己是 Bell。

教训不是"少写个三元表达式"，而是：**第 0 项是一个真实的答案，它只是恰好排在最前面**。用默认值
兜底在数组越界上是安全的，在**语义上**是撒谎。

三个都修完之后，空状态是：两个下拉框空白且灰、电源符号熄灭、三个环灰掉显示 `—`、图中央一块
读得清的提示板。而这也顺带证明了 `refreshControls` 在启动时确实被调用过（`sel -1` 来自它，
不是来自初始值）—— 探针和日志在这里互相印证。

### 十一、这一轮的数字

| 项 | 数 |
|---|---|
| `ez_verify` | 109 通过 / 0 失败，最差 0.0000 dB |
| emitter matrix | 5 个预设全过，最差 0.313 dB（27 Hz） |
| 界面探针 | 11 个全部 exit 0 |
| `shape_probe` | 26 / 26 |
| 编译 | `EzEQ.exe` 378880 B，**0 warning** |
| 驱动文件 | `EzEQ.txt` 探针前后哈希一致（探针自己还原） |
## 第十四轮：整个界面自己画（0.2.2 内改）

项目维护者的原话：

> 1. 三个旋钮应该始终居中。2. 电源图标是总控，按照使用逻辑是应该放在最左边的。3. 整个这一行
> 下拉框（和电源）都有点太小了，字都看不见。可以适当放大一些，Wide highs 相应下移。4. 下拉框
> 可以用黑底黄字。5. save/save as/delete 也可以图标化 …… 这一轮结束以后你应该对我的排版偏好有
> 一个大致的了解，你应该可以总结一下提升一下自己的前端审美品味了

这一轮没有一行音频代码。改的全是"一个控件在屏幕上应该长成什么样、待在哪里"。

### 一、改动清单

| 项 | 之前 | 之后 |
|---|---|---|
| 旋钮位置 | 左侧控件右边固定 16 px 起排 | 在左侧控件之外的空间里**左右等距** |
| 面板左行顺序 | `[shape][slope][电源]` | `[电源][shape][slope]` |
| 行高 | 26 px（下拉框）/ 26 px（电源） | 34 px 两者统一 |
| 下拉框字 | 11 px | 13 px |
| 下拉框配色 | 系统色（浅底黑字） | 近黑 `(20,22,27)` + 琥珀 `(232,178,44)` |
| 顶部三按钮 | 60 / 78 / 62 px 文字 | 34×34 图标（软盘 / 软盘+箭头 / 垃圾桶） |
| 预设下拉框 | 拿到 31% 之外的剩余 | 拿到图标让出的约 120 px |
| `Wide highs` | 系统复选框（浅色） | 自绘：深色圆角框 + 琥珀勾 |
| 面板高 | 104 | 112 |
| 左侧块宽 | 292 | 370 |

### 二、自绘控件管不到的三样东西

`CBS_OWNERDRAWFIXED` / `BS_OWNERDRAW` 画的是**条目矩形**，不是控件本身。所以第一版改完，截图里
那两个下拉框变成了"黑底黄字 + 一圈白色边框 + 一块白色箭头方块"。三处都得另外处理：

**（a）边框画在客户区里面。** 一开始以为 `WM_NCPAINT` 能盖住，盖不住 —— 主题把 2 px 边框画在客户
区内部。最后是两个地方各画一半：`WM_NCPAINT` 画窗口外框，`WM_PAINT` 在默认绘制之后再把客户区
边缘 3 px 和箭头方块盖掉。两处**必须同一个厚度**：先写的 3 px + 2 px，接缝就是一圈亮线，放大截图
一看就露。

**（b）箭头方块的位置是量出来的。** 箭头按钮在条目矩形之外，唯一能知道它从哪开始的时机是在
`WM_DRAWITEM` 里比较 `rcItem.right` 和 `GetClientRect().right`。于是把这个差值记下来给窗口过程用。

**（c）滚动条没法改颜色。** 展开列表出现滚动条时，那条浅灰 + 3D 箭头的东西没有任何支持的办法
重新着色。唯一的办法是**不让它溢出**：列表高度按"闭合框 + 每项 26 px"算足（8 个形式 252 px，
7 档斜率 224 px）。这是把问题从"怎么画"改成"怎么不出现"。

### 三、按钮文字没有删

三个按钮改成图标时，窗口文字仍然是 `Save` / `Save As` / `Delete`，尽管**没有任何代码去画它**。
两个原因，都不是情怀：

1. `saveas_probe.ps1:151` 用 `FindWindowExW(hwnd, 0, "BUTTON", "Save As")` 找这个按钮。删掉文字，
   探针会安静地找不到按钮 —— 不是失败，是"点了但什么都没发生"。
2. 自绘按钮的无障碍名字就来自这个 caption，读屏软件靠它。

图标本身：软盘画成"右边缺一角 + 顶部快门 + 底部标签"，因为 18 px 下只有快门那一条能让人认出是
软盘。另存为的箭头**单独占右下角**、软盘缩到 76% 推到左上 —— 第一版让两者重叠、箭头压一个挖空
矩形，5 倍放大看是一团糊的，1 倍看不清。

### 四、旋钮"居中"到底居中在哪

先按整窗中点居中，截图一看：第一个旋钮离斜率下拉框只剩 30 px，右边空出 390 px。比不居中更糟。

改成在"左侧控件之外的空间"里左右等距（1200 px 下两边缘各 211 px）。**两栏面板里的"居中"是
两边余量相等，不是几何中点** —— 几何中点只有在两栏平衡时才是同一个东西，而这两栏从来不平衡。

### 五、被顺手修掉的两处

**（a）窄窗口下版本号被预设下拉框压住。** 副标题矩形写死 200 px，而预设下拉框从 116 px 开始，
于是窄窗口下 `v0.2.2` 的尾数被**盖掉**（不是裁掉，是覆写）。改成先 `MeasureString` 量，超宽就
退化成只显示 `v0.2.2`。

**（b）`MeasureString` 量出来永远等于矩形宽度。** 第一版修改"量了但不生效"，因为传的是
`layoutRect` 重载 —— 它返回的是**装进去之后**的尺寸，永远等于矩形宽，条件永远不成立。换成
`PointF` 原点（不约束）才量到自然宽度。一个"写了但不生效"的修复，比没写更难发现。

### 六、探针：`soak` 的一次假失败

改完布局第一次跑全套，10 个 exit 0，`soak_probe.ps1` FAIL：

```
user objects : 29 -> 30   (+1)
PROBLEM: USER objects grew by 1
```

同一个二进制再跑两次：`30 -> 30` PASS。所以不是泄漏，是**第一次采样落在启动过程里**。

但"再跑一次就过了"不是结论，得说清是哪条判据错了：`soak` 对 GDI 早就用"后半段是否还在长"来区分
初始化与泄漏，对句柄早就用"数出上升的采样数"，唯独 USER 还停在**端点比较**上 —— 任何一次启动期
的延迟分配都会被判成增长。于是把 USER 也改成同一条判据：后半段上升采样数 > 2 才算泄漏，启动期
一次性台阶只打印一行 note。

改完连跑两次 PASS。这条修改是把一条**用了错的判据**的检查改对，不是把 FAIL 改成 PASS：判据本身
在 GDI 和句柄上已经存在，只是没用到 USER 上。

### 七、这一轮的数字

| 项 | 数 |
|---|---|
| `ez_verify` | 109 通过 / 0 失败，最差 0.0000 dB（本轮未改音频代码，重跑确认） |
| 界面探针 | 11 个全部 exit 0 |
| 编译 | `EzEQ.exe` 386560 B，**0 warning** |
| 驱动文件 | `config.txt` / `EzEQ.txt` 每次实验前后哈希一致 |
| 版本号 | **仍是 0.2.2**（项目维护者："我让你升你再升"） |
## 第十五轮：下拉列表的两条残留线

项目维护者报的现象：**"下拉框现在在鼠标滑动以后会留下黄线残留"**，两张截图——一张预设列表，一条琥珀线横在
每行下面、右侧还有一条竖的黄线和浅色滚动条；一张形状列表，8 行里每行底下都有细黄线。

### 一、先弄清是"一直在"还是"划过才留"

两支探针都写在同一台机器上跑，因为这两件事的修法完全不同。

第一支（`out\_list_residue.ps1`）把下拉列表按四个状态逐个截屏计数：刚打开 / 鼠标扫过 / 指针停远处 /
关掉重开。像素判据是"中心列某一行是暗琥珀、下一行是列表底色"。

第二支直接分析项目维护者发来的截图，量**线的颜色、间距、横向范围**：

```
y=102,128,154,180,206   x=29..202（整行）   rgb=118,94,35
```

间距 26 = 条目高度；横向覆盖整个条目宽度；颜色 `(118,94,35)` 正好是琥珀 `(232,178,44)` 以 47%
叠在列表底色 `(20,22,27)` 上。**这不是谁选的色，是抗锯齿的覆盖率。**

### 二、被日志排除的三个猜想

在改之前先让程序自己说：`paintComboItem` 临时打印每个条目拿到的 `rcItem` 和 `itemState`。

```
item=0 top=0  bottom=26 h=26 state=0x1     <- 变热
item=0 top=0  bottom=26 h=26 state=0x11
item=0 top=0  bottom=26 h=26 state=0x0     <- 变回普通
item=1 top=26 bottom=52 h=26 state=0x0
```

| 猜想 | 实测结论 |
|---|---|
| 条目矩形有缝/重叠 | 26 px 连续，`0..26, 26..52, …`，无缝隙 |
| "恢复普通"时给的是更小的矩形 | 同一个 26 px 矩形 |
| 热行变化时没重画 | 加了"热行一变就整表重绘"的钩子，残留**一条没少** |

第三条是关键的否定实验：如果问题是"没重画"，整表重绘必然修好；它没修好，说明**画了也补不上** ——
每行的填充被裁在自己的矩形里，而污染发生在矩形之外一个像素。这个钩子后来被整段删掉了（它解决不了
问题，留着只是多一层回调）。

### 三、真正的成因

给条目矩形画一圈品红外框再截屏，边界就一目了然：琥珀填充盖住 `[top, top+26)`，但 `top+26` 那一行
是 47% 的琥珀 —— 也就是**这一次 `FillRectangle` 的抗锯齿把自己的底边渗进了下一行**，而下一行是下一个
条目的第一行，它自己的填充从自己矩形顶端开始、被裁到自己的矩形里，永远不会回头去补那一行。

所以鼠标扫一遍，划过的每一行都在自己顶上留一条线；没扫过的行是暗的，暗叠暗看不见 —— 这也解释了
为什么"只有划过才出现"，以及为什么项目维护者的截图里 8 行全有。

修法只动一处：那一次 `FillRectangle` 前后 `SmoothingModeNone`。文字和缩略曲线仍走抗锯齿。

```cpp
const SmoothingMode savedMode = g.GetSmoothingMode();
g.SetSmoothingMode(SmoothingModeNone);
g.FillRectangle(&back, left, top, w, h);
g.SetSmoothingMode(savedMode);
```

四个状态复测：**0 / 0 / 0 / 0 行**（改前 1 / 7 / 7 / 0）。

### 四、顺手掉出来的浅色滚动条

项目维护者的第一张截图里，预设列表右侧有一条浅灰滚动条。它和琥珀线是同一类东西：**系统装饰出现在自绘
列表里**。第十轮已经用"把列表算足高度"躲掉了它，但那是写死 200 px，装不下 10 个条目。

这次的坑是"算足"也不够。从进程外改组合框窗口高度、再读回列表窗口高度，量出组合框会把高度取整到
整数行，且落点不是简单除法：

请求 200 → 158（6 行）；260 → 210（8 行）；**296 → 236（9 行）**；300 → 262（10 行）。

"闭合框 + 10 行"算出来正好 296，正好落在 9 行 —— 滚动条就是这么来的。改成多要一行
（`64 + 条目数 × 26`），取整就落在够用的一侧；多要的部分组合框自己会在最后一个条目停住（请求 400
也只得到 262，不浪费）。复测三个列表的"近白像素"：全部 0。

### 五、这一轮的数字

| 项 | 数 |
|---|---|
| 残留线 | 形状列表 4 个状态全 0 行（改前 1 / 7 / 7 / 0） |
| 近白像素 | 预设 / 形状 / 斜率三个列表全 0（改前预设 5268） |
| `ez_verify` | 109 通过 / 0 失败，最差 0.000 dB，`config.txt` 字节未变 |
| 界面探针 | 11 个全部 exit 0 |
| 编译 | `EzEQ.exe` 387072 B，**0 warning** |
| 版本号 | **仍是 0.2.2** |
| 删掉的代码 | "热行变化整表重绘"的钩子（`listHookProc` / `installListHook` / `g_listHook`）与两处临时日志 |
### 六、分节标题从"条目"里摘出来

项目维护者的下一句：**"可以压暗一档，前后的 --- 也可以多加几个，加多少个你自己决定"**。

原来两个标题行和普通条目同一个琥珀色，读起来像"名字里带横线的预设"。三件事一起做：

- **压暗一档**：新增 `kAccentMuted(150,116,34)`，即琥珀在列表底色上压到约 63%。实测标题行最亮像素
  正好是 `150,116,34`，普通条目仍是 `232,178,44`。
- **横线 3 → 8 根**：光压暗不够。标题要在**一眼**里就不同，不是定睛看才发现；加长横线是第二个线索，
  而且它和"条目名"在形状上就不同。8 根约 160 px，120 px 的最小宽度下仍读得全。两个字符串提到
  `kPresetHeadFactory` / `kPresetHeadSaved` 一处定义，避免列表里的字和任何比较用的字走岔。
- **选不进去**：标题是条目，键盘也能选中，选中后关闭框会显示 `-------- saved --------` —— 看着就是一个
  叫这个名字的预设。长横线让这个缺陷更显眼，所以顺手一起修。

  这里有个**写错再改对**的过程，值得记：第一版是"弹回原来的条目"，改完发现更糟 —— 下一次按 ↓ 又落到
  标题上，再弹回，键盘就**永远跨不过标题**，下面的预设一个都选不到。所以改成"跨过"：按行进方向跳过
  标题，落到相邻的真实条目并照常载入，就像标题不存在。方向靠 `a.presetSel`（关闭框当前显示的条目）
  判断，所以它在选到 `<current>` 时也要同步更新。

`presetname_probe.ps1` 加了一条断言（仍然 11 个探针，不是新增第 12 个）：选中标题后，关闭框的文本必须
还是载入的那个预设、`cursel` 不能停在标题上。实测 `onto a heading : cursel=2 text='Flat'` —— PASS。

### 七、这一轮的数字（补充分节标题之后）

| 项 | 数 |
| --- | --- |
| 标题行颜色 | `150,116,34`（普通条目 `232,178,44`） |
| 横线 | 每侧 8 根 |
| 界面探针 | 11 个全部 exit 0（`presetname_probe` 多一条断言） |
| 列表验收 | 残留 0 行、近白像素 0（三个列表） |
| 编译 | `EzEQ.exe` 387072 B，**0 warning** |
| 版本号 | **仍是 0.2.2** |
## 第十六轮：发行前自查 + 正式 0.2.3 包

项目维护者：**"接下来运行一次自查，然后打个正式的 0.2.3 的包"**。自查按四层跑，每层都要数字；凡是推断的
结论一律不写进结果。查出来的三个问题都不是"代码写错了"，而是**工具自身的盲区**。

### 一、四层自查的结果

| 层 | 结果 | 出处 |
| --- | --- | --- |
| 音频正确性 | `ez_verify` **109 通过 / 0 失败**，最差 0.0000 dB；发射矩阵 **5/5**（最差 0.313 dB @27 Hz） | `tools\verify_all.ps1` |
| 界面行为 | 11 个探针 **全部 exit 0** | `tools\*_probe.ps1` |
| 长期运行 | 60 次采样 GDI **28→28**、USER 28→28、句柄 178→177、工作集 +0.1 MB、私有 +0.1 MB；空闲 CPU 免费 | `tools\soak_probe.ps1` |
| 列表绘制 | 三个列表残留 **0 行**、近白像素 **0** | `out\_verify_r15.ps1` |
| APO 现场 | `config.txt` / `EzEQ.txt` 与自查前逐字节一致，无残留进程 | 自查脚本的 finally |

### 二、边界：最小窗口与"预设太多"

新写 `out\_edge_preset_list.ps1`，从进程外读**列表窗口真正的矩形**，不读代码里打算给的值：

| 场景 | 列表 | 结论 |
| --- | --- | --- |
| 最小窗口 660×480，10 个条目 | 192×262 = **10 行**，底边 395（窗口底 520） | 全显示，无滚动条，不越界 |
| 900×620，34 个条目 | 357×470 = **18 行**，底边 603 | 被窗口高度截断，**系统滚动条回来了** |

第二行是**已知限制**：条目多到装不下时，列表里会出现 Windows 自带的浅色滚动条。要彻底解决得
放弃 `WS_VSCROLL`、自己画滚动条并处理拖动 —— 这一轮不做，如实写进 README 和发行说明，不假装没有。

### 三、自查挖出来的三件事（都是工具的问题，不是产品的问题）

**1. exe 从来没有版本信息。** 窗口副标题有 `v0.2.2`，但 exe 的文件属性里什么都没有。升级方式是
"解压覆盖旧目录"，而"覆盖成功"和"没成功"两个 exe 的属性**都是空的** —— 只能启动一个再看窗口，
而这正是副标题当初存在的理由（PORT-LOG 第十一轮）。修法：`src\ez_version.h` 一处定义，
`ez_ui.cpp` 和 `ez_app.rc` 各读一次；`make_package.ps1` 加闸门 —— 包内 exe 的
`FileVersion`/`ProductVersion` 必须等于发行号，否则拒绝出包。实测 exe 属性读回 `0.2.3`。

**2. 构建会被自己残留的进程挡死，而链接器不说是谁。** 一次 `LNK1104: 无法打开文件 EzEQ.exe`，
根因是 12:44 那次探针留下的 EzEQ 进程（pid 132244）占着输出文件。`build.ps1` 现在先查进程，
报出 pid 和启动时刻后**停下**，不自动杀 —— 那个进程也可能是项目维护者自己开着的。

**3. 截图会真的改掉项目维护者正在听的曲线（实测复现）。** `capture_window.ps1` 启动 EzEQ，EzEQ 一启动
就重写 `config\EzEQ.txt`。自查之后截那张"0.2.3 装机图"，驱动文件从

    Bell 3187.6 Hz 10.79 dB Q 1.000, 12 dB/oct

变成

    # no enabled points: flat response

也就是说**截图这一个动作，把项目维护者正在听的声音换掉了**。已还原并用哈希核对。修法：`capture_window.ps1`
启动前备份驱动文件、进程退出后还原，并且无论改没改都打印结论（静默正是它第一次没被发现的原因）。
复测：`driver file changed by the capture - restored` + 前后哈希一致。

### 四、发行物

`tools\make_package.ps1 -Version 0.2.3 -ExePath build\EzEQ.exe`，六道闸门全过：

| 闸门 | 结果 |
| --- | --- |
| 脚本/cmd 纯 ASCII | install.cmd / uninstall.cmd / ezeq_setup.ps1 全 ok |
| PowerShell 语法 | ok |
| 包内无用户数据 | 无 `.state` / `.ini` / `.log` / `.fzeq` |
| **exe 版本 = 发行号**（本轮新增） | FileVersion 0.2.3、ProductVersion 0.2.3 |
| 覆盖升级保住数据 | 从 `EzEQ-0.2.2-win64.zip` 升级，植入 3 个用户文件，三个逐字节一致、exe 被替换 |
| （产物） | `dist\EzEQ-0.2.3-win64.zip` **210417 B**，5 个文件 |

解压后 exe 与 `build\EzEQ.exe` 同哈希（`F0715E6763D2CB48…`），启动截图里副标题显示 **v0.2.3**。

### 五、这一轮的数字

| 项 | 数 |
| --- | --- |
| 版本 | **0.2.3**（`ez_version.h`，exe VERSIONINFO 与窗口副标题同源） |
| `EzEQ.exe` | **387584 B**（+512 B，即 VERSIONINFO 资源），0 warning |
| zip | **210417 B**，sha256 `6F63D98F59354E66…` |
| 音频 | 109/0，发射矩阵 5/5 |
| 界面 | 11/11 探针，列表残留 0、近白 0 |
| 泄漏 | GDI / USER / 句柄 60 次采样无增长 |
## 第十七轮：Bell 的斜率算法原来是个空转

项目维护者：**"注意到当Pro Q中当我把bell类型的点位设置成96db/oct时，EQ曲线是如图所示，而我们的则没有
变化，查一下我们的斜率算法是否存在问题？"** 附两张截图：Pro-Q 4 的 Bell 1000.7 Hz +5.25 dB Q 1.000
96 dB/oct 是方肩平顶；我们的 Bell 452.4 Hz +9.71 dB Q 1.000 96 dB/oct 是普通钟形。

有问题，而且比"参数没生效"更根本：**模型选错了**。

### 一、先把差异量出来

不能凭截图下结论。写 `out\_bell_slope.cpp`，`#include` 真正的 `src\ez_biquad.h`，跑项目维护者那颗点的
参数（452.4 Hz / +9.71 dB / Q 1.000 / 96 kHz）：

| 设定 | 段数 | −3 dB 带宽 | f0/2 处电平 | 肩部陡度 |
| --- | --- | --- | --- | --- |
| 12 dB/oct | 1 | 0.912 倍频程 | 3.138 dB | 3.78 dB/oct |
| 96 dB/oct | 8 | 0.947 倍频程 | 2.990 dB | **4.10 dB/oct** |

12 档到 96 档，f0/2 处只差 **0.02 dB**。另外 18 与 24 两档的输出**逐位相同**（都是 2 段、同一 Q）。

### 二、原因：级联同一形状永远不会变陡

旧实现是"n 段 peaking，每段增益 G/n，同一 Q"。在 dB 上这就是 **n × 单个峰**，加回一条一模一样的
曲线 —— 峰值精确、宽度不变、陡度不变。它不是"实现有 bug"，而是这个模型根本不可能产生斜率。

### 三、试过并被数据否掉的方案

`out\_bell_design.cpp` 与 `out\_bell_stagger.cpp` 各试了一组：

| 方案 | −3 dB 带宽 | 肩部 | 平顶误差 | 判定 |
| --- | --- | --- | --- | --- |
| 全是用户 Q（旧） | 0.947 | 4.11 | 1.05 dB | 空转 |
| Q × √n | 0.340 | 8.73 | **4.78 dB** | 变尖，不是变方 |
| Q × n | 0.120 | 23.20 | **8.60 dB** | 同上，更糟 |
| Butterworth 分布（保宽度） | 0.947 | **3.12** | 1.61 dB | 反而更软 |
| 中心错开的 n 个峰（spread 1.0 oct，Q×4） | 1.019 | 9.78 | 0.43 dB | 可以，但带宽 +12% 且参数要调 |

中心错开确实能做出平顶陡肩，但它需要两个手调常数、带宽漂移 12%，在 Q=2/4 时还会振铃（平顶误差 16 dB）。
否掉。

### 四、采用的结构：两个高架式滤波器

```
H(f) = HighShelf(+G, 在 f_lo) × HighShelf(−G, 在 f_hi)
```

f_lo 以下 0 dB，中间 +G，f_hi 以上 +G 与 −G 抵消回 0 dB —— **仍然是 bell**（两侧回零，不是带通），
而肩部陡度就是架式阶数。项目里"陡峭的架式"本来就验证过（Shelf 96 档），拿它当零件是复用而不是新发明。

`out\_bell_shelf.cpp` 量到的（G=+9.71，拐点取普通 bell 的 −3 dB 点 326/628 Hz）：

| 每侧段数 | 峰值 | 带宽 | 肩部 | 平顶纹波 | 远端 |
| --- | --- | --- | --- | --- | --- |
| 4（48 dB/oct） | +9.59 | 0.798 | 17.79 | 1.05 dB | 0.00 / 0.00 |
| 8（96 dB/oct） | **+9.71** | 0.866 | **37.03** | 0.27 dB | 0.00 / 0.00 |

肩部比旧实现陡 10 倍，带宽几乎不动，峰值精确，远端干净回零。

### 五、实现里踩到的三个坑（都记下来，别再踩）

1. **角频率搜索方向写反了**：二分时假设"下端一定是低电平"，左侧成立、右侧不成立，于是 f_hi 跑到
   27 kHz、肩部陡度量出 107~298 dB/oct 这种假数字。改成**量两端再决定哪端低**。
2. **峰值差 0.1 dB**：低阶时两个架式的过渡区重叠，中心电平够不到设定值。加三次增益迭代校正，
   现在每档都在 0.014 dB 以内。
3. **18/24 是同一档**：架式的阶数只能是偶数，菜单里的 18 与 36 点不到。这不是新问题（旧实现里
   18/24 也是同一组系数），如实写进 README 与发行说明，不改菜单 —— 改菜单要迁移已存预设的步进索引。

### 六、连带发现：UI 在「每个像素」里重新设计滤波器

`compositeDb()` / `bandDb()` 每次调用都重跑 `designSections()`，而它们是在**逐像素**循环里被调用的。
一个点只有一个 biquad 时看不出来（设计就是两个乘法）；一个 96 dB/oct 的 bell 设计一次要做上百次
`magDb`（拐点搜索 + 增益校正），于是成本乘上像素数就爆了：

| 场景（900 px 宽） | 设计在像素循环里 | 提出循环外 |
| --- | --- | --- |
| 5 点，全 96 dB/oct | 11.4 ms | **0.9 ms** |
| 12 点 | 27.6 ms（掉帧） | **2.0 ms** |
| 24 点 | 56.4 ms（掉帧） | **4.0 ms** |
| 24 点，常规 12 dB/oct、1600 px | 3369 µs | **1023 µs** |

改法是每帧建一个 `BiquadCascade`，逐像素只做 `magDb`。顺带把"画出来的曲线"和"送到音频的滤波器"
变成**同一个对象**，不再是两份各自计算的结果。逐像素设计的那两个函数随之删除，免得以后有人又照着写。

### 七、测试缺口：为什么 109 项检查没抓到

`ez_verify` 里只有 **LowCut** 的陡度表，从来没量过 Bell。而曲线对输出的比对、发射矩阵，比的都是
"画的和滤波是否一致"—— 两边同出一个 `designSections()`，设计本身空转时它们**依然全绿**。这就是这个
bug 能活过四层自查的原因。

补了一组 Bell 陡度检查（6 档 + 三条跨档断言），断言写在**用户能感知的量**上：

| 断言 | 现在 |
| --- | --- |
| 每档峰值 = 设定增益 | 12.000 / 11.986 dB |
| 两侧远端回零（是 bell 不是带通） | 0.06 dB 以内 |
| 斜率升高，肩部不退化 | 7.36 → 15.21 → 21.66 → 27.61 → 53.45 |
| 斜率不改变 Q 的带宽 | 0.556–0.760 倍频程 |
| **96 档肩部 ≥ 12 档的 3 倍** | 53.45 vs 7.36（7.3 倍） |

自检从 109 项变成 **139 项**；`shape_probe` 的段数表从 1/1/2/2/3/4/8 改成 1/1/4/4/6/8/16（29 项断言）。

### 八、验收

| 层 | 结果 |
| --- | --- |
| DSP 自检 | **139 通过 / 0 失败**，最差 0.0000 dB |
| 发射矩阵 | **5/5 PASS**（最差 0.307 dB @27 Hz，与前几轮同） |
| `bell` 预设 | 7 点走 **40 段**，APO 实测渲染 vs 曲线 **0.020 dB** |
| 界面 | 截图与改绘制路径前**逐像素相同**（sha256 `bb8767d16a04d876…`） |
| config.txt | 字节不变 |
| 编译 | `EzEQ.exe` 391168 B，**0 warning** |
| 性能 | 24 点全 96 dB/oct：重绘 4.0 ms、实时余量 **12×**（96 kHz，384 段） |

界面证据：`out\_bell96b.png\ui-20261020-101430.png` —— Bell 451.2 Hz +9.66 dB Q 1.000 96 dB/oct，
平顶陡肩，与项目维护者那张 Pro-Q 截图同一形状。

### 九、版本

**没有升版本，仍然是 0.2.3**（项目维护者说过"我让你升你再升"）。这意味着 `build\EzEQ.exe` 现在与
`dist\EzEQ-0.2.3-win64.zip` 里的那份**不是同一个二进制**，只是版本号相同。要对外发就得升 0.2.4，
等项目维护者发话。
### 十、一次事故：截图把项目维护者正在用的 state 覆盖了

截图必须在窗口里呈现特定曲线，而曲线存在 `build\EzEQ.state` 里，所以 `out\_bell96_shot.ps1` 把它
删了重建。项目维护者**正在听的**那份 `EzEQ.txt` 每次都备份/还原，一个字节没动；但 `EzEQ.state` 里
"他画的那三个点"就没了 —— 这里没有版本控制，删了就删了。

补救不是"重画一遍像的"，而是**从他正在听的驱动文件反推**：那份文件里有每个点的形状、频率、增益、
Q、斜率，还有它真正生成的系数。新写 `out\_mkstate.cpp`（`#include` 程序自己的 `ez_model.h`，
按 `ez_host.cpp` 的头部格式写盘），把三个点写回 state：

| 点 | 形状 | 频率 | 增益 | Q | 斜率 |
| --- | --- | --- | --- | --- | --- |
| 0 | Bell | 112.5 Hz | +8.00 dB | 1.000 | 12 dB/oct |
| 1 | Bell | 892.0 Hz | −4.84 dB | 1.000 | 12 dB/oct |
| 2 | Bell | 5016.1 Hz | +3.16 dB | 1.000 | 12 dB/oct |

然后**用程序自己验证**这份 state：启动它、读它写出的驱动文件、与项目维护者的原件逐项比。注释行完全一致；
系数在第 6~7 位有效数字上有差（他内部存的是 float32，反解回的双精度值四舍五入到 float32 落不回
同一个位模式；在 float32 邻域里搜了 ±4 步、343 种组合也匹配不上，说明那两个数是当时用鼠标拖出来的
中间值）。把两份文件的响应曲线量出来：

**3 段、20 Hz–20 kHz、2400 个频点，最大差 0.003067 dB @148 Hz。**

也就是说：他听到的东西回来了，误差在他不可能察觉的量级（0.003 dB）。原件本身也原样留在
`C:\Program Files\EqualizerAPO\config\EzEQ.txt`。

教训写在这里：**探针可以随便删 state，截图脚本不行**。截图脚本以后应当先备份 state、截完还原，
和它对待 `EzEQ.txt` 的方式一样 —— 这两个文件都是用户数据，一个管"听什么"，一个管"看什么"。
### 十一、同一轮的第二个 bug：高 Q 下台阶塌了（项目维护者复审发现）

项目维护者给了两张截图：Pro-Q 的 Bell 96 dB/oct 是**方肩平顶**，我们的是普通钟形；并且他指出"我们的调大了
就抬不动了"。他给的那组参数是 **383.9 Hz / +14.50 dB / Q 15.179 / 96 dB/oct**，界面上曲线只到
**+4.1 dB**，状态栏老老实实写着 `peak +4.1 dB`。

上一节的修复只验证了 **Q = 1**。Q 一高，两个架式的过渡区就重叠：+G 和 −G 在"该相加的地方"开始互相
抵消，峰值塌下来，而且被**挤宽**——方向完全是反的。

| Q | 修前峰值 | 修前宽度 | 修后峰值 | 修后宽度 |
| --- | --- | --- | --- | --- |
| 0.5 | +14.50 | 1.110 | +14.50 | 1.111 |
| 1.0 | +14.50 | 0.497 | +14.50 | 0.499 |
| 1.5 | +14.50 | 0.296 | +14.50 | 0.297 |
| 2.0 | +14.50 | 0.211 | +14.50 | 0.212 |
| 3.0 | +14.49 | 0.161 | +14.50 | 0.163 |
| 5.0 | **+12.16** | 0.311 | **+14.50** | **0.165** |
| 8.0 | **+7.79** | 0.638 | **+14.50** | **0.165** |
| 15.179 | **+4.11** | 1.015 | **+14.50** | **0.165** |
| 20.0 | **+3.12** | 1.281 | **+14.50** | **0.165** |

### 试过但不对的两条路

**向外推开拐点**：把两个拐点按系数 k 分开，直到峰值能到顶。数据否掉了它——每推开一点，台阶就
**更宽**（Q=2 时 k=1 是 0.211 倍频程，k=1.15 就变成 0.578，k=2 是 2.178）。"Q 调大反而变宽"比掉电平
更荒唐。

**逐段二分 Q**：方向对，但把"接受判据"和"边界搜索"写成两个函数时，两者的容差不一样，边界上会跳
（0.163 → 0.210 那种）。中间还试过把它换成"等比外扩拐点""按自然拐点比例缩放"——外扩那版把不对称的
拐点改成对称摆法，反而更宽；缩放那版 k 的取值范围不够，等于没扩。都是噪声，不是信息。

### 采用的规则：两级——先把增益解出来，解不到再把宽度夹到"架式自己爬得上去"的那条线

第一级是**割线法解增益**（`buildSteepBell`）。台阶不跟设定走了，但它在“架式增益”上几乎是线性的，
两刀就能落到目标：在这一版之前它用的是 `g += err * 0.5` 的阻尼步进，一遇到重叠区就朝错误方向爬，
这就是 +4.11 dB 的来源。割线法带着"上一步的斜率"走，Q=15 也一次收敛到 14.50。

第二级是**宽度下限**，用 `shelfRiseWidth()` 实测：在即将使用的那组段上二分解出 10% 与 90% 电平的
两个频点，两者之比就是这个阶数、这个增益下"架式爬完自己的高度需要多宽"。请求宽度比它窄就夹到它。

- 请求宽度 ≥ 下限 → 完全按请求做（Q=1 的 0.497 与上一版一致）
- 请求宽度 < 下限 → 夹到下限，**电平始终到顶**

用 `max()` 表达而不是"失败才夹"，是为了让宽度对 Q 单调——判据本身有容差，靠 fail/pass 切换会在
边界上抖。现在 96 dB/oct 的序列是 1.851 / 1.111 / 0.766 / 0.497 / 0.297 / 0.212 / 0.163 / 0.165，
单调，最后冻在 0.165。

### 代价（如实写）

**96 dB/oct 下 Q ≈ 4 以上不再变窄**，停在 0.165 倍频程（+14.5 dB 时）；48 dB/oct 停在 0.329。
这是这个阶数的物理下限：0.16 倍频程的台阶要在 0.08 倍频程里爬 14.5 dB，等于 180 dB/oct，16 段
Butterworth 架式做不到。Pro-Q 的台阶在 Q=1 时约 0.8 倍频程、过渡约 0.1 倍频程，说明它用了更陡的
原型（椭圆类），我们不是同一个工具箱。要不要往那个方向走，等项目维护者拍板。

48 dB/oct 的墙前有个小台阶（Q=1.5 的 0.326 → Q=2 的 0.447），因为下限是按"单侧架式"量的、而自然
拐点是不对称的同一侧能更窄一点。0.12 倍频程的宽度跳变，电平不受影响，记在这里而不是藏着。

**18/24 档最后一刻回到了原样**：中途的版本曾把它从 0.667 撑到 0.894，因为当时的接受判据（一次构建、
不看校正）判定它到不了顶。换成割线法之后，自然拐点本身就能解到 12.000 dB，于是不再触发夹宽，
宽度回到 0.668。这一档的曲线与上一轮交付完全一致。

### 新增的断言（173 项）

"高 Q 也要到顶"这一条，上一轮 173 项里一条都没有——所以它活了整整一轮。新增 34 项：

| 断言 | 现在 |
| --- | --- |
| 每个 Q（0.3…20）的峰值 = 设定 | 全部 +14.50 |
| Q 升高，宽度不增加（容差 0.15 倍频程） | 1.851 → … → 0.165 |
| 仍有平顶（不是退化成尖峰） | 顶部宽度 0.087 倍频程 |
| 最窄的 96 dB/oct 台阶仍是"台阶" | 0.165 倍频程（断言 0.10–0.45） |

界面证据：`out\_q15.png\ui-20261020-104620.png` —— Bell 383.9 Hz +14.50 dB Q 15.179 96 dB/oct，
状态栏 `peak +14.5 dB`。
---

## 第十八轮：Q 的全量程（0.02 → 40）

### 一、两段结构都没错，错的是"窄端到头了"

第十一轮把峰值修到"永远等于设定值"，代价是 Q 到墙就冻住：96 dB/oct 停在 0.165 倍频程、
48 停在 0.348、24 停在 0.697，再往上拧旋钮没有任何反应。项目维护者同期贴了 Pro-Q 4 的两张图：
Q≈0.1 时整个频段抬起来（台阶从 300 Hz 一直铺到 20 kHz），Q=40 时是一条竖线。两头我们都不行。

先把全量程量出来（`out\_qrange.cpp`，Bell 882.3 Hz +12 dB，96 dB/oct）：

| Q | 修前 −3 dB 带宽 | 修后 |
|---|---|---|
| 0.02 | 9.155 倍频程 | 9.155 |
| 0.10 | 4.810 | 4.810 |
| 1.00 | 0.650 | 0.650 |
| 3.00 | 0.191 | 0.191 |
| 4.00 | 0.168 | 0.168 |
| 8.00 | **0.174（冻住）** | **0.096** |
| 20.0 | **0.174** | **0.039** |
| 40.0 | **0.174** | **0.019** |

宽端其实一直是好的——Q=0.02 能给 9.155 倍频程，就是 Pro-Q 那张"整段抬起"的台阶。所以缺口只有窄端。

### 二、改法：砖墙与两极点钟形，谁窄用谁

墙是真的：两段架式的过渡区挤在一起后，无论怎么解增益都到不了顶（Q=5 差 2.05 dB，Q=15 差 11.60 dB），
所以"再窄一点"在砖墙结构里不存在。但同一 Q 的**两极点钟形**不需要过渡区，它能一直窄下去，只是肩部软。

于是设计变成：先按斜率建砖墙（解增益 + 夹宽）；再用 `cascadeWidth3` 量砖墙的 −3 dB 带宽，同时建一个
同 Q 的两极点钟形也量一遍，**谁窄用谁**（钟形要窄 5% 以上才换，避免在噪声上抖动）。Q < 1.2 时跳过比较，
因为那个区间砖墙必然更窄，而这是绘制热路径。

结果（`ez_verify` 每次构建都打印，Bell 384 Hz +14.5 dB 96 dB/oct）：

| Q | 峰值 | −3 dB 带宽 | 平顶 |
|---|---|---|---|
| 1.0 | +14.50 | 0.499 | 0.312 |
| 3.0 | +14.50 | 0.163 | 0.063 |
| 5.0 | +14.50 | 0.130 | 0.045 |
| 8.0 | +14.50 | 0.081 | 0.028 |
| 15.0 | +14.50 | 0.043 | 0.015 |
| 20.0 | +14.49 | 0.032 | 0.011 |

三种斜率都比修前单调、都一路走到底（48: 0.564 → 0.019；24: 0.670 → 0.019）。顺带修掉两处旧的非单调：
48 dB/oct 的 Q=3 是 0.606（比 Q=2 的 0.335 还宽）、24 dB/oct 的 Q=2 是 0.697。原因是这两处"自然拐点
能解到目标"就走了早期返回，跳过了宽度比较；把比较移到两条路径的汇合点后消失。

### 三、状态栏那个 +11.6 是扫描网格的锅

Q=40 时曲线已经是一条线，状态栏却写 `peak +11.6 dB`。`apoAutoHeadroomDb` 用 1/24 倍频程网格扫 20 Hz–20 kHz，
注释还写着"1/24 比任何单段都细"——那是砖墙时代的事实，现在最窄的带只有 0.019 倍频程，峰尖正好落在两点之间。
改成在网格之外**精确采样每个频段的中心频率**（设计上峰值就在那里），现在写 `peak +12.0 dB`，与 Pro-Q 一致。

### 四、`tools\build.ps1` 自己的 bug

构建被一个没关的 EzEQ 挡住时，脚本本该打印 "BUILD BLOCKED"，实际却抛 "无法将 Log 项识别为 cmdlet"——
`function Log` 定义在调用点之后（PowerShell 按执行顺序解析）。把三个函数定义整体上移到检查之前。
这类"工具的报错路径自己坏了"正是最该修的东西：它把一次环境事故伪装成一次语法事故。

### 五、验证

- `ez_verify` **173 项全过**（新增断言：Q 每升一档宽度不减、且 Q=20 时仍窄于 0.06 倍频程——旧的
  "最窄台阶 0.10…0.45" 断言被这次改动正当地推翻了，改成 0.005…0.06）
- emitter 5/5，最差 0.307 dB；`config.txt` 逐字节不变
- 10 个界面探针 + soak 全过（GDI/USER/句柄无增长，空闲 0% CPU）
- 性能：24 点全 96 dB/oct 由 6.4 ms 涨到 8.7 ms/重绘；同一状态下实际写出的段数从 384 降到 369
  （窄带只发 1 段），音频侧 24 带 1 秒 81.8 ms，仍是 12 倍实时
- `build\EzEQ.exe` 397312 B，0 warning
### 六、第二轮：区间随增益变窄，以及 Q 行程只有一半

项目维护者接着贴了两张 Pro-Q 截图：Q 0.025 时**整段 20 Hz–20 kHz 都被抬起**，而我们的最大区间只有一半；
并且"要继续抬升 dB 就必然使区间变窄"。两条都复现了，而且是两个独立的 bug。

**bug 1：拐点取错了落点。** `bellCorners` 原来取"比峰值低 3 dB"（`drop = min(3, 0.4·G)`）。可是 peaking
滤波器的峰顶会随增益升高而变尖，固定的 3 dB 落差就越早到达——于是加增益自动收窄区间。实测
（Bell 700 Hz，96 dB/oct，Q 1）：+6 dB → 1.138 倍频程，+24 dB → **0.172**，同一 Q 差 6.6 倍。

改成**半增益点**（比峰值低 G/2，即 Q 的定义本身）之后，同一个 Q 下：

| 增益 | Q 1.0 | Q 0.14 |
|---|---|---|
| +6 dB | 1.386 倍频程 | 5.677 倍频程 |
| +12 dB | 1.274 | 5.568 |
| +24 dB | 1.138 | 5.436 |
| −12 dB | 1.274 | 5.568 |

衰减与提升逐位相同；增益从 6 到 24 只差 17%（剩下的来自架式过渡区绝对值 ~0.16 倍频程在窄带上占更大比例）。

**bug 2：Q 被夹在 0.1–18**（`ez_ui.cpp:3344` 等五处硬编码）。Pro-Q 是 0.025–40。夹住的后果就是项目维护者
看到的"最大区间只占一半"：Q=0.1 时 96 dB/oct 只给 4.8 倍频程，而 0.025 时给 10.2 倍频程（整段 20 Hz–20 kHz，
越过两端）。改成 `kQMin = 0.025 / kQMax = 40` 常量，五处引用统一；预设加载的夹取也从 0.05 放宽到 0.025。

**连带效应（正确的，不是回归）**：−3 dB 带宽现在随斜率变宽（Q=1 时 0.760 → 1.271），因为顶越平、
3 dB 点必然越往外。为此把 `ez_verify` 里"斜率不改变 Q 的带"这条断言改用**半增益宽度**判定——那才是
Q 的定义。实测半增益宽度：12 → 1.384、18/24 → 1.431、36 → 1.389、48 → 1.384、96 → 1.384（差 3.4%）。

### 七、所见即所得：这次真的量到了 APO 的四位小数

项目维护者要求"调出来必须和曲线完全对应"。证据链现在是两条，都跑在 `verify_all` 里：

1. **进程内**：把整条级联当冲激响应跑，再与 `magDb()` 逐点比（新增 `out\_wyiwyg.cpp`）。Q 0.03 的
   16 段的最陡情形，在 20 / 21 / 25 / 30 / 50 Hz 与 650 Hz / 20 kHz 全部差 **±0.000000 dB**。
2. **经 APO 真渲染**：新增 `steep` 预设（Q 0.03 全频段、Q 0.14 五倍频程、Q 1 的 1.3 倍频程、48 dB/oct 窄带），
   pink noise 过 Benchmark.exe，再与曲线比：**最大偏差 0.043 dB**（33 Hz），六个预设全部 PASS。

过程中判据自己出了两次假失败，都修在判据上而不是压阈值：

- 参考曲线原来 600 点（1/100 倍频程）。在 53 dB/oct 的坡上，这个网格的插值误差本身就是半 dB → 加密封
  2400 点（1/400 倍频程）。
- 加密封后 20 Hz 仍差 0.535 dB。查出来是**宿主的 32 位算术**：同一冲激响应用 float32 状态跑，
  20 Hz 读 +7.7393 而双精度是 +8.0562（−0.32 dB），21 Hz −0.16，25 Hz 已回 +0.05。所以把渲染对比的
  下限从 20 Hz 提到 25 Hz，并在 `measure_transfer.py` 里写明这是宿主的数值底噪、EzEQ 自己的进程内
  检查仍然覆盖 20 Hz。
## 第十九轮：发行前自查 + 正式 0.2.4 包

项目维护者：**"进行一次自查和代码审查，然后打 0.2.4"**。自查按惯例四层跑（构建 / 设计层 / 宿主层 /
界面层），代码审查是这次新增的一步，而且**抓到一个真的性能 bug**。

### 一、代码审查抓到的：底栏峰值每次重绘重算一遍

`apoAutoHeadroomDb()` 的写法是「对 481 个探测频点，每个频点把每条频段重新设计一遍」。看起来
无害——它只是一个显示在底栏的数字——实测（`out\_headroom_cost.cpp`）：

| 频段数 | 12 dB/oct | 96 dB/oct |
|---|---|---|
| 1 | 0.03 ms | 0.84 ms |
| 12 | 0.28 ms | **11.86 ms** |
| 24 | 0.59 ms | **26.59 ms** |

26.6 ms 意味着一帧 16.7 ms 的预算被一个脚注数字吃掉一倍半。修法是把设计提出循环：每段设计一次，
再把它的响应累加到所有频点（`apoPeakDb()`）。同一张表重测：24 段 96 dB/oct **1.10 ms**，
数值一字不变（+11.91 / +24.18 dB）。

更进一步：画曲线时 `drawGraph` 本来就建好了一份 `BiquadCascade`，底栏却自己再建一份。现在
`drawGraph` 用自己那份算峰值存进 `App::peakDb`，`drawFooter` 直接读——一次设计不再变成三次。
`drawGraph` 开头先把 `peakDb = 0`，这样"窗口小到画不了曲线"时底栏不会显示上一帧的峰值。

### 二、四层自查（0.2.4 构建）

| 层 | 命令 | 结果 |
|---|---|---|
| 构建 | `tools\build.ps1 -Target build` | 3 个目标全 OK，**0 warning** |
| 设计层 | `build\ez_verify.exe` | **197 项全过**，曲线 vs 输出最差 0.0000 dB |
| 宿主层 | `tools\verify_all.ps1` | 6 个预设全 PASS（最差 0.043 dB 那次是新的 `steep`） |
| 界面层 | 10 个探针 + `soak_probe` | 全过；GDI 28→28、句柄 178→177、空闲 0% CPU |

装机图（`out\_release_024.png`）：副标题 `v0.2.4`，底栏 `peak +7.9 dB` —— 正好验证了共用级联之后
峰值仍然正确（项目维护者自己那三个点的合成峰值）。

### 三、出包

`tools\make_package.ps1 -Version 0.2.4 -ExePath build\EzEQ.exe`，六道闸门全过（ASCII / PS 语法 /
无用户数据 / exe 版本 0.2.4 / 覆盖升级保留用户数据 / 白名单 5 文件）。

- `dist\EzEQ-0.2.4-win64.zip`：**213766 B**，sha256 `92EDB4A5FE4C7EAD513306297C82A8197CCCF27434AB10F222E3F0F726F8C564`
- 包内：`EzEQ.exe` 392704 B、`install.cmd` 2250 B、`README.txt` 14751 B、`uninstall.cmd` 1813 B、
  `tools\ezeq_setup.ps1` 7140 B
- 独立复核：把 zip 解开读 `EzEQ.exe` 的 VERSIONINFO → `File=0.2.4 Product=0.2.4`，大小与
  `build\EzEQ.exe` 一致

### 四、这轮之后仍然存在的限制

1. 极窄带上肩部会变软（两极点回退，12 dB/oct），要近垂直就得换椭圆类原型——还没做。
2. 18/24 菜单项交付相同（`n = (slope+6)/12` 取整），要拆开得先做持久化的"步号"迁移。
3. 20 Hz 以下的渲染对比不判（宿主 32 位算术），EzEQ 自己的进程内检查覆盖 20 Hz 到 1e-6 dB。
### 五、刻度对齐到 ±20（项目维护者拍板后重打同一版包）

项目维护者的问题「EQ 拉到顶的频段抬升感没有 18 dB 那么强」查下来音频是精确的（+20 请求、APO 实测
+20.0，带外回 0.000，没有裙边坑），真正的缺口有两层：

1. **峰值不是面积**。同 +18 dB 峰值，粉色加权下 20 Hz–20 kHz 的平均抬升：Bell Q 1 的 96 dB/oct
   只有 **+2.51 dB**（满抬升区仅占 12%），12 dB/oct 是 +3.39，Q 3 是 +1.40，而 +18 dB 的 HighShelf
   是 **+7.81**、LowShelf **+10.19**（覆盖 40–53%）。耳朵跟面积不跟顶点——所以"18 dB 的钟形带"
   本来就不该有"18 dB 的搁架"那么强的抬升感。斜率高还会把能量从裙边搬到顶部：Q 1 时 12 dB/oct
   的平均值反而比 96 dB/oct 高 35%。
2. **刻度只到 ±18，范围是 ±20**（`ez_ui.cpp:1965` 对 `:281`）。+20 的带贴在画框顶边、落在最高
   刻度之外，读起来就是"只到 18"。项目维护者确认是这一层，拍板对齐到 ±20。

修法：刻度步长从 3 dB 改 **4 dB**（3 的倍数到不了 20），步长由 `kDbRange` 推出来，`±20` 正好是
第十一条线；顶部那条线的标签改画在线下方（上方没有空间，会落到画框外）。截图
`out\_top20b.png`：+20 的 Bell 顶面正压在 +20 那条线上。

自检（重建后）：构建 0 warning、`ez_verify` **197 项全过**、`verify_all` **7 个预设全 PASS**
（新增 `loud`：+18/+20 与 −18/−20，12/96 dB/oct 各一对，最差 0.022 dB）、10 个探针 + soak 全过。
装机图 `out\_release_024.png\ui-20261020-184817.png`（v0.2.4，刻度 ±20，底栏 peak +7.9 dB）。

重打同一版包（项目维护者的原话："还是打在 0.2.4 的包里"）：

- `dist\EzEQ-0.2.4-win64.zip`：**213766 B**，sha256 `92EDB4A5FE4C7EAD513306297C82A8197CCCF27434AB10F222E3F0F726F8C564`
- 包内 `README.txt` **14751 B**（补了刻度那句），`EzEQ.exe` 392704 B
- 六道闸门全过，`FileVersion`/`ProductVersion` 仍读 `0.2.4`
## 第二十轮：把浮岛从窗口改成画（白边与滑动闪烁的真因）

这一轮的起点是项目维护者的两句话：「浮岛滑动后依然闪烁」「顶部预设下拉框还是有白边」。上一轮（19:20）已经把
三个 band 控件改成岛内子控件，并用 owner-draw 钩子压掉擦除；闪烁没走，白边也还在。

### 一、先量，别猜：抓屏 8 帧

一次滑动连拍 8 屏（`out\_slide_frames.ps1`，整条带 1138x144），帧里有三种东西同时出现：新位置上是
**旧内容**、有一帧只画了**一半**、还有两帧**旧位置仍压着一块板**。这不是"没画"或"画错颜色"，是
**移动窗口**本身：窗口移动时系统只把旧像素搬过去，新露出的部分再补画，中间那一帧就是你看到的闪烁。

顺带量到了"控件消失"的根：子控件只在**自己被失效的地方**重画，而岛每移动一步都会用自己的底板盖住它们。
所以"岛 + 岛内子控件"这个结构本身是错的，不是钩子能修的问题 —— 上一轮的擦除抑制只治了白闪的表象。

### 二、改法：岛不是窗口

- 删掉岛窗口（`createIsland` / `islandProc` / `applyIsland` / `kIslandClass`），`g_island` 只剩一个
  主窗口客户区矩形；
- `render()` 在合成完背景、频谱、曲线、底栏之后**最后**画板子（`drawIsland`，坐标平移后复用 `drawPanel`）；
- **滑动只是这个 x 变了**（`islandTick`），被让出的像素在同一帧里从静态缓存补回来；
- 失效矩形按"旧 ∪ 新"（`invalidateIsland`），旧位置不可能留板；
- 命中测试搬到主窗口（`onIslandControlClick`），控件矩形与画笔共用同一个函数；点在板面上**被吞掉**，
  不会在板子底下偷偷加点。

同一轮把岛内最后两个原生控件也变成画（电源符号、形式字段带缩略曲线），所以岛里**一个子窗口都没有**了。

### 三、真机量化（屏幕像素，不是窗口属性）

`tools\island_visual_probe.ps1`：窗口临时置顶（不激活）后直接读屏幕。

| 量的是什么 | 结果 |
|---|---|
| 岛顶行近白像素（三通道 >=200） | **0** |
| 滑动中逐帧 24 帧，同一区域 | **max 0，合计 0** |
| 板面三条无字缝，16 帧 | **合计 0** |
| 弹出列表近白像素 | **0** |
| 板子在其矩形里的裸板底色块（20x24） | **480/480**；关掉板子后 **0**；选回原点 **480/480**；移到别点后旧位置 **0** |

### 四、顶部预设下拉框：仍系统控件，白边已消

抓屏定位到那条白边：字段 537x32，白像素 59 个，全部在 **x 509-510、y 3-32** —— 就是主题画的
**箭头左侧分隔线**，它落在 `rcItem` 推出的箭头矩形**外面**，钩子按 `w - aw` 起填正好漏掉它。
把覆盖范围往左多 4 px（分隔线和三角仍画在原位），复测 **0 个近白像素**。

它是窗口里最后一个系统下拉框；把它也换成画（计划第 4 步）仍是待办，见接手说明。

### 五、验收

| 层 | 命令 | 结果 |
|---|---|---|
| 构建 | `tools\build.ps1 -Target build` | 0 warning，`EzEQ.exe` 433152 B |
| 设计层 | `tools\build.ps1 -Target verify` | **194 项全过**，曲线 vs 输出最差 0.0000 dB |
| 界面层 | `shape_probe`（已改成"本地点击 + 读驱动文件"） | **51 项全过** |
| 界面层 | `island_visual_probe`（新） | 全过，0 白像素 / 0 残留 |
| 界面层 | `ui_probe` / `knobwheel_probe` / `slot_probe` / `presetname_probe` / `saveas_probe` | 全过 |

`knobwheel_probe` 是**本轮的旧失败**：它读启动时打印的旋钮坐标，而那时还没有选中点、板子不存在，
于是滚到了图上。这在上一版 exe 上同样失败（已用 `<backup>\20261130-192644\EzEQ.exe` 复核）。
修法两处：`placeIsland` 在画出板子后重打一次 `logKnobs`（日志必须描述此刻的界面），探针改为读**最后一条**
记录（日志是追加的）。

### 六、这轮之后仍然存在的限制

1. 顶部预设下拉框仍是系统 `COMBOBOX`（白边已压掉，但"两套绘制"的结构还在）。
2. 浮岛滑动时失效的是「旧板 ∪ 新板」那一块（约 404..800 px 宽），频谱会在这块里重合成一遍；位移越大，
   一次重合成的面积越大。实测不影响操作（60 fps 下无丢帧感），但这仍是重复劳动，不是精确的最小区域。
3. 设计层 194 项里没有一项覆盖界面像素；白边/残留只能靠 `island_visual_probe` 守。
### 七、追加（20:20）：预设框也改成画，列表加开启动画

项目维护者接着提了两件事：预设框「偶尔也会漏点白出来」，以及「下拉动画做得更丝滑」。

**预设框**不再是系统 `COMBOBOX`：`drawPresetField` 每帧画在主窗口里（不进静态缓存——它显示的
就是状态，名字一变就得跟着变），点击走 `openPresetPopup`，列表复用同一个 `EzEQPopup`。列表多了
「分节标题」概念（`PopupItem.heading`）：暗一档、键盘跳过、点它不选。删掉的是整套 combo 机制：
`cboPreset`、`fillPresetCombo`、`presetListHeight`、`onPresetSelected`、`comboHookProc`、
`installComboHook`、`paintComboItem`、`g_comboArrowW`、`WM_MEASUREITEM`。

**动画**：列表从字段那条边「长出来」并淡入，约 80–100 ms，每 tick 收掉剩余距离的一半，用的还是
那个 10 ms 重绘定时器（和浮岛滑动同一个钟）。向上打开的列表从底边长，贴字段的边不动。关闭立即。

**这一轮踩出来的两个自伤**，都记下来：

1. 删 `onCtlColor` 时把 `WM_CTLCOLORBTN` 一起删了 —— `BS_OWNERDRAW` 只画按钮面，**边框仍由主题
   用窗口类背景刷填**，于是三个图标按钮变成白框。修法：留一支只为按钮边框的深色刷。
2. 删 combo 时把整个 `WM_DRAWITEM` 分支一起删了 —— 三个按钮连面都不画了。修法：把 `WM_DRAWITEM`
   恢复成只管三个按钮。
3. `placeIsland` 里的「岛没了就关列表」规则误伤了预设列表：平曲线时根本没有岛，列表一开就被关。
   改成只关"锚在岛内字段上"的那两个列表。

`presetname_probe.ps1` 因此重写：不再用 `CB_GETCOUNT/CB_SETCURSEL` 驱动，改成"点字段 → 读列表行 →
读日志里的 `ui: preset name` / `ui: preset loaded`"，并保留两条老断言（标题跳过、Save 后名字不退回）。

复测：build 0 warning；`ez_verify` 194/194；`shape_probe` / `island_visual_probe` / `ui_probe` /
`knobwheel_probe` / `slot_probe` / `saveas_probe` / `outslider_probe` / `presetname_probe` 全过。
像素：标题行（不含 EzEQ 字标）三个按钮近白 **0**；预设列表近白 **0**。
### 八、追加（20:45）：动画方向、双击吃掉点击

项目维护者用两下就试出来了：

1. **动画由下往上播**。`popupShow` 里判断"是否向上打开"写成了 `y + h != 字段底边 + 2`，比的是**底边**，
   而下面打开时 `y == 字段底边 + 2`。于是每个列表都被判成"向上"，`startY = y + h - startH` 让窗口的
   底边固定、上边长出来——看起来就是从下往上撑开。改成比 `y`。
2. **点快了卡住约半秒到一秒**。Windows 把双击时间窗内的第二次点击合成 `WM_LBUTTONDBLCLK`，而主窗口的
   双击分支只喂给画布的 `onLButtonDblClk`，自绘控件没接。结果：点开 → 再点（变双击，落空）→ 再点
   （才关上）→ 要等窗口过期才能再点开。现在 `paintedControlClick()` 同时服务 `WM_LBUTTONDOWN` 与
   `WM_LBUTTONDBLCLK`：对自绘画布/字段来说，双击就是又一次点击；画布本身的双击删点行为不变
   （先判自绘控件，再落到 `onLButtonDblClk`）。

`presetname_probe` 加了两条回归断言：开启动画期间**列表上边不动、高度递增**；以及"双击关掉列表、
紧接着一次单击立刻重开"。两条都用窗口矩形和可见性判断，不需要读屏幕。

另外给 `island_visual_probe` 补了**前置断言**：先确认标题的字标（EzWORD）真的在截屏里，否则后面的
"0 白像素"只是没截到窗口。这一条今天真的用上了——会话锁屏时它立刻报 FAIL，而不是把一切读成 0。
### 九、追加（2026-12-01 10:05）：悬浮扫过时文字闪一下

项目维护者第二次反馈下拉框："指针在文字上快速上下移动时，文字会消失一小会儿"。这次是**绘制路径**的问题，
三处一起收：

1. 列表以前直接往 layered 窗口的 DC 上画——底色、文字各自落到屏幕，重画可能被合成在一半。现在画进
   一张内存位图（按尺寸缓存），`BitBlt` 一次上屏。
2. 文字改成灰阶抗锯齿（`TextRenderingHintAntiAliasGridFit`）：ClearType 需要不透明目的地，而列表在
   前约 100 ms 是 layered 的，亚像素路径正是"画出来是空的"那种情况。
3. `popupTick` 淡入结束时用 `SetWindowLongPtr` 摘掉 `WS_EX_LAYERED`，`popupShow` 每次显示前再加回来：
   窗口此后完全不透明，分层只剩合成开销与风险。

**探针**：`tools\popup_hover_probe.ps1`（新）。合成的 `WM_MOUSEMOVE` 测不出来——`TrackMouseEvent`
会把"指针已不在窗口上"报成 leave、高亮消失、文字反而全在，是个假通过。所以它用**真实指针**逐行扫，
每步抓一帧、逐行数暖色像素：最低一行 56（其余 93–209），同时断言"扫动中确实有行被高亮"（单帧最高
13828），否则第一条会在没人悬停的列表上白给。

复测：build 0 warning；`ez_verify` 194/194；`popup_hover_probe` / `presetname_probe` / `shape_probe` /
`island_visual_probe` / `ui_probe` / `knobwheel_probe` / `slot_probe` / `saveas_probe` / `outslider_probe`
全过。
### 十、追加（2026-12-01 10:55）：把审计的几条修掉，量出了收益

审计报告在 `AUDIT-2026-12-01.md`。这一轮修的是其中的性能与日志条目，**先量再改，改完用同一把尺子复量**
（新探针 `tools\perf_probe.ps1`：自生成粉噪循环 + 固定窗口，四相位各量一次）。

**最要紧的一条不是频谱，是浮岛。** `islandTick` 里 `a.islandX += dx / 4` 整除：剩 2–3 px 时加的是 0，
位置不动、`islandSliding` 永远为真，于是每 tick 失效一次岛区 → **64 次/秒整窗重绘**。窗口看起来完全静止，
实际在不停地画自己。我第一版审计把它写成了"频谱太贵"，是因为量的时候没有把"有没有动画在跑"分开看。

四处改动：

| 改动 | 数字 |
|---|---|
| 滑动步长永不为 0 | 静音可见 **27.7% → 0.52%** |
| 频谱自己一个 33 ms 的钟（动画仍 10 ms） | 播放可见 **19.99% → 8.2%** |
| 定时器开头 `IsIconic` 直接返回（最小化时客户区 0×0 → 层建不起来 → `layersStale` 永真） | 播放最小化 **1.4–2.3% → 0.26%** |
| 头部第四个按钮：频谱开关（`analysisOn` 字段终于有入口；关闭时连采集线程一起停） | 频谱关 **1.7%**（对 8.2%） |

顺带两条日志：`WM_SIZE` 的布局倾倒去抖 300 ms（20 次 resize 的日志从 19.7 KB 降到 791 B），日志超 512 KB
下次启动轮转成 `EzEQ.log.1`。

新 id 追加在枚举末尾（1008），没有占用 1007——那是退役斜率下拉的号，`shape_probe` 断言它不存在。

复测：build 0 warning；`ez_verify` 194/194；`perf_probe` 三相在预算内（8.2 / 0.26 / 0.52）；9 个 UI 探针全过。
### 十一、追加（2026-12-01 11:20）：频谱剩下的 6% 里，90% 不在频谱

把 30 Hz 之后的 6–8% 按阶段拆开（QPC 计时，量完即删）：FFT 0.13 ms、列几何 0.01 ms、补丁合成 0.06 ms，
而 `render()` **3.1 ms × 21 次/秒 ≈ 6.6%**。也就是说算法侧只占 0.4%。

根因在呈现：补丁快路径的条件里有 `!islandHit`——频谱把补丁合成进 `frameDc` 会盖住板子，所以只要补丁
碰到板子就得整窗重绘；而板子压在图上，几乎每个补丁都碰到它。对照测量：**浮岛打开 12.95%，关掉 0.62%**，
差 20 倍。

改法：相交时用同一个 `drawIsland`、只对相交矩形重画板子，然后照旧 `BitBlt` 补丁；同时把 `InvalidateRect`
的目标从"新补丁"改成"累积后的并集"（否则两 tick 一次 paint 时 `rcPaint` 与 `patchRect` 不等，
`EqualRect` 又失败）。

结果：播放可见 **12.95% → 6.02%**（干净版 `perf_probe`），`render()` 每帧 3.1 → 1.3 ms，静音 0.39%，
最小化 0.13%。`island_visual_probe` 通过（板子 480/480 板底色，关掉 0，回原位 480/480，旧位置 0）。

还剩约 1.0 ms/帧是"补回板子"那一下（关掉浮岛时整帧只要 0.3 ms）。两条路：合成时跳过板区，或给板子做
位图缓存，各能把播放开销压到 ~3.8%；再叠"无人操作 20 Hz"可到 ~3.5%。FFT 与补丁合成都不值得再动。
### 十二、追加（2026-12-01 11:50）：定时器按状态给间隔

固定 10 ms = 64 次唤醒/秒，不管是播放、静止还是什么都没发生。现在：

| 间隔 | 条件 | 唤醒/秒 |
|---|---|---|
| 10 ms | 有动画（浮岛滑动、列表开合、拖动、写盘、footer 计数） | 100 |
| 33 ms | 只有频谱在画 | 30 |
| 100 ms | 没动画，频谱关或静音 2 s 以上 | 10 |
| 250 ms | 最小化 | 4 |

输入（点击/滚轮/按键/`WM_SIZE`）把间隔立刻拉回 10 ms，否则浮岛可能延迟 100 ms 才起步；
**不含 `WM_MOUSEMOVE`**——`SetTimer` 会重计时，指针比间隔快时会把下一个 tick 一直推后，动画反而卡。
输入burst 用 `lastInputMs` 保 250 ms 快速窗口，去掉一次窗口恢复抖十次的问题。

也修了自己刚引入的抖动：门限 33 ms 对 33 ms 定时器，每三帧丢一帧（实测 22 fps 不是 30）；现在
"定时器本身在频谱节奏上时每 tick 一帧"。

结果（`perf_probe`，已核对窗口真的在屏幕上 + 频谱真的在动）：

| 场景 | 今早 | 现在 |
|---|---|---|
| 静音、可见 | 27.7% | **0.26%** |
| 播放 + 频谱、可见 | 19.99% | **0.94–1.25%** |
| 播放、最小化 | 1.4–2.3% | **0.26%** |

`perf_probe` 新增前置断言：先截标题字标，字标不亮即报"窗口不在屏幕上"退出——被遮住的窗口收不到
`WM_PAINT`，CPU 会掉到 0.3%，那是假的好看。

## 第二十一轮：频谱开启时点位黄圈被"叠亮"——标记必须自己恢复自己覆盖的像素（2026-12-02 定位，2026-12-03 定稿）

### 现象

开频谱时，动态段的点位周围黄圈从"淡"变成一圈发亮的实心环；动态曲线看着发糊。关频谱就正常。
用户给了正确态截图：**点位的黄色圈始终是淡的**。

### 定位（先造证据，不猜）

- 在 `ez_ui.cpp` 的合成路径上加逐像素计数（只在临时构建里）：`paintNodes` 每覆盖一个像素 `+1`，
  任何"从静态缓存重建"的路径（`paintAnalyserColumn`、普通 paint 的 cache BitBlt）清 0。
  于是 **"这个像素被叠了几次"** 成了可读的数。
- 复现态（707.2 Hz、+3.03 dB、dynOn、频谱开、放歌）8 s：`n0 max=179 … 255 multi=453/1089`——
  点位框里一半像素被叠了几十到两百多次。关频谱时同一位置 `max=1`。

### 根因

`patchAnalyser()` 逐列只重画"该列变了的那段行"，却把**这些段的包围盒**返回给 paint，当作
"这块已经合成好了"。paint 的打补丁分支对整个包围盒补画实时曲线和点位；包围盒里没被重建的行上，
半透明像素（点位 70 alpha 光晕、曲线抗锯齿边）就**盖在自己的上一帧结果上**，一帧一帧累加：
淡黄圈变实心亮环，曲线边变厚发糊。只有开频谱时走这条路径。

### 修法（走了两步，第一步被性能否掉）

1. **先试"整条带重合成"**（2026-12-02 晚）：`patchAnalyser` 只算带，定时器对最终 `pr` 做一次
   `paintAnalyserFull`，合成区与展示区用同一个矩形。**正确性成立**（调试计数 `max=1`），
   但同一探针 1420×980、1 动态段：**9.14% / 11.09%**，而改前是 4.34%——为了 1% 的观感
   付了 5–6 个百分点，等于把这一轮的优化吐回去。**否决。**
2. **定稿"标记自己恢复"**（2026-12-03）：逐列补丁保持原样（性能不变），每帧的标记在画之前
   自己把要覆盖的像素从缓存重建：
   - `restoreMarkBoxes()`：点位框（≈34×34 px/个）先恢复再混合；
   - 活动曲线按**列**恢复（每列曲线上下 4 px），不是整条包围盒——一条钟形的包围盒有整个振幅高，
     逐列只有十行，实测约 1/6 的像素；
   - 实时小圆点单独恢复它的 11×11 框（多动态段时它不一定落在合成曲线上）。
   契约从"返回的矩形都已合成"改成**"哪个标记覆盖，哪个标记先恢复"**——局部、可检查，不再依赖矩形。

### 证据

- 调试计数：整条带方案下 `n0 max=1 multi=0/1089`，连跑 30 s 不变。
- 同场景 A/B（100 Hz、0 dB、频谱开，让光晕压在会动的频谱上）：修前 24 帧黄圈亮度
  78.8 → 86.4 → 95.4（持续爬升），修后 73.6–78.8（不爬升）。
- 707.2 Hz 用户态 5× 放大：一条亮曲线、点位淡圈，与参考图一致。
- 构建 0 warning，`ez_verify` **194/194**。

### 性能（1420×980、一个动态段、浮岛开、45 s 采样）

| 场景 | 改前 | 整条带方案 | 定稿 |
|---|---|---|---|
| 1 动态段、频谱开 | 4.34%（相邻 5.44 / 3.94 / 3.49） | 9.14 / 11.09 | **4.19 / 3.49 / 5.16** |
| 3 动态段 | — | — | 7.25 / 8.79 |
| 1 动态段、**频谱关** | 13.4 / 13.6 | 同左 | **2.44** |

"频谱关"那一行是这一轮顺手修掉的第二个问题：关画面时它每个计量 tick 让整个曲线矩形走普通
paint（整幅重合成），比开着频谱还贵 3.5 倍。改成只失效 `liveSpan`（波段自己的行程范围）后
13.6% → 2.44%。

### 复盘

- "合成了哪块"和"要展示哪块"是两件事；用包围盒去近似一组逐列区间，等于把正确性押在
  "这些行恰好也不用重建"的巧合上。**正确做法是让画上去的东西自己负责擦自己。**
- **正确但更贵的修法也是回归**：先用同一把尺子量代价，再决定要不要留下。整条带方案在调试计数上
  完全正确，代价 5–6 个百分点，直接否决。
- 关画面比开画面还贵，是"临时兜底路径没人量"的典型：先量再改，一行 span 换回 5.5 倍。

---

## 第二十二轮：预设 123 的噪音与咔嗒 + prime 启动修正（2026-12-03）

预设 `build\presets\123.fzeq` 是合法的 v3 文件（FZEQ v2 / State v3 / 1404 B / 6 段），不是旧格式读错。它的 3 个动态段撞上了四个叠在一起的问题：

1. **EzDynVST 进程级单例**：`Engine g_engine` 被所有 `VSTPluginMain` 共用；APO 每行 `VSTPlugin:` 一个实例，3 个动态段实际是最后那个 6 kHz 段串 3 遍。APO 实测（16-bit 白噪）：5977 Hz 比曲线高 **+11.89 dB**，旧插件峰值 −2.12 dBFS；只留 1 个动态段只高 +1.53 dB。两次 `VSTPluginMain` 返回同一指针、给第二个设参第一个跟着变，已直接验证。
2. **动态段 base 增益未下发**：发射器把 `dynRangeDb` 当 `Gain`，插件律从 0 起算；曲线画的是 `gainDb + offset`。实测 5977 的 one-dyn 比曲线高 +1.53 dB，正好等于 `5.66 − 4.17`。
3. **旧阈值未迁移**：预设里的 `−28.24 / −34.12` 在当前相对刻度（−24 = 平时）下等于常开；`--fix-state` 只修过 `EzEQ.state`，没修过 `presets\*.fzeq`。
4. **重建阶跃**：拖动 14 次/秒写配置，每次重建 VST；`reset()` 后前 32 样本仍是 0 dB 系数，再跳到目标。
5. **prime 启动下压（追加）**：`prime(mean)` 用块内原始均值，短块下参考从低处起步，稳态 1 kHz 音在重建后压 0.93 dB（256 样本块）。这是既有问题，`ezdyn_verify` 一直红着。

### 修法

- `EzDynVST.cpp`：每实例 `new Engine`，`opClose` 释放（APO 的 `VSTPluginInstance` 析构确实调 `effClose`）。
- `ez_apo.h`：动态段先发 VST（行程），再补 `bd.gainDb` 的静态 IIR；探测器读 base 之前。
- `ez_presets.cpp::sanitise()`：载入时 `dynOn && dynThrDb < −24.5 → −21`。
- `ez_dyn.h`：① `snapGain_` 时立刻 `designBell()` 并清 `refreshCounter_`；② prime 改用私有 detector+envelope 预跑 4–32 遍、最后一圈均值做种子，音频路径仍只跑一遍。

### 验收

- `build.ps1` 0 warning，`ez_verify` **210/210**；`ezdyn_verify` 96000/48000/44100 全部 **PASS**（steady tone 0.00 dB）。`build\EzEQ.exe` 489472 B，`build\EzDynVST.dll` 200704 B。
- APO 白噪（16-bit）：修复后 123 与静态曲线逐频点一致，峰值 −13.79 dBFS；+12 dB 突发下 125/488/5977 分别 +3.1/+2.9/+3.2 dB，峰值 −13.84 dBFS，无削波；旧插件同一突发在 5977 高 +23 dB、峰值 1.078、6 samples clipped。
- APO 稳态 1 kHz（`--batchsize 256`）：旧插件 80–120 ms 压 0.90 dB；修复后 0.00 dB。默认 batch 65536 下新旧一致（该块长本来就没有下压）。块长依赖：旧下压在 256 为 0.93–1.06 dB、480 为 0.14 dB、≥1024 为 0。
- 真实音乐 Color Cielo 前 10 s（123 配置）：新旧最大样本差 0.0014，1 s 后 RMS 差 ≤0.01 dB；前 0.5 s 的极安静段差 0.17/0.62 dB（−56 dBFS），听不见。
- 真实 UI 加载 123：阈值全为 −21，三条 base IIR 都在。
- **测量口径修正**：32-bit float WAV 喂 Benchmark 会读错，上一轮的 `+5.52 dBFS / 1545 clipped` 作废；16-bit 下同一配置峰值 −2.12 dBFS、白噪不削波，相对结论不变。
- APO `EzEQ.txt` 与开工前一致；`EzEQ.state` / `EzEQ.ini` / `123.fzeq` 在 19:12 用户会话中被更新（切槽/保存），我没有覆盖；A/B 槽仍有 123 旧阈值。**槽位迁移缺口**：第 3 条只覆盖 `.fzeq` 载入，A/B/C 槽走 `SlotSet` 载入不经过 `sanitise`；待拍板是复用迁移还是跑 `--fix-state`。
- **版本号未升、dist 未重打包**。
---

## 第二十三轮：发布版单实例 + 重打 0.2.7（不升版本，2026-12-03）

用户定的新发布规矩：**发布版只允许一个进程**；开发要两个就用运行时 `--multi`，不做两套构建。本轮把 0.2.7 没修完的动态 EQ 四项与单实例一起补进同一个 0.2.7 包。

### 单实例

- `src\ez_host.cpp`：`wWinMain` 在 `setDpiAwareness()` 之后、`CoInitializeEx`/`bridgeInit`/`logBeginSession` 之前检查 `Local\EzEQ.SingleInstance`。已存在则 `FindWindowW(ezeq_ui::kMainWindowClass)`（等窗口最多 500 ms）→ 最小化 `SW_RESTORE` → `SetForegroundWindow` → 静默返回 0；创建互斥体失败按没在跑处理（fail-open）。第一份在退出时关句柄。
- `src\ez_ui.h` 新增 `kMainWindowClass`，`ez_ui.cpp` 注册与 host 查找共用，避免字符串两处。
- `--multi` 只做运行时参数，`commandLineWantsMulti()` 按 token 匹配，不做编译期开关。
- `tools\single_instance_probe.ps1`：无参第一份开窗、第二份 3 s 内退出、第一份仍在；`--multi` 两份都开窗且都活着。PASS。

### 0.2.7 重打包

- 版本号不升，仍 0.2.7；`make_package.ps1` 全闸门过（ASCII/语法/无用户数据/必需文件/版本/覆盖升级），从 0.2.6 覆盖后用户 3 文件逐字节保留、exe 替换、DLL 新增。
- 产物 `dist\EzEQ-0.2.7-win64.zip`：**390385 B**，sha256 `625B5C80881B35A41DCF47D9A72047085C56328E384A08431355075B2AE55514`，7 文件（EzEQ.exe 490496 B / EzDynVST.dll 200704 B / README.txt 20812 B / LICENSE.txt 35149 B / install.cmd / uninstall.cmd / tools\ezeq_setup.ps1）。
- 包内 README 增加动态 EQ 四项修正 + 单实例说明。
- `tools\package_probe.ps1`：空目录解压 → 动态 state → 启动 → 配置 `VSTPlugin:` 指向**包内** DLL（不是 build\）→ 第二份包实例退出 → 第一份仍在。PASS。

### 动态 EQ 四项（与第二十二轮同批）

- 单例 `Engine g_engine` → 每实例 `new Engine`；动态段补 `bd.gainDb` 静态 IIR；预设载入旧阈值 `< −24.5 → −21`；`snapGain_` 立即 `designBell()`。
- 追加 prime：私有 detector+envelope 预跑 4–32 遍、最后一圈均值做种子；`ezdyn_verify` 96000/48000/44100 全 PASS，`a steady tone never triggers` 0.93 → 0.00 dB。
- 构建：0 warning；`ez_verify` 210/210；`build\EzEQ.exe` 490496 B、`build\EzDynVST.dll` 200704 B。

### 现场

- APO `EzEQ.txt` 测试后还原（4381B0C2…）；`EzEQ.state` 由 19:12 用户会话更新，探针备份/还原，未强行覆盖；`EzEQ.ini`/`123.fzeq` 由用户会话决定，探针只备份还原自己的范围。
- 未升版本、未动 0.3.0；`dist` 中同一 0.2.7 被覆盖，旧包留在 `<backup>\20261203-1930-single\EzEQ-0.2.7-win64.zip.before-fix`。




---

## 第二十四轮：拖动时频谱停、EQ 不写 —— `WM_TIMER` 被饿死（2026-12-04）

用户报：**按住一个点拖动时，频谱似乎不实时更新，EQ 也不在 0 延迟更新；拖动态点位时尤其明显。**
本轮只做取证，**产品代码一个字未动**。

### 问了什么、怎么问的

`out\probe-drag\`：`src\` 的插桩副本（`App::ProbeCounters`，改动见 `INSTRUMENTATION.diff`），
在每次手势的 `WM_LBUTTONUP` 写一行计数：
`moves / paints / ticks / settleTicks / specTicks / writes / maxTickGapMs / paintMs / busyPct`。
`tools\drag_probe.ps1` 用**真实硬件输入**（`SetCursorPos` + `mouse_event`）拖动，不用 `PostMessage`——
旧 `latency_probe.ps1` 那种「每 16 ms 投一条消息」的拖动，消息队列永远跟得上，看不到这一类故障。
五种条件：A 投消息 16 ms（对照）、B 按下不动、C/D/E 真实 16/4/1 ms。

### 数据（每格 = 一次 2 s 的手势）

| 窗口 client | 单帧耗时 | 绘制占用 | 定时器 tick | 频谱分析 | 写盘 |
| --- | --- | --- | --- | --- | --- |
| 940x640 静态点 | **5.3–5.5 ms** | 61–64% | 114–121 | 114–121 | 22–24 |
| 940x640 动态段 | 5.7–6.2 ms | 67–70% | 109–112 | 109–112 | 22–24 |
| **1919x1058 静态点** | **27.7–28.5 ms** | **97.5–99.6%** | **0** | **0** | **0** |
| 1919x1058 按下不动 | 21.2 ms | 98.9% | 92 | 92 | 2 |

1919x1058 是用户自己日志里的窗口尺寸（`ui: window 1941x1114 client 1919x1058`）。

### 根因

**拖动期间 UI 线程被整帧重绘占满，而 `WM_TIMER` 是队列里优先级最低的合成消息，
只要一直有帧待画就一次都轮不到。**

链条：

1. `onMouseMove`（`ez_ui.cpp:5345-5355`）每收到一条 `WM_MOUSEMOVE` 就 `InvalidateRect(hwnd, nullptr)`；
   `wndProc` 开头（7169-7182）对 `WM_MOUSEMOVE` 一律清 `cacheValid / curveValid / patchValid`，
   于是**每条鼠标消息 = 一次整窗重绘 = 静态层 + 曲线层 + 节点层 + 岛全部重建**。
2. 19 寸窗口下这一帧 28.5 ms，指针 16 ms 就来一条 → 队列里**永远有一块待画的区域**。
3. `WM_TIMER` 只在「没有别的消息可处理」时才合成，于是**整个拖动过程 tick = 0**（实测）。
   按下不动时没有待画区域，tick 立刻恢复 92 次/2 s —— 同一套定时器，差别只在「指针在动」。
4. 两件事都挂在这个 tick 上：
   - `spectrumTick()`（7359）→ `Spectrum::poll()` → `analyse()` 才做 FFT、才更新 `db_[]`。
     tick = 0 ⇒ 频谱数据**一帧都没前进**，而绘制仍以 35 fps 把**同一份旧数据**重画一遍 → 看起来冻住。
   - `kTimerSettle`（7516）→ 70 ms 限速 + 120 ms 空闲项 → `writeConfig()`。
     tick = 0 ⇒ 拖动期间**写盘 0 次**，音频停在拖动开始前的曲线，直到松手 120 ms 后才补上 ——
     这正是 2026-10-14 用「限速取代去抖」修掉的那个症状，被消息优先级从另一个入口重新造了一遍。
5. 动态点位更明显：一帧里多了行程填充、实时曲线、浮岛翼；且 `updateDynMeters()` 也在这个 tick 上，
   所以拖动时**用户正在盯的那条动态曲线与电平表同样停摆**。940x640 实测动态段每帧 +12–15%
   （5.3 → 5.7–6.2 ms），窗口一大就先跨过悬崖。

### 修法（未实施，等拍板）

- **方案 1（小、一处收口）**：周期 tick 不再用 `WM_TIMER`。一个可等待定时器线程每 10 ms
  `PostMessage(WM_APP_TICK)`，用「已有未处理 tick」标志合并 —— posted 消息优先级高于绘制与输入，
  于是 UI 再满，tick 也按帧率来。所有定时工作（分析、写盘、浮岛滑动、列表动画、footer 计数）一起得救。
- **方案 2（结构性）**：① FFT/`analyse()` 搬到已有的采集线程（它每 10 ms 醒一次、本来就在读环），
  UI 读「已发布的那一份」，用发布序号判新 —— 分析不再依赖消息循环；
  ② `commit()` 里按 70 ms 限速**自己**触发写盘，tick 只负责尾沿 —— 写盘由编辑驱动，不由时钟驱动。
- **后续（另一轮）**：拖动帧只失效「曲线区 ∪ 浮岛」，不再整窗 + 不再丢静态层 —— 28.5 ms → 数毫秒，
  点跟手也一起解决。这一条动的是分层失效规则，单独做。

需要提前说清的**新增风险**：方案 2② 一旦让拖动期真的按 14 次/秒写盘，含动态段的配置就会
**每写一次重建一次 VST**（第 22 轮第 4 条）。那次的 `snapGain_` + prime 把「重建阶跃」压到
`ezdyn_verify` 0.00 dB，但 2 s 自参考包络每次重建都会重新播种 —— 14 次/秒重播是否听得出，
只能靠听，不能靠量。方案 1 不会放大这个问题（写的频率与今天一样，只是拖动期也真的会写了）。

### 现场

- 探针写了真实的 `C:\Program Files\EqualizerAPO\config\EzEQ.txt`：跑前备份到
  `out\EzEQ.txt.before-dragprobe`，跑后还原，sha256 `4381B0C24BF38543CCB04EE61888A9EBCBC37EC7AAF3F8307AE037442F9EED8D`
  （120 B，与 11-30 记录一致）。`build\EzEQ.state` / `EzEQ.ini` 未被触碰（仍 16:48:57 / 4232 B / 49 B）。
- 探针副本留在 `out\probe-drag\`（≈2.2 MB，只留 `src\` + `build\EzEQ.exe` + 3 个脚本 + `INSTRUMENTATION.diff` + `README.md`），
  不进包、不进 `build\`。产品 `src\`、`dist\`、版本号均未改。

---

## 第二十五轮：tick 换成 posted 消息，拖动不再饿死频谱与写盘（2026-12-04）

> **本轮的机制已被第二十六轮替换。** 线程版稳态代价 +0.31 点/核被否；随后那版循环驱动又有一个致命缺陷。最终设计见第二十六轮——这里保留的是发现问题的过程，不是当前实现。

上一轮定位到根因：拖动期间 `WM_TIMER` 一次都不来（[第二十四轮](#第二十四轮拖动时频谱停eq-不写--wm_timer-被饿死2026-12-04)）。
本轮按**方案 1**修：周期 tick 不再用 `WM_TIMER`。

### 改了什么（只动 `src\ez_ui.cpp`）

| 位置 | 改动 |
| --- | --- |
| 常量 | 新增 `kMsgTick = WM_APP + 1`，并在旁边写清为什么不是 `WM_TIMER`（附实测数字） |
| `App` | `tickTimer / tickStop / tickThread / tickPosted` 四个成员 |
| 新增 tick 段 | `tickThreadProc`（等可等待定时器 → 合并后 `PostMessage(kMsgTick)`）、`armTick`、`startTick`、`stopTick` |
| `setTimerInterval` | `SetTimer` → `armTick`（周期语义不变：同周期不重置倒计时，改周期重启倒计时） |
| `WM_CREATE` | 两个 `SetTimer` → `startTick` |
| `case WM_TIMER:` 两个分支 | 合成一个 `case kMsgTick:`，`settleTick()` 提成独立函数放在帧判定之前 |
| `WM_DESTROY` | 两个 `KillTimer` → `stopTick`（join 线程后再放 handle） |

理由：`WM_TIMER` 是最低优先级的合成消息，只在队列里没有别的东西时才产生；拖动期间整窗每帧 28.5 ms、
指针 16 ms 就来一条，队列里永远有待画区域，于是 tick = 0。posted 消息先于绘制与输入被取出，
并且用 `tickPosted` 保证队列里最多一个 tick（忙时合并而不是堆积一串帧，否则松手后会一口气补画）。

### 验收（`out\probe-drag`，同一把尺子，每格一次 2 s 手势）

| 窗口 client | 场景 | tick | 频谱分析 | 写盘 | 单帧 |
| --- | --- | --- | --- | --- | --- |
| 1919x1058 | 改前 · 拖动 | **0** | **0** | **0** | 27.7–28.5 ms |
| 1919x1058 | 改后 · 拖动 | **77–84** | **77–84** | **23–24** | 28.2–28.5 ms |
| 940x640 | 改前 · 拖动 | 114–121 | 114–121 | 22–24 | 5.3–5.5 ms |
| 940x640 | 改后 · 拖动 | 128–131 | 128–131 | 26 | 5.3–5.6 ms |

- 用户实际窗口（1919x1058）从「整个拖动 0 tick」变成「每个拖动 38–40 tick/s」，频谱数据每 tick 前进一次，
  写盘按 70 ms 限速真的落到 11.5–12 次/秒。
- 单帧成本**没变**（28.2–28.5 ms），变的只是绘制不再挤掉 tick：绘制占用从 97.5–99.6% 降到 87%。
- tick 速率与改前一致：`timerMs=33` 时实测 30.2–32.2/s（改前 `WM_TIMER` 同为 ~30/s），所以没有「偷偷提速」。

### 回归

- 构建 **0 warning**；`ez_verify` **210/210**；`build\EzEQ.exe` 491008 B（+512 B）。
- `latency_probe.ps1`：拖动期 **13.2 次/秒**写盘、0 错误（改前 11.0–11.3）。
- `island_visual_probe.ps1` PASS（滑动逐帧、列表开合、浮岛收放 —— 全走这个 tick）；`outslider_probe` PASS；
  `popup_hover_probe` PASS；`shape_probe` PASS（"every band control reached the driver file"）。
- `knobwheel_probe.ps1` 原来是 FAIL，原因**与本次改动无关**：它断言 `EzEQ.state` 是 v2（1928 B），
  而 12-02 动态段之后存档已是 v3（4232 B），用**改前的 0.2.7 exe 跑同一条断言一样 FAIL**。
  顺手把断言改成 v3/4232，改后 PASS。
- 最小化/还原：`250 ms → 10 ms → 100 ms`，tick 正常重挂；退出 `writes=… errors=0`。

### 代价（必须说的一处）

60 s 定长采样、同一份曲线、放同一段粉噪：**改前 1.86%（1.82/1.90）→ 改后 2.42%（2.47/2.37）**，即 +0.56 个核的百分点。
其中 **0.31 个百分点是 tick 线程自己的 CPU**（实测 `tickThreadCpuMs` 每 5 s 约 15 ms，30 次/秒 ≈ 每次唤醒 0.1 ms）；
静音态两版在 0.2–0.4% 之间，差异在该探针分辨率（0.1 点/量子）以内。

**没有把它当成可接受**：还有更便宜的同效做法 —— 不起线程、不发消息，把 tick 改成消息循环自己问定时器
（`MsgWaitForMultipleObjects` 等 handle + 每轮 pump 之间 `WaitForSingleObject(timer, 0)`），
代价接近 0。它需要把帧判定提成函数、并改 `ez_host.cpp` 的循环，本轮没做，等拍板。

### 一个事故与修复（如实记）

`latency_probe.ps1` 和 `knobwheel_probe.ps1` 为了从空曲线开始，会**删除 `build\EzEQ.state`**。
本轮跑它们验证时，把用户 16:48 存档（槽 A 六点 `123`、槽 C 六点、当前槽 B 空）删掉了。
恢复来源 `out\diag_123\ui_load\EzEQ.state.loaded123`（12-03 19:05）：槽 A 六点、`band 4 dynOn=1` 与
14:05 日志的 `dyn wing target 236 (band 4 dynOn 1)`、`slot A 6 points`、`activeSlot 1` 逐项对上；
恢复后启动日志 `state: slots loaded from disk=1 active=1 points=0`，开-关一次后哈希不变（`D031E3FD…`）。
两个探针已改成**跑前备份、跑后还原**（与 `perf_probe.ps1` 同一套做法），并各跑一遍验证存档哈希不变。

### 现场

- `EzEQ.txt` = `4381B0C2…`（120 B，与改前一致）；`EzEQ.state` = `D031E3FD…`（4232 B，用户槽位）。
- 版本号未升（仍 0.2.7）、`dist` 未重打包 —— 打包与版本由下一轮决定。
- 探针留在 `out\probe-drag\`（含 `INSTRUMENTATION.diff`、`README.md`）；临时 A/B 目录 `out\perfab` 已删除。


---

## 第二十六轮：tick 只在按住不放时才额外驱动（2026-12-04 定稿）

用户拍板：**平时完全回到原来那套（WM_TIMER + 自适应 10/33/100/250），只有按住拖动的那个特殊场景才需要额外驱动**，因为核心需求是占用低。
本轮把上一轮的机制整个换掉，两个中间版本都留了实测证据。

### 被否的两个中间版本

**(a) 独立线程 + PostMessage（第二十五轮那版）**
饿死问题确实修好了（拖动 77–84 tick/2 s、写盘 23–24 次），但它每 tick 付一次线程唤醒 + 一次投递。
60 s 定长采样、同一份曲线、同一段粉噪、窗口置前：**1.86%（1.82/1.90）→ 2.42%（2.47/2.37），+0.56 点/核，且是稳态持续付**。
用户原话：只在按住时才该增加，平时不能提升占用。**否。**

**(b) 去掉线程，改由消息循环等定时器句柄**
本该几乎免费，但 `MsgWaitForMultipleObjects` 等在 **auto-reset** 句柄上会把信号吃掉，循环里的检查再也看不到它：
闲置时 tick 永远不来，**频谱冻结**（用户当场看到新开的窗口频谱是静止的）。
这也让那次测到的 0.22% 成了假数据——频谱没在跑，CPU 当然低。教训：**性能数字必须先证明功能在跑**。

### 定稿：一个函数，两个调用者

| 场景 | 驱动 |
| --- | --- |
| 平常（播放/待机/动画/写盘尾沿） | `WM_TIMER` → `runTick()` / `settleTick()`，`SetTimer` 两路原样不动 |
| 按住拖动（点位、旋钮、行程柄、动态滑块、输出滑块） | `WM_MOUSEMOVE` → 同一个 `runTick(a)` |

WM_TIMER 的问题不是周期而是**派发**：它是队列里最低优先级的合成消息，拖动时永远有一帧待画，于是整个手势 0 tick。
而拖动本身每帧就有一条鼠标消息，**拖动就是它自己的时钟**——不需要第二套机制，只是多一个调用者。不拖时 `isDragging` 为假，这一行只是几次比较。

顺带把 `dragging` 判据统一成 `isDragging(a)`：原来内联写的只有三种手势，拖**动态行程柄**和**动态滑块**其实走了另一条更慢的路径。

### 数字（1919x1058，一次 2 s 手势）

| 条件 | tick | 频谱分析 | 写盘 | 单帧 |
| --- | --- | --- | --- | --- |
| 改前 · 拖动 | **0** | **0** | **0** | 27.7–28.5 ms |
| 改后 · 拖动（posted 16 ms） | 126 | 126 | 26 | 25.0 ms |
| 改后 · 拖动（真实 16/4/1 ms） | 79–86 | 79–86 | 24–26 | 25.1 ms |
| 改后 · 按住不动 | 103 | 103 | 1 | 19.2 ms |

**稳态播放（无任何交互）**：改前 1.50%（1.88/1.12）→ 改后 1.34%（1.56/1.12）。两次样本自己就差 0.76，**属同一水平**。
**静止时频谱确实在动**：两次抓帧逐像素比对图区，改前 2.6%、改后 2.3% 的采样像素变化。

### 回归

- 构建 **0 warning**、`ez_verify` **210/210**、`build\EzEQ.exe` 490496 B（与改前同尺寸）。
- `island_visual_probe` PASS（滑动/列表/浮岛都走这个 tick）；`latency_probe` 拖动期 **13.2 次/秒**写盘、0 错误、跑完存档哈希不变。
- 最小化 `250 ms` → 还原 `10 ms` → 空闲 `100 ms`；退出 `writes=1 errors=0`。
- `EzEQ.txt` 与 `EzEQ.state` 已还原并逐字节校验（`4381B0C2…` / `D031E3FD…`）。

### 留下的教训

- **"更好的机制"要先证明功能在跑再报性能**：中间版本 (b) 的 0.22% 看上去像大胜，其实是频谱没跑。
- WM_TIMER 的低优先级是**派发缺陷**，不是周期缺陷；在用手势已经是每帧一条消息的地方，解药是"用它自己那条消息"，不是换时钟。

---

## 第二十七轮：长时间拖动的"越拖越卡"——不是泄漏（2026-12-04）

报告：**用 123 配置拿一个点不停拖，拖久了帧数和反应明显下降，怀疑性能泄漏。**

### 怎么测的

`out\probe-drag\tools\soak_drag.ps1`（插桩副本）：加载槽 A（123 六点、三个动态段），
真实硬件拖动，每 15 s 一块、块间采样 audiodg；应用自己每 5 s 写一行趋势：
`paintMs / paints / ws / priv / gdi / user / hnd`。**每块都断言 `dragNode=1`**——第一版没断言，
抓到的是"按住按钮在窗口上划"而不是拖动，那次数据作废（`dragNode=0`）。

### 3 分钟连续拖动（12 块，全部真拖动）

| 指标 | 起 | 末 |
| --- | --- | --- |
| EzEQ 工作集 | 54.9 MB | 56.0 MB（中间有回落到 55.2） |
| EzEQ 私有字节 | 37.0 MB | 38.2 MB（同样有回落） |
| GDI / USER 对象 | 38 / 25 | 38 / 25 |
| 句柄 | 226 | 223 |
| 帧率（tick/s） | 33.2 | 33.4 |
| 单帧 | 19.8 → 约 32 ms | 29–35 ms 稳定 |
| audiodg 工作集 | 34.0 MB | 35.6 MB（有回落） |
| audiodg 句柄 | 352 | 345 |
| audiodg CPU | — | +43 s / 180 s ＝ **24% 一个核** |

结论：**没有泄漏**。内存只在高水位上下摆动、GDI/USER/句柄不涨、帧率 3 分钟不变。
CPU 时钟也排除：`Win32_Processor` 3700 MHz、`% Processor Performance` 117% 全程稳定（不是掉频）。

### 真正贵的是两件事

**(1) 拖动帧本身就是 30 ms。** 1919×1058 下一次拖动帧 ≈30 ms（≈33 fps、≈0.9 个核）。
把频谱图关掉再拖，仍是 29–32 ms —— **不是分析器**，是"每条鼠标消息就整窗重绘、并丢掉静态层/曲线层/节点层"
（`wndProc` 对 `WM_MOUSEMOVE` 统一清 `cacheValid / curveValid / patchValid`，`onMouseMove` 再 `InvalidateRect(nullptr)`）。
与上一轮改动无关：改前实测 27.7–28.5 ms。
体感上的"越拖越卡"是**按下头几秒更便宜**（首段趋势 19–22 ms，约 50 fps），随后稳定在 32 ms（31 fps）。

**(2) audiodg 被写盘拖住。** 拖动期 12 次/秒写配置，123 有 3 个动态段，每次写盘 APO 重建 3 个 VST 实例：
按 audiodg CPU 增量 ÷ 写盘次数算，≈17–20 ms/次，稳态 **24% 一个核**。这是"反应变慢"的来源——
音频线程有近四分之一的时间在重建插件，新配置自然上得慢。

### 建议（未实施，等拍板）

- **A. 让拖动帧只画变化的部分**：拖动时只失效"曲线区 ∪ 浮岛"，保留三层缓存。预计 30 ms → 个位数毫秒，
  拖动期 CPU 从 ~0.9 核降到 ~0.2 核。风险明确：这正是 2026-12-02 把动态曲线画坏的那类"区域内重绘"，
  必须配像素/视觉门禁（逐帧计数 + 连续抓帧），不能只看"看起来对"。
- **B. 拖动期放宽写盘节流**：含动态段时 70 → 200 ms，audiodg 的 24% 降到约 10%；
  代价是动态段参数跟随变慢（静态曲线仍跟手）。

### 现场

- 期间两次把 `build\EzEQ.state` 弄脏（槽 B 多出一个点、槽 A band 4 的动态参数被重存），
  已用 12-03 的校验基线复原：`EzEQ.state` = `D031E3FD…`、`EzEQ.txt` = `4381B0C2…`（120 B），
  并让程序自己重新生成驱动文件后逐字节核对。
- `latency_probe.ps1` / `knobwheel_probe.ps1` / 本次 `soak_drag.ps1` 都会写真实存档或驱动文件：
  前两个已改成跑前备份跑后还原，`soak_drag.ps1` 只用 `out\probe-drag\build` 自己的存档。

---

## 第二十八轮：拖动态点位为什么废 —— 计量器每 tick 被销毁（2026-12-04）

报告：**拖动动态频段的点位非常明显**：点位跟随差、动态段像变回静态、松手后跳一下。

### 根因（代码 + A/B 都确认）

`updateDynMeters` 原本**每个 tick** 都按「频率浮点精确相等」重新认领 `dynMeter[]`。
拖动会改频段的 `freq`，于是下一 tick 认领不到 → `fresh[b]` 默认构造 → 该段的包络、2 s 自参考、
偏移**每 tick 被打回零**。结果：**动态段在拖动期间完全不起作用**，松手后才恢复。

### A/B（同一份状态、同一段 40 s 拖动，只差这一个门）

测试状态把 band 4 的律改成一定触发（range +10 dB、thr −40，电平约 −24）：

| | 拖动中 `level` | 拖动中 `offset` |
| --- | --- | --- |
| 改前（每 tick 认领） | 钉死 **−24.0**（参考未就绪的默认值） | 0.00 / engage 0，**整整 40 s 无效**；最后一条（松手后）才 4.02 dB |
| 改后（只在 `structureRev` 变化时认领） | −24.7 → −23.8（在累积） | **8.63 → 9.13 dB，engage 1 全程** |

### 改法

- `ez_ui.cpp::updateDynMeters`：认领加门 `a.meterStructureRev != s.structureRev`。
  `pointInsert` / `pointErase` / `pointResort` 都会 bump `structureRev`（`ez_model.h`），
  所以"位置会动"的三种情况仍然重新认领；拖动期间不认领，但每 tick 仍更新 `meterFreq[]`，
  保证下一次认领还能按频率对上。
- 预设载入 / 切换槽位是整份状态替换：`applyState`、`pushState` 里把 `meterStructureRev` 置成
  `0xFFFFFFFF` 强制重新认领。
- 顺带修命中优先级：行程柄（点右侧 +16 px，与点位同为 11 px 半径，两圈重叠 6 px）原来**先于**点位判定，
  按在动态点右侧 5–11 px 会拖到行程柄——"点不跟手、另一个参数在动"就是它。现在点位优先，
  实测按在 +8 px 仍是 `probe: down dragNode=1 range=0`。

### 还没修的那一半（帧成本）

拖动帧实测（1919×1058、真实拖动、123 曲线）：
`renderStatic 3.3 + 曲线层 10.5 + 分析器整幅重合成 17.4 + 其余 1.0 ≈ 32–37 ms`。
方案与验收门禁写在 `60-设计文档\EzEQ-拖动手感方案-2026-12-04.md`（S1 拖动帧只碰"被拖波段列区间 ∪ 浮岛"）。
本轮没动渲染路径。

### 环境

- 用户当时正在用 `build\EzEQ.exe`（pid 52828），全程未打扰：A/B 都在 `out\probe-drag\build` 与临时
  `out\dyn-control` 里用 `--multi` 跑，临时目录跑完即删。
- 驱动文件用用户会话里那份复原：2043 B / `313F1973…`（就是这个文件，不是我改出来的内容）。

---

## 第二十九轮：猛拖之后主曲线与点位脱开 —— 缓存层被"误标为有效"（2026-12-04）

报告（附截图）：**猛拖动态点位、一下跨很多频段/分贝之后，黄色主曲线与正在拖的那个点明显错位，点位手感与响应急剧变差**；不猛拖不发生。并指出 EQuart 没有这个现象。

### 根因

`updateDynMeters` 结尾无条件写 `a.curveValid = true;`（`ez_ui.cpp:4705` 一带），依据是注释里那句
「曲线层仍然描述曲线的静止形状」。**这句话只在"层构建之后模型没再变过"时成立**。

一条鼠标消息里的顺序是：

```
onMouseMove  -> commit() 改了模型, 把 curveValid 置 false
runTick      -> spectrumTick -> updateDynMeters -> 又把 curveValid 置 true   （拖动期 tick 由鼠标消息驱动，第二十六轮的改动）
frame 判定   -> 整窗失效 -> WM_PAINT
paint        -> if (!a.curveValid) 为假 -> 跳过 renderCurveLayer
```

于是**画出来的是上一次真正重建时的曲线**，而点位与实时曲线是每帧按当前模型画的 → 两者脱开。
只在这个条件成立时触发：`moved`（某动态段偏移变化 >0.05 dB）且拖动正在进行 ——
也就是"有动态段 + 拖得快"，正好是报告里描述的那一类操作。

### A/B（同一份 123 曲线、同一段 15 s 猛拖；两版都带同一个"陈旧层检测器"）

检测器：构建曲线层时记下模型签名（FNV over 每个点的 enabled/type/freq/gain/q/slope/dynOn + pointCount + 输出），
每次 paint 若 `curveValid` 为真但当前签名不同，就计一次 **stale**。

| 版本 | stale（信任了陈旧层并照原样画出的帧数） | curveBuilds |
| --- | --- | --- |
| 改前 | **31** | 290 |
| 改后 | **0** | 313 |

### 改法

`updateDynMeters` 里那句改成有条件的：

```cpp
// 只有"可能让它变陈旧的东西"才有资格宣布它仍然有效。
// 这里没有改过模型，所以只在没有拖动、也没有待写编辑时才可以担保。
if (!isDragging(a) && !a.dirty) a.curveValid = true;
```

`isDragging` 在文件后半段定义，前面补了一个前向声明。

### EQuart 的做法（用户要求对照）

EQuart 是 **egui 0.37 + wgpu 的立即模式 UI**：`src\editor\mod.rs` 里 `animated` 包含 `self.drag.is_some()`，
拖动时直接 `request_repaint()`；每帧把编辑器整份重新提交一遍（响应曲线是 `Shape::line` 折线，点位是同一次
提交里的圆），它**没有"曲线缓存层"这种东西可陈旧**。它的缓存只有图标纹理、主题样式、预设目录列表。
所以"曲线与点位不可能错位"是结构性的，不是某个补丁。

EzEQ 不能整体照搬（那会丢掉 0.2.5 那一轮的闲置 CPU 优化），可搬的是**契约**：
缓存层只能由"可能让它变陈旧的那一方"宣布有效；更彻底的做法是让拖动帧不再依赖这份缓存
（即第一轮方案里的 S1：只重合成被拖波段的列区间 ∪ 浮岛），那样"信不信缓存"不再是个需要判断的问题。

### 仍未修的一半

拖动帧成本 32–37 ms（`static 3.3 + 曲线层 10.5 + 分析器整幅 17.4 + 其余 1.0`），
这是"点位最多落后一帧"的剩余来源；方案见 `60-设计文档\EzEQ-拖动手感方案-2026-12-04.md` 的 S1。

### 环境

- 对照与验证都在临时树（`out\probe-drag`＝带检测器的改前版、`out\curve-fix`＝带检测器的改后版）里用
  `--multi` 跑，跑完两个临时树已删。
- 用户存档与驱动文件按会话备份复原：`EzEQ.state` = `023B8FD4…`、`EzEQ.ini` = `A368A002…`、
  `EzEQ.txt` = `313F1973…`（2043 B）。

---

## 第三十轮：拖动修复的代码与性能审计（2026-12-04）

用户确认手感已对，要求审代码与性能。报告在 `60-设计文档\EzEQ-拖动修复审计-2026-12-04.md`。

### 审出的一条 P1（本轮当场改掉）

第 29 轮那个修法用的是 `if (!isDragging(a) && !a.dirty) a.curveValid = true;`——**是猜"谁动了模型"**：
挡不住非编辑造成的失效（视图切换/缩放/尺寸变化只清 `curveValid`），而且 wheel 改 Q 的那一帧
`dirty` 刚在 `settleTick` 里被清掉，仍可能误判一帧。
已改成**不变量**：3 处失效点都 `++curveDropped`，层建好时 `curveBuilt = curveDropped`，只有相等才允许
重新宣布有效。复测同一段 15 s 猛拖：`stale=0`、曲线层重建 307 次（每帧都重建）。为它加的
`isDragging` 前向声明也删掉了。

### 性能结论

| 状态 | 结果 |
| --- | --- |
| 静音无交互 45 s | **0.24%** 一个核 |
| 放歌无交互 40 s×3 交错 | 今天中位数 **7.34%**，0.2.7 基线中位数 **7.58%**（同量级） |
| 猛拖 15 s | **92.7%** 一个核；单帧收敛到 **29.15 ms**，`stale=0` |

拖动帧成本归属没变（static 3.3 + 曲线层 10.5 + 分析器整幅 17.4 + 其余 1.0），这是 S1 的目标；
每 tick 的活严格更少（去掉了每 tick 的 24×24 频率认领循环）。

### 回归

0 warning、`ez_verify` 210/210；六个 UI 探针全 PASS（`outslider` 首轮 FAIL 为假失败：上一支探针把驱动文件
写成平曲线，单独重跑 PASS）。用户存档/ini/驱动文件按会话备份复原并校验。

### 遗留建议（未改）

`applyState` 与 `pushState` 各自设 `meterStructureRev = 0xFFFFFFFF` 哨兵 = 同一件事两处写，
建议收敛成 `replaceState(a, s)`（约 10 行）。其余 P2（`binPower[]` 每 tick、哨兵法、局部 `dragging` 命名）
记录了理由但不动。