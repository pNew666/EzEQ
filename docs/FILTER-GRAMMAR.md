# EzEQ ↔ Equalizer APO 滤波器语法契约（实测）

**这份文档是 EzEQ 序列化器的规格。** 每一条都带实测数据，不是从文档抄的。方法：用 Equalizer APO 自己的 `Benchmark.exe` 渲染同一段激励的平直版与滤波版，做 `H(f)=WET/DRY`，与解析式 RBJ 响应按 1/12 倍频程带平均比对（`tools/run_transfer_test.ps1`）。

## 一、EzEQ 发出的形式：显式数值系数的 `IIR`，不用内建滤波器类型

**默认路径（实际发布的）：**

```
Filter: ON IIR Order 2 Coefficients 0.996267260339 -1.98527873162 0.989562677668 1 -1.98527873162 0.985829938007
Preamp: -5.70304339325 dB
```

**退路（采样率不可知时）：** 符号形式，由 Equalizer APO 在自己的采样率下求值。

```
Eval: fc = 1000
Eval: g  = 12
Eval: q  = 1
Eval: A  = 10^(g/40)
Eval: w0 = 2*pi*fc/sampleRate
Eval: al = sin(w0)/(2*q)
Filter: ON IIR Order 2 Coefficients `1+al*A` `-2*cos(w0)` `1-al*A` `1+al/A` `-2*cos(w0)` `1-al/A`
```

`Preamp: <g> dB` 用于总增益。解析器对空白和对齐不敏感，`#` 之后是注释。`Biquad` 是已归一化形式（隐式 `a0 = 1`），所以二阶节写 `b0 b1 b2 1 a1 a2`，一阶节写 `b0 b1 1 a1`。

### 数值 vs 符号：为什么默认是数值

两者在音频上等价，实测只差 **0.0024 dB**（A/B 直接比两次渲染），解析开销也无差别（5.90 vs 5.95 ms）。**选数值不是因为它更准，而是因为它只有一份真相。**

符号形式要求把 `designSections` 的系数公式用**字符串**再写一遍。那样 EzEQ 就有了两套独立实现：一套画曲线，一套写公式，靠人保证它们一致。**这正是"图不对声"这类 bug 的产地。** 数值形式下画曲线和序列化用的是同一份 `Biquad[]`，不一致在结构上不可能发生。

代价是 EzEQ 必须自己查设备采样率（WASAPI `IAudioClient::GetMixFormat`）并在变化时重新下发 —— 采样率错了曲线会整体偏移，所以这条路径**必须记日志**。查不到时退回 48000 Hz 并**大声记录**。

**`Eval:` 的取用顺序：** 先 `Eval:` 定义变量，再在系数位置用反引号 `` `expr` `` 引用。`sampleRate`、`pi`、`sin`、`cos`、`sqrt` 都可用。§1 的符号形式**不需要知道采样率**，这是它唯一比数值强的地方。

### 为什么是 `IIR`，而不是内建类型

内建类型（`PK`/`LP`/`HP`/`LS`/`HS`）看起来更自然，但实测下来它有一整套约束（见第三节），而 `IIR` 一条都没有：

| 需求 | 内建类型 | `IIR` 显式系数 |
|---|---|---|
| 任意阶 Butterworth 级联 | ✗ 没有一阶节，奇数阶做不出来 | ✓ `IIR Order 1` 实测可用 |
| 搁架斜率 24/48 dB/oct | ✗ `LS` 不认 Q，Butterworth Q 下发不了 | ✓ 任意 Q |
| 画曲线 = 出声 | ✗ 要靠模型对齐，搁架那条对不上 | ✓ **同一组系数，不可能不一致** |
| 解析开销 | 5.65–6.13 ms | **5.90–6.04 ms（无差别）** |

### 实测验证

单滤波器层面：

