EzEQ
====

A real-time, draggable equaliser curve, as a friendlier front end for
Equalizer APO.

This is version 0.3.1. The version is printed in the window, under the EzEQ name
in the top left, and it is also in the executable's own properties (right-click
EzEQ.exe, Properties, Details), so you can tell which build is actually running -
including after an upgrade that was supposed to overwrite the old one.

License: GNU GPL v3 or later. The full text is in LICENSE.txt. The corresponding
source code is https://github.com/pNew666/EzEQ. Copyright (C) 2026 pNew666.

Upgrading from 0.3.0? Exit EzEQ and extract the entire ZIP over the
existing folder. Keep your EzEQ.state, EzEQ.ini and presets. If the DLL
is locked, reboot and finish copying before launching EzEQ again.

New in 0.3.1
    * Press F1 or click Settings. The Theme page previews Classic Amber
      (default), Arctic Tide and Orchid Dusk. Choose a palette, use the
      UI SCALE dropdown and click Save. Ctrl+Tab switches pages. Cancel
      discards changes on both pages.
      Six sizes are available from 85% to 200%. The default is 100%. If
      controls would be clipped, they shrink to fit. Enlarge the window to
      restore your preferred scale. Settings are stored in EzEQ.ini.
    * The Theme cards preview the spectrum and EQ curve together. The
      brighter edge follows the live spectrum. A fainter line marks held
      peaks. Theme changes leave the sound and analysis settings alone.
    * Factory presets are read-only. Save opens Save As and suggests a
      copy name. All Factory names are reserved, including case variants.
    * Early static .fzeq presets load again. Opening a preset leaves the
      file untouched. Save updates it to the current format. Use Save As
      with a new name to keep a copy for older versions.
    * The peak warning now includes Output. Lowering Output to offset a
      boost clears the warning. This is an estimate from the static EQ
      curve, independent of the level of the audio being played.
    * Click the number below FREQ, GAIN or Q. Try 1250, 1.25k or 1.25 kHz
      for frequency, -2.25 dB for gain, and 1.4 for Q. A decimal comma works
      too. Bare frequencies use Hz. The ranges are 20 to 20000 Hz, -20 to
      +20 dB and Q 0.025 to 40.
    * Enter applies an edit. Tab and Shift+Tab apply and change fields.
      Esc cancels. Leaving a field applies valid text and discards invalid
      text. Each change can be undone with Ctrl+Z after leaving the field.
    * The dials float over the lower graph and follow the selected point.
      Close the panel or use Immersive to see the full graph. The axes stay
      fixed. The gain arc starts at 0 dB.
    * Ctrl+Y redoes a change after Ctrl+Z. Editing the curve again clears
      the remaining redo steps. If Ctrl+Y already has a custom binding,
      that binding is kept. Assign a key to Redo in Settings > Shortcuts.

Keyboard shortcuts introduced in 0.3.0
    * Open Settings > Shortcuts to rebind or reset keys.
      Ctrl+Alt+1/2/3 switch slots A/B/C even when minimised. Disable GLOBAL
      for local use or change the binding if another app owns the key.
    * Shift-click points to select a group, Ctrl+A to select all. Ctrl+C
      and Ctrl+V copy points between slots within EzEQ. Pasting preserves
      frequencies and can stack points. Groups exceeding 24 total are skipped.
    * Ctrl+Z undoes up to 64 curve edits in this session. A drag is one edit.
    * The spectrum now fades when the playback device stops sending packets.

