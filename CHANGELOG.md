# Changelog

## 0.3.1 — 2026-12-29

### 中文

- **三套主题和六档缩放**　按 F1 打开 Settings，在 Theme 页预览经典琥珀、冰青和暮紫。UI SCALE 提供 85% 到 200% 六档大小。实时频谱、峰值线和曲线跟随主题换色，窗口较小时控件自动缩小。
- **旋钮下直接输入**　单击 FREQ、GAIN 或 Q 下方的读数，输入 `1.25k`、`-2.5 dB` 或 `1.4`。Enter 确认，Tab 切换，Esc 取消。调节面板浮在图表下部，沉浸模式可查看完整曲线。Ctrl+Y 可重做。
- **更安全的预设操作**　修复部分旧版静态预设能看到却无法载入、自定义预设无法删除的问题。Factory 只读，按 Save 会打开 Save As，填写副本名后保存。删除或替换自定义文件前显示文件名，默认取消。删除后保留当前声音。
- **峰值提示**　页脚按静态 EQ 曲线和 Output 的合计增益提示削波风险。

**覆盖升级**　退出 EzEQ，将 `EzEQ-0.3.1-win64.zip` 完整解压到原目录并覆盖同名文件，无需卸载。原有配置、A/B/C 槽位和预设保留。升级后如需直接保存或删除，请先从 Saved 重新选中对应文件。载入旧预设不会改写原文件。想保留旧格式，请用 Save As 另存新名称。

### English

- **Three themes and six UI sizes**　Press F1 and open Settings → Theme to preview Classic Amber, Arctic Tide and Orchid Dusk. The spectrum, peak trace and EQ curve follow the palette. Choose a size from 85% to 200%. Controls shrink to fit smaller windows.
- **Type values below the knobs**　Click the FREQ, GAIN or Q readout and type `1.25k`, `-2.5 dB` or `1.4`. Enter applies the value, Tab moves to the next field and Esc cancels. The panel floats over the lower graph. Immersive view reveals the full curve. Ctrl+Y redoes an edit.
- **Preset fixes**　Early static presets load again. Delete now removes the selected custom file and keeps the current sound. Factory presets are read-only. Save opens Save As for a copy. Delete and Replace show the target filename and default to Cancel.
- **Peak warning**　The footer accounts for Output when estimating the peak gain of the static EQ curve.

**Upgrade**　Quit EzEQ and extract the entire `EzEQ-0.3.1-win64.zip` over the existing folder. Settings, slots and presets stay in place. After upgrading, reselect a file under Saved once to enable direct Save and Delete. Opening an early preset leaves its file untouched. Use Save As with a new name to keep the old format.

## 0.3.0 — 2026-12-14

### 中文

- 右下角 **Shortcuts** 或 F1 打开快捷键设置，支持改键、清除、单项和全部复位。默认 Ctrl+Alt+1 / 2 / 3 切换 A / B / C，失焦或最小化时也生效。关闭 GLOBAL 可限制在窗口内使用。
- Shift+单击多选，Ctrl+A 全选，Ctrl+C / V 跨槽复制粘贴，Delete 批量删除。Ctrl+Z 可撤销 64 步，一次拖动算一步。
- 修复部分设备停播断包后频谱停留或突然消失的问题。优化连续微调增益时的界面刷新。

**覆盖升级**　退出 EzEQ，把 `EzEQ-0.3.0-win64.zip` 解压到原目录并覆盖同名文件。保留原有配置、槽位和预设，无需卸载。

### English

- Open **Shortcuts** at the bottom right or press F1 to rebind, clear or reset keys. Ctrl+Alt+1 / 2 / 3 switch A / B / C even when minimized. Turn off GLOBAL for local use.
- Shift-click to select multiple points, Ctrl+A to select all, Ctrl+C / V to copy across slots and Delete to remove a group. Ctrl+Z undoes up to 64 steps. Each drag counts once.
- The spectrum fades when playback packets stop. Repeated gain adjustments skip unnecessary layout work.

**Upgrade**　Quit EzEQ and extract `EzEQ-0.3.0-win64.zip` over the existing folder. Settings, slots and presets stay in place. No uninstall is needed.

## 0.2.9 — 2026-12-09

