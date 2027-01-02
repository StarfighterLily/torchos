# Torch: the screen, input and windows

The framebuffer and the kernel's console, the keyboard, mouse and touch devices, and Lantern, the window system.
Decision D12 in [design.md](design.md) is why everything here is drawn in software on a framebuffer.

## The framebuffer, `#v`

Every target gives Torch a linear framebuffer before the kernel starts: UEFI's GOP or the BIOS's VESA modes
(through Limine), the phone boot loader's splash buffer (found through the device tree), QEMU's `ramfb` or
virtio-gpu. The kernel never sets a video mode on real hardware; it uses what the firmware left (D12). A driver that can do
more takes the screen over from what the boot left: virtio-gpu, whose screen is ordinary memory that it's told the
changed parts of, or the VGA of QEMU and VirtualBox by the Bochs display interface (`drivers/bochsvga.c`: only where
the framebuffer is at the start of a memory BAR of one of their displays, so its ports are touched on no other machine).

| File | |
|-|-|
| `fb` | The pixels, read and written at byte offsets, in the format `fbctl` gives |
| `fbctl` | Reads as `mode 1366 768 32 x8r8g8b8`, `stride 5504` and, where a driver can, `blank` or `unblank`; `flush x y w h` for drivers that need to be told (virtio-gpu); `mode W H D` only where the driver can change modes (virtio-gpu, Bochs/VirtualBox's VGA), 32 bits a pixel, and not while the screen is attached |
| `backlight` | `0`–`100`, written too, where a driver knows how (ACPI's on laptops; the device tree's backlight on phones); `none` otherwise |

The framebuffer can also be attached as a segment (`segattach("fb", ...)`), which is how Lantern draws without a
system call per pixel: a physical segment of the framebuffer's range, write-combining where the CPU allows (on x86-64
the page attribute table's entry 1, which the kernel makes write-combining; the kernel's console writes through
such a mapping too). Programs other than Lantern share no pixels with the screen: it must begin on a page to be attached.

**One owner of the screen at a time**: opening `fb` for writing, or attaching it, takes the screen from the kernel's
console, which draws nothing until it's given back (closed, detached, or the process gone), then redraws. That's
Torch on Flare's `#c/vram` rule. A `panic` takes the screen back regardless, as does the machine's end. A child of the process
that attached it has it too, until it goes or runs another program. Reading `fb` takes nothing.

## The kernel's console