| 测试 | 结果 |
|---|---|
| `IIR Order 2` 下发 RBJ PK（1000 Hz +12 Q 1） | **0.020 dB**，1 kHz 处 11.977 对 11.976，与内建 `PK` 同一数值 |
| `IIR Order 1` 下发一阶低通（5 kHz） | **0.056 dB**，Fc 处 **−3.015 dB**（一阶标志） |
| `Eval:` 符号形式 vs 同一滤波器的数值系数 | **0.0024 dB** ← A/B 直接比两次渲染 |
| `IIR` 的系数命名 | **`a` 是分子、`b` 是分母，与 RBJ 相反** |

整套预设端到端（`ez_emit` 发射 → Equalizer APO 真实渲染 → 比对 **UI 会画的那条曲线**）：

| 预设 | 最差带偏差 | 覆盖内容 |
|---|---|---|
| `bell` | **0.037 dB** | 全部 6 档 Bell 斜率 |
| `cuts` | **0.205 dB** | 全部 12 档切分斜率，含奇数阶（一阶节） |
| `shelves` | **0.138 dB** | 全部搁架斜率 + Tilt + Notch + BandPass |
| `mixed` | **0.320 dB** | 9 点真实风格预设 |
| `flat` | **0.000 dB** | 只有 Preamp，无滤波器 |

复现：`powershell -File tools\verify_all.ps1`。

**系数行顺序：`a0 a1 … aN b0 b1 … bN`，共 `2(N+1)` 个，`a`=分子（前馈），`b`=分母（反馈）。** 这个命名和 RBJ 相反，写反了是一个安静的错误 —— 滤波器会变成一个完全不同的东西而不报错。

## 二、内建类型的实测结果（仍然有用：它证明了 RBJ 系数是对的）

EzEQ 不发这些，但把它们量清楚是必要的 —— 否则无法确认"我算的系数"和"Equalizer APO 认的系数"是同一套。

| 形式 | 最大带偏差 | 判定 |
|---|---|---|
| `PK Fc 1000 Hz Gain 12 dB Q 1` | **0.021 dB** | ✓ 与 RBJ 完全一致 |
| `PK Fc 1000 Hz Gain -12 dB Q 4` | 0.326 dB | ✓（深谷 1 kHz 处 0.302，属测量极限） |
| `HP Fc 1000 Hz Q 2.0` | 0.128 dB | ✓ **`HP` 认 Q**，与 RBJ 二阶一致 |
| `HP Fc 1000 Hz Q 0.5` | 0.126 dB | ✓ |
| `HP Fc 1000 Hz`（无 Q） | 0.112 dB | ✓ 等价于 Q=0.707 |
| `HP Fc 1000 Hz` 当成**一阶** | 2.754 dB ✗ | **⇒ 没有一阶 LP/HP** |
| `LP Fc 5000 Hz Q 0.707` | 见下 | ✓（18 kHz 处 −34.059 对 −34.118） |
| `LS Fc 60 Hz Gain 6 dB`（无 Q） | **0.182 dB** | ✓ RBJ 二阶搁架 |
| `HS Fc 8000 Hz Gain 6 dB`（无 Q） | **0.157 dB** | ✓ |
| `LS 6dB` / `HS 6dB` | 2.902 dB | ✗ 不是 RBJ 搁架（见第三节） |
| `LS` 带 `Q` | 0.998 dB | ✗ Q 改变了响应性质（见第三节） |

### 实现侧证据：所有内建类型都是双二阶

从 `EqualizerAPO.dll`（647680 B）的 RTTI 类名读出完整的滤波器工厂清单：

```
BiQuadFilterFactory        ← 唯一的双二阶工厂
ChannelFilterFactory  ConvolutionFilterFactory  CopyFilterFactory
DelayFilterFactory    DeviceFilterFactory       ExpressionFilterFactory
GraphicEQFilterFactory IfFilterFactory          IIRFilterFactory
IncludeFilterFactory  LoudnessCorrectionFilterFactory
PreampFilterFactory   StageFilterFactory        VSTPluginFilterFactory
```