One defect fix that only shows on some machines, three views of the window, a bypass
switch and a pinned window. The cost of an untouched window is unchanged from 0.2.8: on
the same six-point, three-dynamic-band curve both builds measure in the same 1-2% of one
core, and the spread between repeated runs of one build is wider than any difference
between the two.

- **The spectrum now clears when playback stops, on the machines where it did not.**
  The analyser decides "nothing is playing" from the audio it has just read, but the
  analysis pass keeps one window of history so the frame rate does not drop, and the
  "is there a whole window?" test was therefore true from the first analysis onwards.
  A device that stops delivering packets - a laptop codec that idles its loopback, a
  USB DAC that suspends, a Bluetooth headset that parks the link when playback pauses -
  had that same window re-analysed every frame: the stale samples still looked like
  music, the picture stayed, and nothing ever cleared it. The test is now "did new
  samples arrive", and when they do not the picture falls back to empty on the clock
  rather than waiting for audio that may never come. A capture stream whose device
  goes away is reopened instead of being left dead.
- **Three views: full, immersive, minimal.** Three buttons in the control bar, right of
  the bypass switch and left of the preset dropdown; the live one is lit and hovering
  explains it. Immersive hides the
  floating band panel and the dynamic EQ panel beside it. Minimal keeps only the
  control bar - no plot, no spectrum - and stops the loopback capture, which makes it
  the cheapest state this program has: measured 0.03-0.23% of one core against 1-2%
  for the full view, with half the private memory (15.3 MB to 7.3 MB) and fewer handles
  and GDI objects. Immersive is the same order as full (re-measured medians of three
  runs each: 1.67% against 1.71%, a 0.04-point difference inside full's own 1.37-3.12
  spread): the panel is two cached blits plus one small strip, about 50-100 us of a
  ~3.5 ms frame, so hiding it saves drawing and not capture. The view is a preference
  kept in `EzEQ.ini`; it does not travel with a preset.
- **A bypass switch that removes the layer, not just the curve.** The emitter used to
  test `bypass` after it had already written the `Device:` and `Preamp:` lines, so a
  bypassed chain still carried the output trim and still scoped whatever followed it in
  the file - a layer that was half there. Bypass now writes the comment header and
  nothing else: no filters, no plugin line, no trim, no device scope. Measured on the
  emitter: a bypassed state with a -3 dB trim and a device pattern emits comments only,
  byte-identical to the same chain with a 0 dB trim.
  Bypass is a property of the layer rather than of a curve, so it survives a slot switch
  and a preset load (one invariant, in `adoptState`), it is written into all three slots
  so the stored state cannot disagree with itself, and it is stripped from a preset when
  one is saved.
  The switch sits in the control bar; its word lights while bypass is on, and its knob is
  the live indicator - green when EzEQ is in the audio path, red when it is not. That is
  the same verdict the footer's diagnostics use (one `apoAudible()`), and the knob
  replaced the footer's "LIVE - Equalizer APO" line rather than duplicating it.
- **Clicking the wordmark pins the window above every other window.** The wordmark is the
  one piece of the header that is always there, including in the minimal view, and it is
  not drawn as a button: it lights amber while the window is pinned. The pin is a window
  preference kept in `EzEQ.ini`, and a pinned window pins its own dropdown list and its
  Save As box with it - a topmost owner otherwise hides both.
- **The window can no longer be narrower than the header can draw.** The three view
  buttons took 126 px out of the header's left cluster, and the bypass switch another
  84 px plus its gap, all of it straight out of the A/B/C tabs: at the old 660 px floor
  each tab was 33 px, and at 700 px it was 18 px, both against a declared minimum of 40.
  The floor is now 780 px, recomputed from the header geometry, where each tab is 44 px.

## 0.2.8 — 2026-12-04

Four fixes on one path: dragging. Nothing else changed, and the cost of an idle or
playing window is the same as 0.2.7 (measured: 0.24% of one core silent, median 7.34%
vs 7.58% while playing the same six-point/three-dynamic-band curve).

