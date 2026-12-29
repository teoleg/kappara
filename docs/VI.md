# vi — kappara modal editor (lite)

A small `vi` for kappara.  It shows the text in the whole window, and it has
modes: in one of them keys are commands, in another one they are text.

```
kappara:/etc# vi motd
```

## Modes

| Mode      | Status bar shows | What you can do                                |
|-----------|------------------|------------------------------------------------|
| **NORMAL** (default) | `NORMAL`      | Move, delete, switch to insert / command |
| **INSERT**           | `INSERT`      | Type characters in; backspace eats one   |
| **COMMAND**          | `:` and what you type | Save, quit, go to a line (`:w`, `:q`, `:120`) |

ESC always returns to NORMAL.  The status bar at the bottom row of
the screen also shows the filename, a `[+]` flag if the buffer has
unsaved changes, `line:col`, and what to press next (`i=write :wq=save+quit`,
or `Esc=stop writing`).

A file that does not exist is made by the first `:w`.  The arrow keys also
move while you are in INSERT, and writing goes on after them.

## Normal-mode keys

| Key             | What it does                                          |
|-----------------|-------------------------------------------------------|
| `h` / left      | cursor left                                           |
| `l` / right     | cursor right                                          |
| `k` / up        | line up                                               |
| `j` / down      | line down                                             |
| `gg`            | top of file                                           |
| `G`             | bottom of file                                        |
| Ctrl-F / PgDn   | a page on                                             |
| Ctrl-B / PgUp   | a page back                                           |
| `0` / Home      | jump to start of line                                 |
| `$` / End       | jump to end of line                                   |
| `i`             | INSERT at cursor                                      |
| `a`             | INSERT one column past the cursor                     |
| `I`             | INSERT at start of line                               |
| `A`             | INSERT at end of line                                 |
| `o`             | open a new line below; INSERT on it                   |
| `O`             | open a new line above; INSERT on it                   |
| `x`             | delete the character under the cursor                 |
| `dd`            | delete the current line                               |
| `:`             | enter COMMAND mode                                    |

Ctrl-Z, in every mode, stops vi and brings the shell back; `fg` goes on with vi
([`SHELL.md`](SHELL.md), "Jobs").

## Command mode

After typing `:`, your input shows at the left of the bottom row, over the status bar.  Hit Enter to
execute, ESC or Enter on an empty line to cancel.

The byte following ESC is re-dispatched as a fresh keypress -- so
the very common sequence `ESC :wq` (return to NORMAL, then enter
COMMAND mode) works as expected.  Older revisions of this editor
silently swallowed the byte after a lone ESC, which made `ESC :` a
no-op.  If you hit that, you're on a pre-fall-through build -- two
ESCs in a row is a workaround.

| Command | What it does                                  |
|---------|-----------------------------------------------|
| `w`     | write the buffer to the file (`saved N bytes`) |
| `q`     | quit (refuses if dirty -- use `q!`)            |
| `q!`    | force-quit, discard changes                    |
| `wq`    | write + quit                                   |
| `x`     | same as `wq`                                   |
| `120`   | go to line 120                                 |

## Limits

- A text has **2 MB** at most, more than ten times the biggest file of `/usr/src`.  How many lines that
  makes, and how long they are, does not matter.  `vi` refuses a bigger file, and one that is not text,
  because saving it would throw the rest away (ADR-0011).  When there is no room for another letter,
  the status line says so.
- When saving fails, for example on a full disk, `:wq` and `:x` stay in the editor and say `NOT saved`.
- A line that is wider than the window goes on in the next row.  A tab goes to the next eighth column,
  and a control character is shown as `^A`.  How `vi` learns the size of the window: [SHELL.md](SHELL.md).
- No undo, no `/` search, no yank/paste, no movement repeats (no
  `3w`, `10dd`, etc.).  Plenty of follow-ups.

## How it keeps the text

`vi` and `ked` are programs of their own, `cmd/vi.c` and `cmd/ked.c`.  Each takes the memory for its text
when it starts and gives it back at the end, so several can run at the same time, one on each terminal.

The text is the same for both (`cmd/text.h`): one block of memory with a gap in it, at the place of the last
change.  A letter that is typed goes into the gap, and one that is deleted makes it wider.  Only a change at
another place moves letters, those that lie between the two places.  So typing takes the same time in a text
of 150 KB as in one of ten lines, and there is no table of lines that could be full.

## When to use `vi` vs `ked`

- `ked` is fine for one or two-line edits over a remote serial
  console that doesn't have a working VT100 — it never repaints, you
  always type a command, you always see the next prompt.
- `vi` needs a proper terminal but is much faster for any edit longer
  than "tweak line 5".

If you're on the QEMU `-serial stdio` rig, both work — the host
terminal speaks VT100.