0.2.9 fixes the spectrum not clearing when playback stops on some machines, adds
three views of the window, a bypass switch, and a pin for the window itself.

    * Pausing or stopping playback left the last spectrum frame on screen
      forever on some laptops. The analyser decides "nothing is playing" from the
      audio it has just read, but it was re-reading the SAME window of samples
      every frame when the device stopped delivering packets - a laptop codec
      that idles its loopback, a USB DAC that suspends, a Bluetooth headset that
      parks the link - so the stale window kept looking like music. It now only
      analyses when new samples have actually arrived, and the picture falls
      back to empty on the clock instead of waiting for audio that may never
      come. A stream whose device goes away is also reopened instead of being
      left dead.
    * Three view buttons sit in the control bar, right of the bypass switch and
      left of the preset dropdown. Full shows everything. Immersive hides the
      floating band panel and the dynamic EQ panel beside it. Minimal keeps only
      the control bar: no plot, no spectrum, and the audio capture is stopped,
      which makes it the cheapest state this program has (measured 0.03-0.23% of
      one core against 1-2% for the full view, and half the memory). The live
      view is lit; hovering a button explains it. The view is remembered in
      EzEQ.ini and does not travel with a preset.
    * A BYPASS switch sits in the control bar, left of the three view buttons.
      Clicking it takes the whole of EzEQ out of the audio path: the config file
      is rewritten with nothing but comments - no filter lines, no output trim,
      no plugin line, not even the device line - so what plays is the chain as
      if EzEQ were not installed. The word lights while bypass is on. The round
      knob is not the bypass state: it is the live indicator, green when EzEQ is
      in the audio path and red when it is not. Bypass belongs to the layer
      rather than to a curve, so switching A/B/C does not change it and it is
      never written into a preset.
    * Clicking the EzEQ name at the top left pins the window above every other
      window; the name lights while it is pinned. The window's own dropdown list
      and its Save As box are pinned with it, so neither ends up hidden behind
      the window that is above everything. The pin is remembered in EzEQ.ini
      next to the window size.

0.2.8 fixes four things about dragging, all of them reported from use:

    * Dragging a point used to freeze the spectrum and stop the audio following.
      Windows delivers WM_TIMER only when nothing else is waiting, and a drag
      always has a frame pending, so during a drag the timer was never delivered
      at all: no analyser frame and no config write for the whole gesture. The
      tick is now driven by the drag's own mouse messages while the button is
      held, and by the timer the rest of the time - one function, two callers.
    * Dragging a dynamic band used to switch its dynamics off. The meters were
      re-attached to their bands on every tick by matching the band's frequency,
      and a drag changes that frequency on every mouse move, so the band's
      envelope and its two-second reference were thrown away 30-60 times a
      second. It now re-attaches only when the band array is actually re-ordered,
      so a dynamic band tracks continuously while you drag it.
    * Dragging hard used to leave the drawn curve behind the point: a meter tick
      could declare the cached curve layer current even though the drag had just
      changed the model. The layer can now only be re-validated while nothing has
      invalidated it since it was built.
    * A point now wins over a dynamic band's range handle where their hit areas
      overlap. Pressing just right of a dynamic point used to start a range drag,
      so the point did not follow and the range moved instead.

0.2.7 adds hold-to-listen, fixes the shading that made a soloed band look like a
solid gold column, and makes this package complete.
  * Hold the headphone button under the X to hear the selected band alone: on the
    press, one section is appended to the same Equalizer APO chain (a band pass at
    the band's own Q for a bell, a 0.707 low/high pass for a shelf or a cut, none
    for a tilt), and on the release the playing config is written back. The plot
    shades the band's -3 dB edges while it is held. Both writes are one atomic
    config write; measured at 15 ms to appear and 17 ms to restore.
  * The shading itself was being blended onto its own previous copy wherever the
    spectrum patch had repainted, so the -3 dB edges filled in to the band's full
    colour after a second or two. Like the ring fix in 0.2.6, the shade now
    restores the pixels it is about to cover first.
  * The three main knobs are slightly closer together (112 px columns instead of
    132). At the old spacing the Q knob's hit box reached under the headphone
    button, so reaching for the button could grab Q instead.
  * The package now includes EzDynVST.dll, which dynamic bands are processed by.
    0.2.6 shipped without it, so a fresh 0.2.6 install silently fell back to the
    static position. If you are upgrading with 0.2.6 installed, that is why this
    file appears now.

This build also completes the 0.2.7 dynamic-EQ work that the first 0.2.7 package
did not finish:

  * Each dynamic band is its own VST instance. Previously all VSTPlugin lines
    shared one engine, so three dynamic bands ran the last band three times; a
    band at 6 kHz measured about 12 dB hot instead of the curve shown.
  * A dynamic band now applies its resting gain as well as its travel, so the
    curve at rest is the curve you hear.
  * Presets that predate the relative threshold reading are rebased when loaded
    (a threshold below the "usual level" used to mean "always engaged").
  * The plugin's startup reference is seeded from the ballistic envelope, not the
    raw block mean, so a rebuilt chain no longer briefly ducks a steady tone.

