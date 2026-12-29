# EzEQ

[下载 / Download](https://github.com/pNew666/EzEQ/releases/latest) · [中文](#中文) · [English](#english) · [更新日志 / Changelog](CHANGELOG.md)

**0.3.1 · Windows 10/11 x64 · [Equalizer APO](https://sourceforge.net/projects/equalizerapo/) 1.4.x**

直接拖动曲线调整系统声音，在播放中切换三组 EQ。<br>
Drag the curve to shape system audio and compare three EQ settings during playback.

![EzEQ curve editor](docs/screenshot.png)

*主界面使用模拟频谱展示配色。The editor is shown with simulated spectrum data.*

## 中文

EzEQ 把曲线写入 Equalizer APO，由所选播放设备的音频链执行滤波。支持 24 个点、8 种滤波器、动态 EQ、实时频谱和便携预设。完整模式用于调音，沉浸模式收起参数面板，极简模式只留控制栏并暂停频谱采集。

**首次使用**　安装 Equalizer APO 并勾选播放设备。下载 Release 中的 Win64 ZIP，完整解压到可写目录，运行 `install.cmd`，再启动 `EzEQ.exe`。请将动态 EQ 插件 `EzDynVST.dll` 保留在程序旁。

**覆盖升级**　退出 EzEQ，将 ZIP 解压到原目录并覆盖同名文件。原有配置、槽位和预设会保留。要移除集成并保留数据，可运行 `uninstall.cmd /keepdata`。

**旋钮与缩放**　单击旋钮下的数值，直接输入频率、增益或 Q，例如 `1.25k` 或 `-3 dB`。Enter 确认，Tab 切换，Esc 取消。按 F1 打开 **Settings → Theme**，选择三套配色和 85% 到 200% 六档缩放，点击 Save 应用。

**预设**　修改 Factory 预设后按 Save 会打开另存为。升级后从 Saved 重新选中自定义预设，即可保存或删除。早期预设只在保存时升级文件格式。删除保留当前曲线，Ctrl+Z 无法恢复文件。

**快捷键**　在 **Settings → Shortcuts** 中管理键位。点击键位后按下新组合，选择 **Save** 保存。可清除、单项复位或全部复位。只有切槽键支持后台生效。出现红色感叹号时，请更换冲突的键位或关闭 **GLOBAL**。

## English

EzEQ writes your curve to Equalizer APO, which processes audio on the selected playback device. Use up to 24 points, eight filter shapes, dynamic EQ, a live spectrum and portable presets. Full view shows all controls. Immersive hides the band panel. Minimal keeps the control bar and stops spectrum capture.

**First run**　Install Equalizer APO and select your playback device. Extract the entire Win64 ZIP from Releases to a writable folder. Run `install.cmd`, then start `EzEQ.exe`. Keep `EzDynVST.dll` beside the app for dynamic EQ.

**Upgrade**　Quit EzEQ and extract the ZIP over the existing folder. Settings, slots and presets stay in place. To remove the integration while keeping your data, run `uninstall.cmd /keepdata`.

**Knobs and scaling**　Click a readout and type a frequency, gain or Q value such as `1.25k` or `-3 dB`. Enter applies, Tab moves between fields and Esc cancels. Press F1 for **Settings → Theme**. Preview three palettes, choose one of six sizes from 85% to 200% and click Save.

**Presets**　Save opens Save As for Factory curves. After upgrading, reselect a custom file under Saved to update or delete it. Early presets are converted on disk only when saved. Delete keeps the current sound. Ctrl+Z cannot restore a deleted file.

**Shortcuts**　Open **Settings → Shortcuts**. Click a binding, press the new combination and choose **Save**. Clear or reset individual keys, or reset all. Only slot keys work in the background. A red exclamation mark indicates a registration conflict. Rebind the key or turn off **GLOBAL**.

## 默认操作 / Default controls

| 主题与缩放 / Theme and scale | 快捷键 / Shortcuts |
|---|---|
| ![Theme](docs/theme.png) | ![Shortcuts](docs/shortcuts.png) |

| 按键 / Key | 中文 | English |
|---|---|---|
| Ctrl+Alt+1 / 2 / 3 | 切换 A / B / C，默认支持后台及最小化 | Switch slots, including when minimized by default |
| Shift + click · Ctrl+A | 多选 · 全选 | Toggle selection · Select all |
| Ctrl+C · Ctrl+V | 程序内复制、跨槽粘贴 | Copy and paste points across slots within EzEQ |
| Ctrl+Z | 撤销编辑或切槽，最多 64 步 | Undo edits or slot changes, up to 64 steps |
| Ctrl+Y | 重做上次撤销的编辑 | Redo the last undone edit |
| Delete · Tab | 删除选中点 · 下一点 | Delete selection · Next point |
| ← → · ↑ ↓ | 调频率 · 调增益 | Adjust frequency · Adjust gain |
| Ctrl + click | 开关动态 EQ | Toggle dynamic EQ |

粘贴保留原频率和动态参数，同频点会叠加。总数超过 24 时整批取消。<br>
Paste preserves frequencies and dynamic settings. Points at the same frequency stack. A paste that would exceed 24 points is skipped in full.

## 压缩包内容 / ZIP contents

| 文件 / File | 用途 / Purpose |
|---|---|
| `EzEQ.exe` · `EzDynVST.dll` | 主程序和动态 EQ 插件 / Application and dynamic EQ plugin |
| `install.cmd` · `uninstall.cmd` · `tools/ezeq_setup.ps1` | 安装与移除集成 / Set up or remove APO integration |
| `README.txt` · `LICENSE.txt` | 使用说明和许可 / Instructions and license |

## 开发与许可 / Development and license

[构建与测试 / Build](docs/BUILDING.md) · [架构 / Architecture](docs/ARCHITECTURE.md) · [滤波器 / Filters](docs/FILTER-GRAMMAR.md)

感谢 / Thanks to Equalizer APO and Robert Bristow-Johnson’s Audio EQ Cookbook. 界面与交互参考 / Design references include TDR Nova, FabFilter Pro-Q and EQuart.

Copyright © 2026 pNew666 · [GPL-3.0-or-later](LICENSE) · 不提供担保 / Distributed without warranty.