**没有任何一阶滤波器类。** 这与实测吻合：不带 Q 的 `LP`/`HP` 就是二阶 Butterworth。`demo.txt` 也印证了这个结构 —— 带 Q 的写法是独立的 `LPQ`/`HPQ`。

## 三、内建类型的三个坑（EzEQ 靠 `IIR` 绕开，但值得记录）

### 坑 1：搁架滤波器一旦带 `Q`，就不再是 RBJ 搁架

对 `+6 dB @ 2000 Hz` 的搁架，**`Fc` 处的增益**：

| 写法 | Fc 处实测 |
|---|---|
| `LS`（无 Q） | 3.017 dB |
| `LS Q 0.707` | 3.991 dB |
| `LS Q 2.0` | 4.101 dB |
| `LS Q 0.5` | 3.988 dB |
| `LS 6dB Q 0.707` | 3.989 dB |

RBJ 二阶搁架在 `Fc` 处的增益**恒等于半个搁架量**（此处 3.000 dB），**与 Q 无关**。实测的 ~3.99 dB 说明带 Q 的 `LS` 不是 RBJ 搁架 —— **任何 Q 都补不出这个差**，所以不是 Q 的重映射问题。

### 坑 2：`LS 6dB` / `HS 6dB` 不是常规一阶搁架

实测 `LS 6dB Fc 200 Hz Gain -9 dB`：

```
 freq     实测      我的1阶    几何均值   RBJ 2阶
 100    -8.172    -5.220     -7.054    -8.390
 200    -6.502    -2.496     -4.500    -4.500   ← Fc 处
 400    -3.779    -0.834     -1.945    -0.609
```

有效拐点在 `Fc` 的约 **1.65 倍**处，斜率也比 6 dB/oct 平缓。**⇒ EzEQ 不使用它。**

**这里踩过一个坑：** 第一版一阶搁架模型照抄了 RBJ 二阶的 `A = 10^(gain/40)`，而一阶只有一个极点/零点，直流增益是 `A` 而不是 `A²`，于是整个搁架矮了 3 dB（`±6 dB` 实测 6.000、模型 3.000）。**不要凭公式猜，用 `tools/_fit_shelf.py` 把候选原型和实测曲线逐点摊开比。**

**还有一个更隐蔽的教训：** 这个错误第一次没被发现，因为最初用**线性扫频**验证时扫频起点在 659 Hz，而低搁架的信息全在 `Fc` 以下 —— **测试激励的覆盖范围决定了它能发现什么错误。** 换成粉噪（20 Hz 起）后立刻暴露。

### 坑 3：`NO` 不带 Q，且没有 `BP`

`demo.txt` 里 `Filter 13: ON NO Fc 800 Hz` 没有 Q，而完整类型表里**没有 `BP`**。所以 EzEQ 的 Notch / BandPass 若要做，需要另找形式（或直接由 `IIR` 系数下发 —— 这已经是通的）。

## 四、其他已确认可用的命令

- `Preamp: -6 dB` —— 多行相加。
- `Include: <相对路径>` —— 相对 config 目录解析。**EzEQ 的接入方式就靠这一行。**
- `Device: <名字>; <名字2>` —— 之后所有行只作用于匹配设备。**够 EzEQ 做设备覆盖，也够离线测试隔离**（`Benchmark.exe` 自报设备名 `Benchmark`、连接名 `File output`）。
- `#` 注释。`Channel: L R` 限定声道。`GraphicEQ:` 一串频点。
- 解析+生效耗时实测 **5.65–6.13 ms**，变化范围就是多次运行的抖动。

## 五、验证怎么跑

```
powershell -File tools\verify_all.ps1                                          # 全部三层，写一份日志
powershell -File tools\verify_all.ps1 -SkipBuild                               # 只跑验证
powershell -File tools\run_transfer_test.ps1                                   # 默认那组
powershell -File tools\run_transfer_test.ps1 -Filters 'Filter: ON PK Fc 200 Hz Gain 8 dB Q 3'
powershell -File tools\run_transfer_test.ps1 -FilterFile my.txt                # 多行/Eval
python tools\ab_transfer.py dry_ref.wav wetA.wav wetB.wav                      # A/B 两次渲染
python tools\diag_transfer.py expect.csv 2600 3400                             # 逐点摊开实测 vs 期望
```

