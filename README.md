# EzEQ

[下载 / Download](https://github.com/pNew666/EzEQ/releases/latest) · [中文](#中文) · [English](#english) · [更新日志 / Changelog](CHANGELOG.md)

**0.3.0 · Windows 10/11 x64 · [Equalizer APO](https://sourceforge.net/projects/equalizerapo/) 1.4.x**

直接拖动曲线调整系统声音，在播放中切换三组 EQ。<br>
Drag the curve to shape system audio and compare three EQ settings during playback.

![EzEQ curve editor](docs/screenshot.png)

## 中文

EzEQ 把曲线写入 Equalizer APO，由所选播放设备的音频链执行滤波。支持 24 个点、8 种滤波器、动态 EQ、实时频谱和便携预设。完整模式用于调音，沉浸模式收起参数面板，极简模式只留控制栏并暂停频谱采集。

**首次使用**　安装 Equalizer APO 并勾选播放设备。下载 Release 中的 Win64 ZIP，完整解压到可写目录，运行 `install.cmd`，再启动 `EzEQ.exe`。请将动态 EQ 插件 `EzDynVST.dll` 保留在程序旁。

**覆盖升级**　退出 EzEQ，将 ZIP 解压到原目录并覆盖同名文件。原有配置、槽位和预设会保留。要移除集成并保留数据，可运行 `uninstall.cmd /keepdata`。

**快捷键**　点击右下角 **Shortcuts** 或按 F1。点击键位后按下新组合，选择 **Save** 保存。可清除、单项复位或全部复位。只有切槽键支持后台生效。出现红色感叹号时，请更换冲突的键位或关闭 **GLOBAL**。

## English

EzEQ writes your curve to Equalizer APO, which processes audio on the selected playback device. Use up to 24 points, eight filter shapes, dynamic EQ, a live spectrum and portable presets. Full view shows all controls. Immersive hides the band panel. Minimal keeps the control bar and stops spectrum capture.

**First run**　Install Equalizer APO and select your playback device. Extract the entire Win64 ZIP from Releases to a writable folder. Run `install.cmd`, then start `EzEQ.exe`. Keep `EzDynVST.dll` beside the app for dynamic EQ.

**Upgrade**　Quit EzEQ and extract the ZIP over the existing folder. Settings, slots and presets stay in place. To remove the integration while keeping your data, run `uninstall.cmd /keepdata`.

**Shortcuts**　Click **Shortcuts** at the bottom right or press F1. Click a binding, press the new combination and choose **Save**. Clear or reset individual keys, or reset all. Only slot keys work in the background. A red exclamation mark indicates a registration conflict. Rebind the key or turn off **GLOBAL**.

## 默认操作 / Default controls

![快捷键设置 / Shortcut settings](docs/shortcuts.png)

| 按键 / Key | 中文 | English |
|---|---|---|
| Ctrl+Alt+1 / 2 / 3 | 切换 A / B / C，默认支持后台及最小化 | Switch slots, including when minimized by default |
| Shift + click · Ctrl+A | 多选 · 全选 | Toggle selection · Select all |
| Ctrl+C · Ctrl+V | 程序内复制、跨槽粘贴 | Copy and paste points across slots within EzEQ |
| Ctrl+Z | 撤销编辑或切槽，最多 64 步 | Undo edits or slot changes, up to 64 steps |
| Delete · Tab | 删除选中点 · 下一点 | Delete selection · Next point |
| ← → · ↑ ↓ | 调频率 · 调增益 | Adjust frequency · Adjust gain |
| Ctrl + click | 开关动态 EQ | Toggle dynamic EQ |

粘贴保留原频率和动态参数，同频点会叠加。总数超过 24 时整批取消。<br>
Paste preserves frequencies and dynamic settings. Points at the same frequency stack. A paste that would exceed 24 points is skipped in full.

## 开发与许可 / Development and license

[构建与测试 / Build](docs/BUILDING.md) · [架构 / Architecture](docs/ARCHITECTURE.md) · [滤波器 / Filters](docs/FILTER-GRAMMAR.md)

感谢 / Thanks to Equalizer APO and Robert Bristow-Johnson’s Audio EQ Cookbook. 界面与交互参考 / Design references include TDR Nova, FabFilter Pro-Q and EQuart.

Copyright © 2026 pNew666 · [GPL-3.0-or-later](LICENSE) · 不提供担保 / Distributed without warranty.