- **The spectrum and the audio now follow a drag.** Windows delivers `WM_TIMER` only
  when nothing else is waiting, and a drag always has a frame pending, so during a drag
  the timer was never delivered at all: zero analyser frames and zero config writes for
  the whole gesture (measured 0/0/0 over a 2 s drag at 1919x1058). While the pointer
  holds something the tick is now driven by the drag's own mouse messages; the rest of
  the time it is the same adaptive timer as before (10/33/100/250 ms) - one function,
  two callers.
- **Dragging a dynamic band no longer switches its dynamics off.** The meters were
  re-attached to their bands on every tick by matching the band's frequency, and a drag
  changes that frequency on every mouse move, so the band's envelope and its two-second
  self-reference were thrown away 30-60 times a second. It now re-attaches only when the
  band array is actually re-ordered (`structureRev`), so a dragged dynamic band keeps
  tracking: same 40 s drag, offset 0.00 dB / disengaged throughout before, 8.63-9.13 dB /
  engaged throughout after.
- **A hard drag no longer leaves the drawn curve behind the point.** The meter update
  declared the cached curve layer current even though the drag had just changed the
  model, so the paint skipped rebuilding it. The layer may now only be re-validated
  while nothing has invalidated it since it was built (`curveBuilt == curveDropped`):
  a stale-trust counter went from 31 frames to 0 over the same drag.
- **A point wins over a dynamic band's range handle where the hit areas overlap.** The
  handle sits 16 px right of the point with the same 11 px radius, and was tested first,
  so pressing 5-11 px right of a dynamic point started a range drag - the point did not
  follow and the range moved instead. Pressing +8 px now grabs the point.
## 0.2.7 — 2026-12-03

- **Hold to listen**: the headphone button under the X appends a solo section to the
  playing APO chain on press and writes the normal chain back on release; the plot shades
  the band's −3 dB edges. Measured 15 ms to appear / 17 ms to restore.
- **Band-shading pollution fix**: the hold strip was being blended onto its own previous
  frame in the spectrum patch; each mark now restores the pixels it is about to cover.
- **Knob columns 132 → 112 px**: the Q hit box no longer reaches under the headphone
  button.
- **Package completeness**: `EzDynVST.dll` is included; a missing file refuses the package;
  the overwrite-upgrade gate asserts the DLL appears after upgrading from 0.2.6.
- **Dynamic EQ completion (same-version repack)**: one `Engine` per VST instance (three
  dynamic bands no longer run the last band three times); dynamic bands apply their resting
  `gainDb` as a static IIR; old absolute thresholds are rebased on preset load; the prime
  seed uses the ballistic envelope, removing the 0.93 dB steady-tone startup dip.
- **Release single instance**: `Local\EzEQ.SingleInstance`; a second copy brings the
  existing window forward and exits. `--multi` is the development escape hatch.

## 0.2.6 — 2026-12-03

- **Selected-point ring fix**: the pale ring around a selected node was blended onto its
  own previous copy in the spectrum patch, becoming a solid bright donut; each mark now
  restores its own footprint before drawing. Same for the curve edge and live dot.
- **Spectrum-off cost**: with the picture hidden, every meter tick repainted the whole
  curve rectangle (13.4% of a core); it now invalidates only the band's `liveSpan` (2.4%).

## 0.2.5 — 2026-12-01

- **Performance release**: 20% → ~1% of one core with music + spectrum; idle 28% → 0.3%.
  The floating plate's slide no longer runs forever when the remaining distance truncates
  to zero; the spectrum has its own 30 Hz clock; spectrum frames touching the plate repaint
  only the overlap; the timer is state-adaptive (10/33/100/250 ms).
- **Interface**: narrower knob columns, wheel follows the pointer.

## 0.2.0–0.2.4

- A/B/C slots persisted in `EzEQ.state`; portable `presets\<name>.fzeq`; window geometry
  memory; wheel-follows-pointer; shape and slope as separate dropdowns; 96 dB/oct steep
  bell; whole UI self-drawn (no child controls); Q range 0.025–40; icon and version
  resources embedded in the PE.

## 0.1.0 — 2026-10-14

- First portable package: EzEQ writes Equalizer APO's `EzEQ.txt`; `ezeq_setup.ps1`
  install/uninstall is idempotent and restores `config.txt` byte-for-byte; raw-IIR emitter
  and the zero-SDK DSP self-test.