`verify_all.ps1` 跑 `ez_verify`（设计层，104 项，零 SDK 不碰音频）和发射矩阵（执行层，经真实 Equalizer APO 渲染），**两层回答不同的问题、互不蕴含**，日志落在 `LOG\verify-all-<时间戳>.log`。

### 发射矩阵的基准为什么是「UI 画的曲线」，而不是从发出的文本建模

后者是**自指检查** —— 系数顺序写反了它会欣然同意自己。`ez_emit` 因此同时输出配置**和**由同一组系数经 `Biquad::magDb()` 算出的曲线（`--expect`），比对的是**音频 vs 图画**。这是唯一能抓到"系数含义搞反"这类安静错误的做法。

**比对的两侧必须经过完全相同的处理。** 诊断脚本曾把期望曲线直接插值（未做带平均），而实测侧做了 1/12 倍频程平均 —— 深陷波里这两者差 13 dB，看起来像一个巨大的发射器错误。差这一步，误差就从 1 dB 变成 13 dB，而且方向看起来很合理。

它备份 `config.txt` → 渲染 → **在 `finally` 里逐字节还原** → 比对。滤波器清单**只从 `-Filters` / `-FilterFile` 来**（早期版本在 Python 里硬编码了一份，等于渲染一套、验证另一套，报出过 33 dB 的假失败）。

**需要多行（`Eval:` + `IIR`）或含反引号/括号时，必须用 `-FilterFile`。** `powershell -File` **无法传递数组** —— 它把 `-Filters` 后面的每个元素当成独立 token 重新绑定到下一个参数，于是 `Eval:` 行会被塞给 `-Seconds` 并报类型转换错。这是踩过的坑，不是理论问题。

判定用 1/12 倍频程带平均，并排除两类不可信频段（都明写 `excluded`，从不静默跳过）：

- **激励本身没能量的。**
- **信号被压到 35 dB 以下的。** 判据是**实际到达分析器的电平** `wet = dry + H`，不是滤波器自身增益 —— Q=4 陷波在带平均下只读到 −25 dB，按 `H` 判的阈值永不触发，那个洞就会被拿去判定。阈值取自实测污染起点：同一陷波扫过去，偏差只跟随湿信号电平（−34.8 dB 处 +0.09，−35.2 处 +0.15，−38.6 处 +0.98，−47.0 处 +1.21），与滤波器参数无关。**这不隐藏真错误**：低通在 −34 dB 处实测仍准确到 0.06 dB。

**激励时长默认 6 秒，这是分析分辨率而非速度参数。** 2 秒窗口下 `df = 0.5 Hz`，而 30 Hz 处的 1/12 倍频程带宽只有 **0.87 Hz —— 不到 2 个 FFT bin**，带平均在那里没有意义，造成每组滤波器都出现的 30 Hz +0.25 dB 假象，加了低切后涨到 +0.76。给更多数据（而不是少判几段）把它消掉了。

对于无法在本侧建模的发射形式，用 `ab_transfer.py` 比两次渲染 —— **这比任何模型都强，它比的是音频通路真实做过的事。**

**激励：**默认粉噪（`tools/make_stimulus.py`，等能量每倍频程）。`Benchmark` 内建的是**线性扫频**，每赫兹停留时间相等，低频单个 bin 没能量 —— 实测可用下限只有 659 Hz，低频滤波器根本验不了。粉噪把它拉到 20 Hz。
**激励：**默认粉噪（`tools/make_stimulus.py`，等能量每倍频程）。`Benchmark` 内建的是**线性扫频**，每赫兹停留时间相等，低频单个 bin 没能量 —— 实测可用下限只有 659 Hz，低频滤波器根本验不了。粉噪把它拉到 20 Hz。
