# Torch: the screen, input and windows

The framebuffer and the kernel's console, the keyboard, mouse and touch devices, and Lantern, the window system.
Decision D12 in [design.md](design.md) is why everything here is drawn in software on a framebuffer.

## The framebuffer, `#v`

Every target gives Torch a linear framebuffer before the kernel starts: UEFI's GOP or the BIOS's VESA modes
(through Limine), the phone boot loader's splash buffer (found through the device tree), QEMU's `ramfb` or
virtio-gpu. The kernel never sets a video mode on real hardware; it uses what the firmware left (D12).

| File | |
|-|-|
| `fb` | The pixels, read and written at byte offsets, in the format `fbctl` gives |
| `fbctl` | Reads as `mode 1366 768 32 x8r8g8b8` and `stride 5504`; `blank`/`unblank`; `flush x y w h` for drivers that need to be told (virtio-gpu); `mode W H D` only where the driver can change modes (virtio-gpu, Bochs/VirtualBox's VGA) |
| `backlight` | `0`–`100`, where a driver knows how (ACPI or the GPU's PWM register on laptops, the device tree's backlight on phones); read-only `none` otherwise |

The framebuffer can also be attached as a segment (`segattach("fb", ...)`), which is how Lantern draws without a
system call per pixel: a physical segment of the framebuffer's range, write-combining where the CPU allows.

**One owner of the screen at a time**: opening `fb` for writing, or attaching it, takes the screen from the kernel's
console, which draws nothing until it's given back (closed, detached, or the process gone), then redraws. That's
Torch on Flare's `#c/vram` rule. A `panic` takes the screen back regardless.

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

The line discipline (Torch on Flare's `tty.em`, grown) is shared by the console, the serial lines and, in user mode,
Lantern's windows:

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

Drivers (i8042 for PS/2 keyboards, which nearly every laptop's built-in keyboard still is; USB HID in user mode;
virtio-input; phone buttons) report key events to the kernel's keyboard layer, which:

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
| `mouse` | Plan 9's format: each read gives `m x y buttons msec`, the fields padded to 12 characters, blocking until something changes. Relative devices (PS/2, USB mice, touchpads in mouse mode) are integrated into a position clipped to the screen; absolute devices (QEMU's tablet, VirtualBox's integrated pointer, touchscreens in mouse mode) set it directly |
| `touch` | Each read gives lines `t id x y` (a finger down or moving) and `T id` (lifted), for programs that want more than one finger |
| `cursor` | Writing a 16×16 or 32×32 image sets the kernel-drawn cursor (on the console); Lantern draws its own |
| `pointerctl` | `accel N`, `swap on\|off` (left and right), `touch mouse\|raw` (whether a single touch also moves the mouse), `scale N` |

Touchpads on older laptops speak PS/2 mouse protocol by default, so the i8042 driver handles them as mice (two buttons,
movement). Newer laptops' touchpads are on I²C (I²C-HID), which needs ACPI and the chipset's I²C controller: a USB mouse
is the answer there until that driver exists ([platforms.md](platforms.md)).

## Lantern

Lantern is the window system: a program in user mode that takes the screen, the keyboard and the mouse, and serves a
file tree for each window. It's Plan 9's rio, by way of Torch on Flare's `wm` ([original kernel.md](../original%20docs/kernel.md),
"wm"), with real pixels.

### How a program sees a window

Each window runs its program in a namespace of its own (`RFNAMEG`) where Lantern's files for that window are bound over
the usual ones:

| In the window's namespace | |
|-|-|
| `/dev/cons` | The window as a terminal: text written appears at the end; lines typed are read, with the line discipline's editing and history (in Lantern, per window) |
| `/dev/consctl` | As the console's: `rawon`, `echo off`... |
| `/dev/kbd`, `/dev/mouse`, `/dev/touch` | Events for this window only, in its coordinates, while it's current |
| `/dev/win/ctl` | Reads as `size W H`, `move X Y`, `label TEXT`, `hidden`/`shown`, `current`; writes the same, plus `delete`, `top`, `bottom`, `flush X Y W H` |
| `/dev/win/label` | The title |
| `/dev/win/text` | Everything the window shows as text (its scrollback included) |
| `/dev/win/image` | The name of the window's pixel segment in `#g`, for graphical programs |
| `/dev/win/wait` | Read blocks until the window changes (resized, moved, hidden, deleted) and says how |

So every text program works in a window unchanged, as on Flare: `ls`, `ed`, `rc` know nothing about windows.

`/n/lantern/` (posted as `/srv/lantern`) holds `new` (write `new [-r X Y W H] [cmd args]` for a window) and a
directory per window by number, the same files as `/dev/win`. A script can make, arrange and read windows:

```
% echo new -r 0 0 800 300 tail -f /adm/log/kmesg > /n/lantern/new
% cat /n/lantern/3/text
% echo label build > /dev/win/label
```

### Drawing

A text window is drawn by Lantern from its text. A **graphical** program draws its own pixels:

1. It reads `/dev/win/image` and attaches that segment (`segattach(0, "lantern.7", 0, 0)`): the window's pixels,
   `W × H × 4` bytes, shared with Lantern.
2. It draws into the segment with `libgfx` (below), or by hand.
3. It writes `flush X Y W H` to `/dev/win/ctl`; Lantern copies that rectangle to the screen where the window is
   visible.
4. On resize, `/dev/win/wait` says `resize W H`, and the program attaches the new segment Lantern made.

Lantern composes the screen in a back buffer (each window's visible parts, its border and title, the menu, the
cursor), keeps damage rectangles, and copies only what changed to the framebuffer, with SSE2 or NEON copies. The
target: dragging a full-screen window at 60 frames a second on a 2010 laptop at 1366×768; a text window scrolling at
least 2,000 lines a second.

### Using it

Lantern keeps Flare `wm`'s manners, extended:

| | |
|-|-|
| Right button | The menu: **New**, **Resize**, **Move**, **Delete**, **Hide**, then the hidden windows by label |
| Left button | Makes a window current and raises it; dragging the title moves it, dragging an edge or corner resizes it |
| Middle button, in a text window | Plan 9's editing menu: **Cut**, **Paste**, **Snarf** (copy), **Send** (paste and run) |
| Selection | Left drag selects text in any text window; the selection is the **snarf buffer** at `/dev/snarf`, shared by every window |
| Super+Enter | A new window |
| Super+Tab | The next window |
| Super+Q | Delete the current window (its processes get `hangup`) |

Text in a window is editable anywhere before the last line read, as rio's is: select an earlier command, Send, and it
runs again.

**On a touchscreen** (the phone): one window is full-screen at a time; a swipe from the left edge shows the window list,
from the bottom a keyboard drawn by Lantern (its keys become `kbd` events for the window). That's after the phone can take
touch input at all ([bringup.md](bringup.md)).

## libgfx and fonts

`libgfx` ([userland.md](userland.md)) is the drawing library for programs: an `Image` (pixels, size, stride), rectangles,
lines, filled and outlined shapes, blits with clipping and alpha blending, scaled blits, and text. Images load from PNG
(`lodepng`, zlib-licensed) and Plan 9's uncompressed image format.

**Fonts** are bitmaps: Spleen for monospace (console and terminals) and a proportional bitmap font for titles and menus,
in Plan 9's subfont layout, plus GNU Unifont's glyphs as the fallback for runes the others lack (its licence's font
exception allows it; checked before it's added to `third_party/`). Outline fonts and anti-aliased text are not planned
(D12's spirit: what software rendering does well).

## Audio, while we're on devices

`#A` (with the screen because Lantern plays sounds): `audio` takes signed 16-bit little-endian stereo samples at 44,100
Hz (Plan 9's format) and plays them; `audioctl` reads as `rate 44100`, `volume 70`, `out speaker` (or `headphone`, where the
codec reports it), and takes the same; `audiostat` reads buffered and played counts. Drivers: Intel HD Audio (laptops since
2005, VirtualBox), AC'97 (older laptops, VirtualBox's alternative), virtio-sound (QEMU). Programs: `play file.wav`,
`mp3dec`-style decoders as ports later.