Before Lantern, and whenever it isn't running, `/dev/cons` is a text console drawn by the kernel on the framebuffer
(and copied to the first serial port, as Flare's console was copied to `DEBUG_OUT`, which is what tests read).

- **Text**: UTF-8 decoded to runes; a bitmap font (Spleen, BSD-licensed, at 8×16 or, on screens 2,000 pixels wide or
  more, 16×32), with box drawing and Latin, Greek and Cyrillic; runes the font lacks show as a box.
- **Scrollback**: 2,000 lines in memory; Shift+PageUp and Shift+PageDown move half a screen, and anything printed
  brings the view back to the newest line. The text is what's kept; the screen is a view of it, repainted cell by
  cell where it differs from what is already shown, so nothing reads video memory. (Before the kernel has a heap the
  console draws straight to the framebuffer; what it printed by then is put through again from `kmesg`, so the
  scrollback starts at the banner.) The cursor is a cell with its colours exchanged.
- **Painted later than it's written**: a write changes the text; the tick makes a change due; and the idle loop
  paints it, a row at a time with interrupts on between rows, stopping for any process that's ready. If the machine
  is too busy to be idle for 50 ms, a process on its way back to user mode paints it instead, stepping aside between
  rows for any other that's ready. So a program writing a line at a time costs a paint a tick, not one a line
  (once the screen has scrolled, a paint redraws most of it), and a slow screen never stops the clock. A panic, and
  the machine's end, paint at once and from then on at each write.
- **No escape sequences.** `cons` is a stream of text: `\n`, `\t`, `\b` and `\r` do what they say, and nothing else
  moves the cursor. Programs that want a screen use Lantern's files ([design.md](design.md), §5).

### The line discipline, with editing

The line discipline (Torch on Flare's `tty.em`, grown) is the same for the console, each serial line (`/dev/eia1cons`,
[files.md](files.md)) and, in user mode, Lantern's windows:

| Key | |
|-|-|
| Enter | Ends the line |
| Backspace, Ctrl+H | Erases a rune |
| Ctrl+U | Erases the line |
| Ctrl+W | Erases a word |
| Left, Right, Home, End | Move within the line |
| Up, Down | **History**: earlier lines read on this terminal (500 kept) |
| Ctrl+R | Search history: the newest remembered line containing what has been typed replaces it; again, the one before that. There is no search mode: any other key just carries on editing the line found |
| Tab | Inserted as text: no completion in the terminal (rc may complete through `/dev/consctl` later) |
| Ctrl+C, Delete | **Interrupt**: drops what's typed, posts `interrupt` to the note group of the last reader, as on Flare |
| Ctrl+D | End of input on an empty line; on any other, the line so far is read with no newline |

Editing is echoed with what every terminal understands, since `cons` has no cursor addressing: backspace moves left
and printing moves right, so a change in the middle of a line is "go back, print the new tail, blank what was
longer, go back again". A serial terminal's keys arrive as its escape sequences (`ESC [ A` for Up and so on) and
are turned into the same keys; its Backspace key (DEL) erases. A line is at most 1,023 runes.

Editing and history happen in the terminal, so every program that reads lines gets them, with no readline linked in
(Torch's idea 6 in [design.md](design.md)). As on Flare, keys are echoed and edited only while a process reads, so
typed-ahead input appears in order with the output before it; that keeps test transcripts readable. `consctl` takes
`rawon` and `rawoff` (each key as it comes, unechoed), `history off`, `echo off` (for passphrases: nothing typed is
shown, the newline included, or remembered), and reads back the current settings as those commands.

## Input

### Keyboard, `#c/kbd`

Drivers (i8042 for PS/2 keyboards, which nearly every laptop's built-in keyboard still is; USB HID in user mode, through `kbdin`,
whose lines are `kbd`'s; virtio-input; phone buttons) report key events to the kernel's keyboard layer, which:

- knows each key by its PC scan code (set 1, with 0x80 added for the keys that send an `E0` prefix), to which
  other drivers translate;
- tracks modifiers and applies the **keymap** (`/lib/keyboard/us`, `gb`, `de`... loaded by writing to
  `/dev/kbmap`, which reads back as the map), turning keys into runes;
- feeds runes to the console's line discipline;
- and offers every event, raw, to whoever opens `/dev/kbd` (Lantern does), as text lines:

```
d lshift
d a A
u a
u lshift
```

`d` for down and `u` for up, the key's name, and for downs the rune it gives under the current modifiers, where
that is a character to print (not for Enter, an arrow, or Ctrl+C).

Until there are files (N3) the US map is built in, `kbmap` waits, and the keyboard's lights are not set (Num Lock
starts on, as PC firmware leaves it).
Opening `kbd` takes the keyboard from the console as `fb` takes the screen.

### Pointer, `#m`

| File | |
|-|-|
| `mouse` | Plan 9's format: each read gives `m x y buttons msec`, the fields padded to 12 characters, blocking until something changes; 64 changes wait, movement alone replacing movement, so a click between reads isn't lost; the wheel is buttons 8 and 16, down and up at once; writing `m x y` puts the pointer there. Relative devices (PS/2, USB mice, touchpads in mouse mode) are integrated into a position clipped to the screen; absolute devices (virtio's tablet, USB's; touchscreens in mouse mode) set it directly. VirtualBox's integrated pointer would need its guest device, and isn't planned |
| `mousein` | For drivers that are programs (`usb/mouse`): `m dx dy buttons [wheel]` and `a x y max buttons [wheel]`, commands as a ctl's. Buttons a writer left down are let go of when it closes the file |
| `touch` | Each read gives lines `t id x y` (a finger down or moving) and `T id` (lifted), for programs that want more than one finger. First from QEMU's `virtio-multitouch`, standing in for the phone until N12 has one |
| `cursor` | Writing a 16×16 or 32×32 image (Plan 9's: an offset, then the light bits and the dark ones) sets the kernel-drawn cursor (on the console); a shorter write takes it away, and there's none to begin with. Lantern draws its own |
| `pointerctl` | `accel N` (1 to 8: how many times as far a report of more than four counts goes), `swap on\|off` (left and right); with touch, `touch mouse\|raw` (whether a single touch also moves the mouse) and `scale N` |

Touchpads on older laptops speak PS/2 mouse protocol by default, so the i8042 driver handles them as mice (two buttons,
movement); a PS/2 mouse with a wheel is asked for it (IntelliMouse's three sample rates, after which its id is 3). Newer laptops' touchpads are on I²C (I²C-HID), which needs ACPI and the chipset's I²C controller: a USB mouse
is the answer there until that driver exists ([platforms.md](platforms.md)).

## Lantern

Lantern is the window system: a program in user mode that takes the screen, the keyboard and the mouse, and serves a
file tree for each window. It's Plan 9's rio, by way of Torch on Flare's `wm` ([original kernel.md](../original%20docs/kernel.md),
"wm"), with real pixels.

### How a program sees a window

Each window runs its program in a namespace of its own (`RFNAMEG`) where Lantern's files for that window are bound over
the usual ones (a mount of `/srv/lantern` with the window's number, before `/dev`):

| In the window's namespace | |
|-|-|
| `/dev/cons` | The window as a terminal: text written appears at the end; lines typed are read, with the line discipline's editing and history (in Lantern, per window) |
| `/dev/consctl` | As the console's: `rawon`, `echo off`... |
| `/dev/kbd`, `/dev/mouse` | Events for this window only, in its coordinates, while it's current (and `/dev/touch`, when there is one). Each is open once at a time; while `kbd` is open keys don't go to `cons` |
| `/dev/snarf` | The snarf buffer, shared by every window |
| `/dev/win/ctl` | Reads as `size W H` (inside, in pixels), `move X Y` (the corner of its frame), `label TEXT`, `hidden`/`shown`, and if they're so, `current`, `max`, `dock top` or `dock bottom`, `attention`; writes the same, plus `delete`, `top`, `bottom`, `left`, `right`, `restore`, `dock top\|bottom\|none [H]`, `flush X Y W H` |
| `/dev/win/label` | The title |
| `/dev/win/text` | Everything the window shows as text (its scrollback included) |
| `/dev/win/image` | The name of the window's pixel segment in `#g`, and its width and height, for graphical programs. Reading it makes the window one; when the last file open on it is closed, the window is for text again |
| `/dev/win/wait` | Read blocks until the window changes and says how: `resize W H`, `move X Y`, `label TEXT`, `current`, `hidden`, `shown`, `max`, `restore`, `dock EDGE`, `attention`, `deleted` |

So every text program works in a window unchanged, as on Flare: `ls`, `ed`, `rc` know nothing about windows.

`/n/lantern/` (posted as `/srv/lantern`) holds `new` (write `new [-hide] [-dock top|bottom] [-r X Y W H] [cmd args]` for a window running
`rc -c 'cmd args'`, or `rc -i`; read, it gives the number of the one made), `snarf`, and a
directory per window by number, the same files as `/dev/win`. `kbd` and `mouse` there take lines as the devices give them
and act on them as if they had come from there, so a script can type and click too, which is how the tests drive Lantern
where the host can't move a mouse; `stat` counts what's been painted. `ctl` reads as facts, each line starting `#` so that it can be
written back as any control file can ([files.md](files.md), "The ctl grammar"): `# screen W H`, `# free X Y W H` (what
the docked windows leave), `# frame B T` (a frame's border and its title's height) and `# scale S`. **`wait`** is every
window's `wait` at once, each line led by the window's number (`3 new`, `3 label notes`, `3 current`, `3 deleted`); each open
has a queue of its own (4 KB), so two readers don't take each other's lines, and one that falls behind is told `overflow`
and reads the windows' `ctl` files again. A bar, a tiler, or a script that reacts to windows coming and going waits there. A script can make, arrange and read windows:

```
% echo new -r 0 0 800 300 tail -f /adm/log/kmesg > /n/lantern/new     # 800 by 300 inside
% cat /n/lantern/3/text
% echo label build > /dev/win/label
```

### Drawing

A text window is drawn by Lantern from its text. A **graphical** program draws its own pixels:

1. It reads `/dev/win/image` and attaches that segment (`segattach(0, "lantern.7.1", 0, 0)`): the window's pixels,
   `W × H × 4` bytes, shared with Lantern. (The last number goes up with each size, so a new segment is never taken for the old.)
2. It draws into the segment with `libgfx` (below), or by hand.
3. It writes `flush X Y W H` to `/dev/win/ctl`; Lantern copies that rectangle to the screen where the window is
   visible.
4. On resize, `/dev/win/wait` says `resize W H`, and the program attaches the new segment Lantern made.

A **docked** window (`dock top` or `dock bottom` in its `ctl`) is across the whole screen at that edge with no frame,
above every other, never current and out of Super+Tab; its clicks go to its program whichever window is current.
Maximizing, halves and new windows' places stay out of its strip, which comes back when it's gone, so no state outlives
the program that asked. That's how `bar` keeps its place, and how a keyboard drawn by Lantern on the phone would.

Lantern composes the screen in a back buffer (each window's visible parts, its border and title, the menu, the
cursor), keeps damage rectangles, and copies only what changed to the framebuffer, with SSE2 or NEON copies. The
target: dragging a full-screen window at 60 frames a second on a 2010 laptop at 1366×768; a text window scrolling at
least 2,000 lines a second. In QEMU with acceleration (`--accel whpx`), 2 CPUs, at 1368×768: 96 paints a second, of 2 ms
each, and 12,000 lines; emulated, 69 and 1,500.

**As built**: one program of five processes (`cmd/lantern/`). Four share its memory and one lock, lib9p's: the server, a reader each of `/dev/kbd` and
`/dev/mouse`, and the painter, which alone has the screen and the windows' segments attached (an attached segment is
its process's). What anyone changes marks rectangles damaged and wakes the painter, which makes each again
from the topmost window that covers it up, in ordinary memory, and copies it out, no oftener than a tick: so a
program writing a line at a time costs a paint a tick. A text window's cells are kept as they were last drawn and only
those that differ are drawn. The fifth process starts the windows' programs: it's forked before the others have anything, so
copying it costs nothing, and no window's program inherits the screen.

### Using it

Lantern keeps Flare `wm`'s manners, and what a desktop of the last fifteen years has taught people
([lantern-modernization.md](lantern-modernization.md)): everything can be done with two buttons, or from the keyboard.
The right button asks about what's under it.

| | |
|-|-|
| Right button, in a text window's text | The editing menu: **Cut**, **Paste**, **Copy**, **Send** (paste and run). The window is made current first |
| Right button, anywhere else (a title, a border, the desktop, a graphical window that hasn't the mouse) | The window menu: **New**, **Resize**, **Move**, **Delete**, **Hide**, then the hidden windows by label |
| Middle button, in a text window | The editing menu too, as rio's |
| Left button | Makes a window current and raises it; dragging the title moves it, dragging an edge or corner resizes it; a double click on the title maximizes it, or puts it back |
| The **×** at the right of a title | Deletes the window, when the button is let go over it |
| Selection | Left drag selects text in any text window; **Copy** puts it in the **snarf buffer** at `/dev/snarf`, shared by every window (the file keeps rio's name) |
| Super+Enter | A new window |
| Super+Tab, Super+Shift+Tab | The next window, and the one before; hidden ones are shown as they're reached |
| Super+C, Super+X, Super+V | Copy, Cut and Paste in the current text window |
| Super+Up | Maximize, or put back as it was |
| Super+Left, Super+Right | The left or the right half of the screen |
| Super+Down | Put back as it was; if it's where it was, hide it |
| Super+H | Hide the current window |
| Super+Q | Delete the current window (its processes get `hangup`) |

Super is Lantern's and Ctrl the program's: Ctrl+C stays an interrupt and Ctrl+W a word erased, in every window. Each of
these is a file before it's a key (`max`, `left`, `right`, `restore`, `hidden`, `delete` in the window's `ctl`), so a script does
what a key does.

Text in a window is editable anywhere, as rio's is: select an earlier command, Send, and it
runs again. What's after the last line read is what's typed and not yet read (shown after the output, unlike the
console's, which echoes nothing till it's read), and the line editing and history work there. Output with `\b` takes the rune before away, `\r` begins the line
again (the old one stays until something else is written on it). Page Up and Page Down, the wheel and a scroll bar at the left
look back, and the window stays there as more is written until something is typed or it's brought to the end.
Ctrl+C while something waits for a line ends that read and keeps what was typed on the screen; otherwise what's typed ahead goes.

Lantern ends with its last window that isn't docked (a bar's go with it). `init` runs it in the shell's place where `/adm/lantern` exists
(`nolantern` on the command line stops that).

**Start-up**: `lantern` with a command makes one window running it. Without one it runs `-i`'s script with `rc`, or
`/adm/lantern` if there's anything in it, or else `/lib/lantern/start`: a script with `/n/lantern` mounted and no window of its own, as
rio's `riostart`, whose output goes to the console. The one installed is

```
window -dock top bar
window
```

`window [-r X Y W H] [-hide] [-dock top|bottom] [cmd ...]` writes a line to `/n/lantern/new`. **`bar`** is a graphical
program docked at the top, 24 pixels high: **New** at the left, a button for each window by label (the current one in
ember, the hidden ones dimmed, a mark on those that want attention: `attention` in a `ctl`, which Lantern shows in
the title till the window is current), and the time (UTC) at the right. A click on a window's button makes it current
and shows it, and on the current one's hides it. **`tile`** reads `/n/lantern/wait` and keeps the shown windows that
aren't docked one large on the left and the rest stacked on the right (`-c`: equal columns); a window moved or resized
by hand is left where it's put till Super+Up puts it back, and `kill`ing `tile` leaves everything where it is. Tiling,
bars and workspaces are programs any user can replace; Lantern places rectangles and reports what happens.

### Density

On a screen wider than 2,400 pixels, or with `lantern -s 2`, everything Lantern draws is twice the size: `spleen/16x32`
for text, the frame, title, scroll bar and cursor doubled, and the menus' and titles' `sans/14` drawn twice as large by
libgfx's scaled blit (blocky, but readable; a `sans/24` would look better, and would bring its licence with it). The scale is
chosen at start and fixed; `/n/lantern/ctl` says it (`# scale 2`), and a graphical program decides for itself (`bar` does).
Fractional scales and anti-aliasing aren't proposed (D12).

**On a touchscreen** (the phone): one window is full-screen at a time; a swipe from the left edge shows the window list,
from the bottom a keyboard drawn by Lantern (its keys become `kbd` events for the window). That's after the phone can take
touch input at all ([bringup.md](bringup.md)).

## libgfx and fonts

`libgfx` ([userland.md](userland.md)) is the drawing library for programs: an `Image` (pixels, size, stride), rectangles,
lines, filled and outlined shapes, blits with clipping and alpha blending, scaled blits, and text. Images load from PNG
and Plan 9's uncompressed image format, and are written as both. (PNG is Torch's own, on `libflate`, in 500 lines, checked against one written
in Python on the host: `lodepng`, planned here, would have brought a second inflate.) `winopen` and `winevent` are a graphical program's
window: its pixels, and the keys, the mouse and the resizes as events.

**Fonts** are bitmaps in Plan 9's subfont layout, in `/lib/font`, made at build time from `third_party/fonts` by
`tools/mksubfont.py`: **Spleen** (`spleen/8x16`, `spleen/16x32`) for text, which the kernel's console has built in; **`sans/14`**
and `sans/14b`, proportional (X.Org's Adobe 75dpi ones), for menus and titles; and **GNU Unifont** (`unifont/16`), the Basic Multilingual Plane, which each of
the others names after its own subfonts: a rune is looked for in each line of a font file that holds it, in order. A subfont half as high as its font is drawn twice as
large (Unifont in `16x32`). Glyphs are read a page of 256 runes at a time, when the first is wanted. In a text window a glyph wider than the font's takes two cells. What no font has, and
what the kernel's console lacks, shows as a box. Each font's licence is beside it (`LICENCE`); [build.md](build.md), "Licences". Outline fonts and anti-aliased text are not planned
(D12's spirit: what software rendering does well).

## Audio, while we're on devices

`#A` (with the screen because Lantern plays sounds): `audio` takes signed 16-bit little-endian stereo samples at 44,100
Hz (Plan 9's format) and plays them; `audioctl` reads as `rate 44100`, `volume 70`, `out speaker` (or `headphone`, where the
codec reports it), and takes the same; `audiostat` reads buffered and played counts. Drivers: Intel HD Audio (laptops since
2005, VirtualBox), AC'97 (older PCs and laptops, QEMU's and VirtualBox's alternative), virtio-sound (QEMU, on both
architectures). The first card on the PCI bus, in its order, is `#A`'s; any other is left alone. Programs: `play file.wav`,
`mp3dec`-style decoders as ports later.

**How it plays.** A driver gives `#A` a ring of memory its hardware plays round and round, in fragments (HDA's: 8 of 4 KB,
186 ms in all at 44,100 Hz), and says when it has finished one. A write copies into the ring ahead of the hardware and
waits while the ring is full. Behind the hardware each fragment is cleared as it's finished, so a writer that falls behind
leaves silence, not the last lap again: that's an underrun, counted, and the writing goes on a fragment ahead of where the
hardware is. Playing starts when the ring is full or the writer closes `audio`; the close waits until what was written
has been played, and stops it. A device whose place doesn't move for two seconds while a writer waits fails the write
(`the audio device has stopped`). One writer at a time: a second is refused with `file in use`. Nothing is read from `audio`
(recording is later).

- `audioctl` reads as `rate 44100`, `volume 70` and `out speaker`, then `#` lines with the rates and outputs there are.
  `rate` is one the hardware has (44,100 and 48,000 on nearly all; an AC'97 codec without variable rates has 48,000
  alone: at boot it's 44,100 if the card has it, else 48,000, else the card's lowest), changed only between plays (`file in use` while one is going on); `volume` 0 to 100 is how far from silence
  to 0 dB the amplifier nearest the converter is set, 0 muting it (or, if it can't be, the first on the way that can);
  `out` is `speaker`, `headphone` or `line`, whichever the codec has: what plays is the one chosen, the others off. At
  boot it's headphones if they're plugged in, otherwise the speaker, otherwise a line out. A plug isn't followed yet.
- `audiostat` reads as `buffered`, the bytes written and not yet played, `played`, the bytes played since boot, and
  `underruns`.
- With no audio hardware, `#A` is an empty directory, so binding it adds nothing to `/dev`.

**Intel HD Audio** (`drivers/hda.c`, from Intel's "High Definition Audio Specification", revision 1.0a): commands go to
the codecs through the CORB, answers come back in the RIRB, and the first output stream plays the ring, a buffer
descriptor a fragment. In each codec's audio function group the driver looks for output pins it can use (by their
configuration's default device: speaker, headphone, line out; not digital ones, nor pins with nothing connected), and
for each a path back through mixers and selectors to an analog converter. The first controller with a codec that has
such a path is `#A`'s; the laptop's other HDA, its graphics card's HDMI, has none. Choosing an output sets the
selectors on its path, unmutes it at 0 dB, mutes a mixer's other inputs, turns its pin on (and its external amplifier,
EAPD, where there is one) and the other pins off.

**AC'97** (`drivers/ac97.c`, from "Audio Codec '97", revision 2.3, and the datasheets of Intel's I/O controller hubs):
a PC's, as its registers are I/O ports. Only controllers known to be laid out as Intel's are taken (Intel's ICH to ICH7,
NVIDIA's nForces, AMD's 768 and 8111): SiS's 7012 swaps two registers and counts in bytes, and VIA's are different
again. An ICH4 or later whose firmware left its I/O windows off isn't used (its memory windows would do, but aren't).
At reset what firmware or another system left in the global control (more channels, 20 bits, the link off) is undone. The codec's mixer is
the controller's first window, its bus masters the second; PCM out plays from a list of 32 buffers, which here is the ring
four times over, and the last valid one is moved to just behind the one playing whenever its place is read, so it plays
round and round; a position with nothing left of its buffer (an ICH's, as it loads the next) is taken as that
buffer's start, behind rather than ahead. The outputs are `line`, the master volume (a line out, or a laptop's speaker: whatever the machine
wired to it), and `headphone` where the codec has one; the volume is the chosen one's attenuation, 1.5 dB a step, and
the other is muted. The PCM volume stays at 0 dB, and EAPD on. Rates other than 48,000 need the codec's variable rate
(most have it); above 48,000 isn't offered.

**virtio-sound** (`drivers/virtio-sound.c`, virtio 1.2, 5.14): the device copies what it plays out of buffers it's
given on its transmit queue and gives each back once it's played, so the ring isn't played where it is: four buffers of
the driver's own go round, each filled with the ring's next fragment (`audiotake`) as it comes back, and `#A` clears the
fragment behind it as it does for a device that plays the ring. A stream is set up and started by requests on the
control queue: the first output stream that plays 16-bit stereo. A buffer that comes back with a status that isn't
OK stops the giving, so the place stops moving and a writer is told the device has stopped. The event queue is given
empty buffers, as the driver must, and what comes back on it is put back unread. The device has no volume (its
controls are virtio 1.3's), so the samples are scaled as they're copied, 0.75 dB a step from 0 dB at 100 (74.25 dB
down at 1, silent at 0); its one output is `line`.