Only one EzEQ can run at a time. Launching a second copy brings the existing
window forward and exits, so two copies cannot overwrite each other's playing
config, saved curves, window geometry or log.

Measured on one core, 1135x665, one dynamic band, music playing, spectrum on:
about 2%, unchanged from 0.2.6; idle 0.2%. Holding to listen costs 1.1-1.4% for
the moment it is held (a 137 px wide band at Q 1.2), and nothing when it is not.

0.2.6 fixed what the dynamic curves looked like.

  * With the spectrum on, the pale ring around a selected point slowly turned into
    a solid bright donut, and the live curve's edge went thick. The ring is drawn
    at 70 alpha every frame, and the patched area it was drawn into was only
    partly rebuilt - so the ring was being blended onto its own previous copy.
    A pixel counter proved it: some pixels had been blended 179 to 255 times since
    they were last clean. Each mark (the point's ring, the curve, the live dot)
    now restores the pixels it is about to cover before drawing them. Same picture
    as before otherwise, and no measurable cost.
  * Turning the spectrum OFF cost more than leaving it on - 13.4% of a core
    against 3.8%, with one dynamic band. With the picture hidden, every meter
    tick asked for the whole curve rectangle, which is a full-plot recomposite
    thirty times a second. It now asks for the band's own travel range: 13.4% to
    2.4%.

Measured on one core, 1420x980, one dynamic band, music playing: 3.5-5.2%, which
is the same as before this release - the two fixes above did not cost anything.

0.2.5 was a performance and interface release, and it is smaller than it sounds:
the program does the same things it did before, it just stopped doing some of them
64 times a second when nothing had changed. Measured on one core, with music
playing and the spectrum on: 20% before, 1% now. Idle it went from 28% to 0.3%.

What that took, in the order it was found:

  * The floating plate never finished sliding. Its animation stepped a quarter of
    the remaining distance, and a quarter of 2 or 3 pixels truncates to zero - so
    the plate stopped moving but kept being redrawn 64 times a second, for as long
    as the program ran. That was most of the "idle" cost, and it was invisible:
    the window looked completely still.
  * The spectrum ran on the 10 ms animation timer, i.e. 100 FFTs and 100 patch
    composites a second. It now has its own 30 Hz clock; the animation timer is
    unchanged, so the plate and the lists still move at the old rate.
  * A spectrum frame that touched the floating plate fell back to repainting the
    whole window - and every frame touches it, because the plate sits over the
    plot. It now repaints only the plate's overlapping part: 3.1 ms a frame became
    1.3, and the frame itself became a copy.
  * The repaint timer is no longer a fixed 10 ms. It runs at 10 ms while something
    is moving, 33 ms while only the spectrum is drawing, 100 ms when nothing is
    happening, and 250 ms while minimised. Wakeups per second: 100 / 30 / 10 / 4.

Two interface changes came with it:

  * A fourth button in the top row, next to save / save as / delete: the spectrum
    switch. The analyser used to be always on with no way to turn it off - it is
    the most expensive thing the window does, so it now has a switch, and turning
    it off also stops its audio capture thread.
  * The diagnostic log is capped. It rotates to EzEQ.log.1 once it passes 512 KB,
    and the layout dump that every resize used to write (about a kilobyte each) is
    now written once, 300 ms after the window settles.

0.2.4 was the release where a steep band's shape finally behaved: raising the gain
no longer narrows the band, Q runs from 0.025 to 40 - the same range Pro-Q offers
- and the dB scale reaches its own ends, +20 and -20. 0.2.3 was a fix release for
the dropdown lists; 0.2.2 made the scroll wheel follow the pointer; 0.2.1 changed
the top bar proportions and made the window remember where you put it.


WHAT THIS IS
------------

Equalizer APO already does the hard part: it is an audio processing object
that runs inside Windows' audio engine and applies EQ to a chosen output
device with very low latency. What it lacks is an interface. Its own editor
is a list of numbers next to a static graph.

EzEQ gives it a curve you can drag.

EzEQ is NOT a driver, NOT a replacement for Equalizer APO, and it does not
install anything into the audio path. It writes one small text file that
Equalizer APO reads. That is the entire mechanism.


REQUIREMENTS
------------

1. Windows 10 or 11, 64-bit.
2. Equalizer APO installed and working, with at least one output device
   ticked in its DeviceSelector.

   If you can hear a change when you edit Equalizer APO's config.txt by
   hand, you are ready. If not, fix that first - EzEQ depends on it.

EzEQ itself needs no administrator rights and installs no registry keys.


INSTALL
-------

1. Unpack this folder anywhere. It is portable.
2. Run install.cmd.
3. Start EzEQ.exe and drag the curve.

install.cmd adds one marker-delimited block to the end of Equalizer APO's
config.txt:

    # >>> EzEQ begin (managed by EzEQ - do not edit this block) >>>
    Include: EzEQ.txt
    # <<< EzEQ end <<<

Everything else in that file is left exactly as it was, byte for byte.
install.cmd is idempotent: running it twice changes nothing the second time.


UNINSTALL
---------

Run uninstall.cmd. It removes that block and restores config.txt to exactly
the bytes it had before, then deletes EzEQ.txt.

If you want to keep your saved curves, run:

    uninstall.cmd /keepdata


HOW IT WORKS, AND WHY IT IS FAST
--------------------------------

Equalizer APO watches its own config folder, recursively, and reloads when
anything inside it changes. Measured on this machine, a full parse and apply
takes about 6 milliseconds.

So EzEQ simply rewrites its file (config\EzEQ.txt) as you drag, and the
change reaches the audio device within a few milliseconds. EzEQ writes to a
temporary file and then replaces the real one in a single step, so Equalizer
APO can never read a half-written file. Writes are rate limited, so dragging
does not flood the disk.

The curve EzEQ draws is not an approximation. It is computed from the same
RBJ biquad coefficients that Equalizer APO uses, and that agreement was
measured rather than assumed: rendering a known filter through Equalizer
APO's own Benchmark.exe and comparing the result gave a worst-case deviation
of 0.313 dB across the band.


USING IT
--------

    Click on empty graph      add a point there
    Click a point             select it (the selected one is drawn with an outline)
    Drag a point              change its frequency and gain
    Scroll wheel on a point   change its Q (how wide the bell is)
    Ctrl + wheel on a point   change its slope (how steep the edge is)
    Scroll wheel on a knob    change that knob, and only that knob
    Drag a knob               adjust FREQ, GAIN or Q
    Click a knob value        type a number directly
    Hold Shift                make any of the above move 5x slower
    Double-click a point      delete it
    Drag the OUTPUT slider    overall output level, +/- 24 dB
                              (click anywhere on it to jump there)
    Click BYPASS              take EzEQ out of the audio path, or back in
    Click the EzEQ name       pin the window above every other window, or
                              let it go

The three knobs under the graph are FREQ, GAIN and Q for the selected point.
Each one responds to the wheel on its own: put the pointer on GAIN and the
wheel moves the gain, put it on Q and it moves Q. Shift makes it fine. Ctrl +
wheel is the slope wherever the pointer is, because slope belongs to the point
rather than to one of its three knobs.

The wheel does nothing anywhere else - not over the header, not over the panel
controls, not over the OUTPUT slider. It only moves what you are pointing at.


THE TWO DROPDOWNS UNDER THE GRAPH
---------------------------------

The left end of the panel is the selected point's filter - the power switch,
then two side-by-side choices:

    ( power )  [ shape v ]  [ slope v ]

The power switch comes first because it governs the whole band, while the two
dropdowns describe the filter inside it.

Shape is what kind of filter it is - Bell, Low Shelf, High Shelf, Low Cut, High
Cut, Notch, Band Pass, Tilt. Each entry shows a small drawing of what that shape
does to the response, because "Low Shelf" and "High Shelf" differ only in which
end they lift and no name can say that.

Slope is how steep it is, and the list follows the shape: a shelf has no 18 or
36 dB/oct, and Notch, Band Pass and Tilt have exactly one slope (12 dB/oct), so
their menu shows that single value greyed out rather than empty. The options
are 6 / 12 / 18 / 24 / 36 / 48 / 96 dB/oct.

A bell is not a stack of identical peaks. Peaks of the same width and shape
stacked in series add up in dB to the same curve again, so a slope control built
that way moves the shape by a hundredth of a decibel - it looks like it does
nothing, because it does. A bell with a slope is instead two high shelves, one
turning up at the lower edge of the band and one turning down at the upper edge,
which is a flat-topped band whose shoulders are as steep as the shelf order. At
96 dB/oct that is two 16th-order shelves, sixteen filter sections, and it lands
where a two-pole bell cannot: the shoulder measures about seven times steeper
while the width stays where Q put it. The same setting on a Low Cut is a
16th-order high-pass, and 96 dB/oct there is the asymptote itself.

A shelf needs room to climb, and that puts a floor under how narrow a steep bell
can get. Narrow the band past the distance the shelves need and they overlap,
start cancelling where they should add, and the top arrives far below its own
setting while the bump spreads wider - at Q 15 a +14.5 dB bell used to arrive at
+4.1 dB. It does not any more: the top always reaches the level you set, at every
Q. Below the width the shelf pair can hold (about 0.17 octave at 96 dB/oct) the
band switches to a two-pole bell at the same Q, which is narrower than the frozen
brick would have been and keeps narrowing - so the Q control runs its whole range
instead of stopping at a wall. The edge is softer there, but at 0.03 octave you
are looking at one pixel. Q 40 draws a single vertical line at the full level.

Q runs from 0.025 to 40, the same range Pro-Q offers, and the width of the lifted
region follows Q and nothing else. That last part is worth saying because it was
wrong for a while: the band edges were taken 3 dB below the peak, and a bell's
peak steepens as its gain rises, so raising the gain narrowed the band - at Q 1 a
+24 dB band was 6.6 times narrower than a +6 dB one. The edges are now the
half-gain points, which is the level Q is defined against and does not move with
gain, so +6 and +24 dB at the same Q differ by 17 % rather than by 660 %. At Q
0.025 the band spans eleven octaves: the whole audible range, and past both ends
of the graph, at full level.

The power symbol is the point's on/off: lit means the band is in the chain, dim
means it is not. It is a power button rather than a checkbox because a band is
either running or it is not - there is no middle state to express as a
preference.

The OUTPUT slider is the one on the right edge of the graph. It is not a
per-band setting - it moves the whole curve up and down, and it is what you
reach for when a boost has pushed the signal into clipping.

The top bar, left to right: the EzEQ name (click it to pin the window), the
BYPASS switch, the three view buttons, the preset dropdown, four icon buttons,
and the A/B/C tabs at the right end. The bypass switch and the view buttons
were added in this version, which is also why the window will not go narrower
than 780 px: below that the A/B/C tabs would be narrower than the letters in
them.

The four buttons after the preset dropdown have these functions.

    [ floppy ]    Save updates the selected custom file.
    [ floppy+-> ] Save As asks for a name.
    [ bin ]       Delete asks before removing the selected custom file.
    [ bars ]      Show or hide the spectrum analyser.

Pick a Factory curve to use it as a starting point. Edit it and click
Save to name your own copy. The original stays available under Factory.
If an older file shares a Factory name, select it under Saved to load it,
save a copy under another name or delete that old file.

Saved presets are .fzeq files in the presets folder next to EzEQ.exe.
You can copy them between machines. After upgrading, select your preset
under Saved once to enable direct Save and Delete. EzEQ remembers each
slot's file in EzEQ.ini. Save As asks before replacing an existing file.

Delete and Replace default to Cancel. Press Tab to change the selection
or Esc to cancel. Confirming Delete permanently removes the file and
keeps the current sound. Slots using the deleted file show <current>.
Ctrl+Z and Ctrl+Y cannot restore files. If saving or deleting fails, a
message appears at the bottom of the window and your selection stays.

Choose a palette in Settings > Theme. The curve, controls, background and
spectrum follow the selected theme. Live and warning indicators keep their
usual green and red colours.


A / B / C SLOTS
---------------

The three tabs at the right end of the top bar are scratch space for
comparing curves. They are not presets and switching between them saves
nothing.

    Click A, B or C    make that slot live; the sound changes immediately

A workflow:

    1. Shape a curve in A.
    2. Click B and shape a different one.
    3. Click back and forth to decide which you prefer.

Switching is instant and can be done while music is playing. Each slot keeps
its own curve, its own output level and its own selected point, and all three
are remembered when you close EzEQ.

The catch worth knowing: the slots are independent from the start, so a slot
you have never touched is flat, not a copy of the one you are leaving. If you
want B to begin as a copy of A, save A as a preset and load it after
switching to B.

In 0.2.0 each tab was given a whole third of the bar for a single letter, and
the preset dropdown was left too narrow to show most preset names. As of
0.2.1 the tabs take a fixed 31% of the bar - about two thirds of what they
had - and the dropdown takes what that frees. On the default window the
dropdown roughly doubled in width.

To keep a curve permanently, save it as a preset. Slots are for deciding;
presets are for keeping.


WINDOW POSITION AND SIZE
------------------------

Drag and resize the window however you like; it reopens the same way. Both
the size and the position are saved when you close EzEQ, in EzEQ.ini next to
EzEQ.exe.

Two details that are on purpose rather than accidents:

    - If you close it maximized, it reopens at the size it was before you
      maximized, not full screen. Remembering "maximized" without
      remembering that it was maximized gives you a window the size of the
      screen with no restore button lit, which is a bad place to be.

    - If the saved position no longer lands on a monitor that is attached -
      you unplugged a second screen, undocked, or changed the arrangement -
      EzEQ ignores it and opens somewhere visible. A window placed on a
      monitor that is gone does not report an error, it simply is not there,
      and that looks exactly like the program failing to start.

To forget the position, close EzEQ and delete the pos= line from EzEQ.ini.

The pin is saved in the same file as topmost=1. Delete that line, or click the
EzEQ name once before closing, and the window opens unpinned next time.


UPGRADING FROM AN EARLIER VERSION
---------------------------------

Unzip this folder over the old one and let it overwrite. Your saved presets,
your window size, your window position and your current curve are all kept:
nothing in this package has the same name as a file EzEQ writes.

The curve file from 0.1.x is in an older format. EzEQ reads it on startup,
puts it into all three slots so nothing is lost, and rewrites it in the new
format the next time it closes. You do not need to do anything.

0.2.0 did not save a window position, so the first launch of 0.2.1 opens
where Windows puts it. From then on it remembers.

If you want to be sure the overwrite took, right-click EzEQ.exe and look at
Properties, Details: the file version has to read the version in this file's
first paragraph. The window says the same thing under the title.


FILES
-----

    EzEQ.exe                the application
    EzDynVST.dll            dynamic EQ plugin, keep beside EzEQ.exe
    LICENSE.txt             GNU GPL v3 license text
    install.cmd             one-time integration
    uninstall.cmd           clean removal
    tools\ezeq_setup.ps1    what install.cmd actually runs
    README.txt              this file

Presets are plain files next to EzEQ.exe, so the whole folder can be copied
to another machine as-is.


IF SOMETHING GOES WRONG
-----------------------

"No Equalizer APO installation found"
    Equalizer APO is not installed, or its installation is damaged. Install
    or repair it, then run install.cmd again.

Access denied while installing
    Right-click install.cmd and choose "Run as administrator". Normally this
    is not needed - Equalizer APO's installer grants write access to its own
    config folder - but a hardened or unusual setup can differ.

EzEQ runs but nothing changes
    Open Equalizer APO's DeviceSelector.exe and make sure the output device
    you are actually listening on is ticked. Equalizer APO ignores devices
    that were not selected, and EzEQ cannot change that for you.

Sound is distorted or clipping
    Lower the OUTPUT slider (the one on the right edge of the graph). Boosting
    bands raises the signal, and boosting past full scale clips regardless of
    how good the EQ is.

