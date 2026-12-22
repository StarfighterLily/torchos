# Lantern, modernized: a proposal

**Status: built, stages 1 to 4** (December 2026; [the log](log.md), "Lantern, modernized"), with the owner's answers to
the open questions at the end. Touch is still unbuilt. This document is kept for the reasons behind what was done;
Lantern as it is lives in [graphics.md](graphics.md), "Lantern", section 12 of the
[user's guide](userguide/users%20guide.md), lantern(1), lantern(4) and window(1), and where they and this differ,
they're right. It proposed what to change so that someone who has used any desktop of the last fifteen years can use
Lantern within a minute, without taking anything from the Plan 9 user.

## What stays

Lantern's mechanism is right and isn't up for change: a user-mode 9P server, a namespace for each window with its
`/dev/cons`, `/dev/kbd`, `/dev/mouse`, `/dev/snarf` and `/dev/win/`; graphical windows drawing into a shared segment
(`lantern.N.GEN`) and writing `flush`; one painter composing a back buffer from damage rectangles (D12: software, no
GPU); `/n/lantern` for scripts and tests; `carry` taking a window to another machine. The rio manners stay too: text
editable anywhere in a window, the middle-button menu, **Send**, selection as the snarf buffer.

What changes is how a person finds and reaches these things, and what a program can learn about the desktop as a whole.

## Where Lantern is

Lantern is already more conventional than rio:

| Expected on a modern desktop | In Lantern today |
|-|-|
| Click a window to focus and raise it | **Yes** (left button) |
| Drag the title to move, an edge or corner to resize | **Yes** |
| A new window without drawing it | **Yes**: Super+Enter, or **New** and a click; it's placed down and right of the last |
| A window menu on the right button | **Yes**, anywhere: on a title, the desktop, or inside a window |
| A visible title and current window | **Yes**: titles in `sans/14b`, the current one in ember (`Ccur`) |
| Copy and paste with two buttons | **No**: Cut, Paste, Snarf and Send are on the middle button only |
| Copy and paste from the keyboard | **No** (Ctrl+C is the terminal's interrupt, rightly) |
| Maximize, or half the screen | **No**: only by dragging edges |
| Move, resize or hide from the keyboard | **No**: the keyboard does Super+Enter, Super+Tab, Super+Q |
| A close button | **No**: Delete is in the menu, then a click on the window |
| See which windows exist, hidden ones too | Only in the right-button menu |
| Know what the right button does | Only from the guide: the desktop is a blank colour |
| A taskbar or status bar | **No**, and a program couldn't make one well: `/dev/win/wait` is per window, so it would have to poll `/n/lantern` |
| Screens of every density | **No**: 8×16 text, a 22-pixel title and a 4-pixel border on every screen |
| A start-up arrangement | **No**: `/adm/lantern` is only a flag (`init` checks that it exists) |
| Touch (the phone) | **Not built**: graphics.md describes it; Lantern has no touch code yet |

Rio's chords aren't in Lantern and aren't proposed. Neither is sweeping out a window before it opens.

## What gets in the way, worst first

1. **Copy and paste need a middle button, and the target laptop hasn't one.** Its touchpad speaks PS/2 and gives
   two buttons ([graphics.md](graphics.md), "Pointer"), as most touchpads and every two-button mouse do. On the
   machine Torch is built for, text can be selected but not copied, pasted or sent.
2. **Nothing on the screen says what to do.** A first-time user sees one shell window on a brown desktop. The menu,
   the hidden windows and the shortcuts can't be seen or found by trying.
3. **Arranging is all by hand.** On 1366×768 two 80-column windows fit side by side (668 pixels each, frame and
   all). That's the arrangement people want most, and it takes four drags.
4. **The keyboard can't manage windows.** It can make one, cycle, and delete; not maximize, place, hide or bring back.
5. **Programs can't see the desktop.** A bar, a tiler or a script that reacts to windows coming and going has no
   single place to wait. Everything else in Lantern is a file to read, but this isn't.
6. **Sizes are fixed in pixels.** Fine on the laptop's 1366×768, tiny on a 2560-pixel screen. Lower priority while
   the targets are what they are ([platforms.md](platforms.md)).

## Rules for every change

- **A file first, a key or a click second.** Each new action is a `ctl` command (or a file) before it's a binding,
  so it can be scripted, carried, and tested through `/n/lantern` as `os_wm2` is, in VirtualBox too.
- **Mechanism in Lantern, policy in programs.** Lantern places rectangles and reports what happens. Tiling,
  workspaces and bars are programs any user can replace, as the shell is.
- **Super is Lantern's, Ctrl is the program's.** That's the rule today (input.c: with Super held, keys are Lantern's)
  and it stays: Ctrl+C remains an interrupt, Ctrl+W remains a word erase.
- **Nothing is taken away.** A rio user's habits all still work, except the one choice in open question 1.
- **Small.** Lantern is 3,900 lines. Each stage below names its rough cost; the whole proposal should leave Lantern
  under 5,000, with the new programs separate.

## Stage 1: reachable on two buttons and from the keyboard

The fix for problems 1, 3 and 4. All of it is in `cmd/lantern/input.c` and `window.c`, about 300 lines.

**The right button in a text window's text gives the edit menu.** On a title, a border or the desktop it gives the
window menu, as now. That's the convention of every desktop since the nineties: the right button asks about what's
under it. The middle button keeps the edit menu for those who have one. Graphical windows that have opened
`/dev/mouse` get the right button as now. (Open question 1.)

**Keys**, all with Super:

| | |
|-|-|
| Super+C, Super+X, Super+V | Snarf, cut and paste in the current text window (the edit menu's own functions) |
| Super+Up | Maximize, or restore if maximized |
| Super+Left, Super+Right | The left or right half of the screen (with Super+Up, the whole) |
| Super+Down | Restore; if not maximized or halved, hide |
| Super+Shift+Tab | The previous window (Super+Tab exists) |
| Super+H | Hide the current window; Super+Tab cycles through the hidden ones too, showing each it reaches |
| Super+Enter, Super+Tab, Super+Q | As now |

**`ctl` gains** `max` and `restore`: Lantern keeps the rectangle a window had before, and reading `ctl` says `max`
while it's maximized. Halves are `move` and `size` that Lantern works out, so there's nothing new to read for them.

**In the title**: a close box at the right end (a click is **Delete**: the window's processes get `hangup`), and a
double click on the title is `max`/`restore`. These are the two affordances people look for first. Both are drawn
in the title's colours, with no new art.

**Menu words**: **Snarf** becomes **Copy** in the menu. The file stays `/dev/snarf` and the guide says why
(open question 2).

## Stage 2: one place to wait, and a bar

The fix for problems 2 and 5. About 150 lines in Lantern (`fs.c`), and a new program of about 400.

**`/n/lantern/wait`**: each open reads every window's changes, each line led by the window's number: `3 new`,
`3 label notes`, `3 current`, `3 resize 640 250`, `3 move 16 476`, `3 hidden`, `3 shown`, `3 deleted`, and
`3 attention`. It's the same words `/dev/win/wait` gives, so a program learns one vocabulary. Each open has its own
queue, so two programs don't steal each other's lines. A reader that falls behind gets `overflow` and reads
`/n/lantern/*/ctl` again.

**`/n/lantern/ctl`**: reads `screen W H` and the area left for windows (`free X Y W H`). (As built, each is a line
starting `#`, read-only facts in the ctl grammar.)

**`dock top|bottom|none`** in a window's `ctl`: the window is kept across the whole width at that edge, above every
other, out of Super+Tab. Maximize, halves and new windows' places stay out of its strip. The space comes back when it
closes, so no state outlives the program that asked.

**`attention`** in a window's `ctl`: written by a program that wants to be looked at (a long build ending, say). It's
shown in the title and passed on by `wait`, and cleared when the window becomes current. Lantern doesn't guess when a
window wants attention.

**`bar`** (`cmd/bar.c`, libgfx), a graphical window that docks at the top, 24 pixels high:

- a button for each window, by label: the current one in ember, the hidden ones dimmed. A click makes one current and
  shows it, and a click on the current one hides it. This replaces the hidden windows at the bottom of the menu as the way
  to find a window, though the menu keeps them.
- **New** at the left (Super+Enter's window), a mark on windows that want attention, the time at the right.
- It's a client like any other. Killing it gives back the strip, and a user can write their own from the same files.

With the bar, a first-time user sees their windows, a way to make another, and the time. That's most of what
"I know how to use this" takes.

## Stage 3: start-up and tiling, as programs

**`/adm/lantern` with something in it** is an rc script that Lantern runs instead of its first window, with
`/n/lantern` mounted, as rio's `riostart`. When it's empty, Lantern opens one shell window as now. A new install gets:

```
bar &
window rc -i
```

**`window [-r X Y W H] [-hide] [cmd ...]`** is a few lines of rc that write `/n/lantern/new`. It makes the start-up
script and the guide's examples readable.

**`tile`** (rc and awk, or a little C) reads `/n/lantern/wait` and arranges the shown windows that aren't docked with
`move` and `size`: one large on the left and the rest stacked on the right, or equal columns (`tile -c`). Moving or
resizing a window by hand takes it out of the arrangement until Super+Up puts it back. `kill tile` leaves
everything where it is, floating. Lantern itself never tiles. Tiling is a policy, and a program is where a policy can be
changed.

**Workspaces aren't proposed yet.** They're a set of windows shown together, so a script can make them from `hidden`
and `shown` once Stage 2 exists. On one 1366×768 screen with a bar and Super+Tab, add them when someone misses them.

## Stage 4: density

When a target screen is wider than 2,400 pixels, or `lantern -s 2` is given:

- `spleen/16x32` for text, `Border`, `Title`, `Corner`, `Scroll` and `Pad` doubled, and the cursor drawn twice as large.
- The menus' and titles' `sans/14` drawn at twice its size by libgfx's scaled blit (blocky, but readable). A
  `sans/24` made from the same release's `helvR24.bdf` and `helvB24.bdf` would look better (only the 14s are in
  `third_party/fonts` now, and adding them means their licence goes with them, as the 14s' does).
- Graphical programs read the scale from `/n/lantern/ctl` (`scale 2`) and decide for themselves.

The factor is chosen at start and stays fixed while Lantern runs. Fractional scales and anti-aliasing aren't
proposed (below). About 100 lines, mostly turning enums into variables.

## Touch

graphics.md's touch mode (one window at a time, a swipe from the left for the window list, from the bottom for
Lantern's keyboard) is unbuilt and waits on a phone, or on QEMU's `virtio-multitouch` as a stand-in
([roadmap.md](roadmap.md), N12). Stage 2 serves it: the window list is the bar's model, and `dock` is how a
keyboard drawn by Lantern would keep its space. Build touch on those rather than beside them.

## Not proposed, and why

| | |
|-|-|
| Anti-aliased or outline fonts, transparency, shadows, animation | D12 and graphics.md: software drawing at 60 frames a second on a 2010 laptop. Each costs a paint |
| GPU compositing | D12: a GPU driver is larger than the kernel |
| More than one screen | `#v` is one framebuffer; no target has a second |
| Ctrl+C/Ctrl+V as copy and paste | Ctrl belongs to the program; Ctrl+C is an interrupt in every text window |
| Tiling or workspaces inside Lantern | Policy goes in programs (Stage 3) |
| Removing the middle-button menu, Send, or editable text | They're what Lantern does that other desktops don't |
| Themes | One look, chosen once (`dat.h`'s ash and ember). A `colours` file could come later if anyone asks |

## Testing

Each stage's cases drive Lantern only through `/n/lantern` (`kbd` with Super in its modifiers, `mouse`, `wait`), so
they run on BIOS, UEFI and VirtualBox as `os_wm2` does, and the screen is checked with `\shot` against a recorded
picture: a maximized window, two halves, the bar with a hidden window, a docked strip that new windows avoid, the
close box. `wait`'s queues get a case of their own with two readers and an overflow. The user's guide's
`guide_lantern` session and its picture are re-recorded with the bar in them.

## Open questions for the owner

1. **The right button in a text window's text: the edit menu (proposed) or the window menu (rio's)?** The
   proposal matches other desktops and makes copy and paste reachable on two buttons; the cost is that a rio user
   must aim at a title or the desktop for the window menu.
   A: Edit menu. rio users can adapt easier than a newcomer in 2026 and it's a small adjustment at that.
2. **"Copy" for "Snarf" in the menu?** Proposed: the word a newcomer reads is the one they know; the file keeps its
   name.
   A: "Copy". Snarf is nondescriptive and esoteric even for most *nix fans.
3. **Ctrl+Shift+C and Ctrl+Shift+V as well as Super+C and Super+V?** They're what Linux terminals taught people, but
   they break "Super is Lantern's" (a program would never see Ctrl+Shift+C). Proposed: Super only.
   A: Super. Sorry Linux users.
4. **The bar in a new install's `/adm/lantern`, or opt-in?** Proposed: in it. A new user is the one who needs it.
   A: Toss it in. New users need it, most users wouldn't object to it, advanced users can opt out.