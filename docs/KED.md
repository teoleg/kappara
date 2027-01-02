# ked — kappara editor

`ked` is a tiny line editor in the spirit of Unix `ed(1)`.  It reads a
file into memory, drops into an ed-style sub-prompt, and lets you print,
append, insert, delete, and save.

## Invocation

```
kappara:/etc# ked motd
ked: /etc/motd (1 lines)
* _
```

The `*` is ked's prompt.  Press Enter to advance one line, or type a
command.

It opens the same files as `vi`: see "Limits" in [VI.md](VI.md).  One line that you type can have 511
letters, because that is what the terminal holds until Enter.  Lines that are in the file can be longer.

Save under `/home` or `/etc`.  `/bin` and `/lib` are read-only, and in `/etc` the files that the kernel
makes: `motd`, `readme` and `strsetup.conf`.

## Commands

### Addresses

Most commands accept an address or range before the command letter:

| Form        | Meaning                                          |
|-------------|--------------------------------------------------|
| `N`         | Line number N (1-based)                          |
| `.`         | Current line                                     |
| `$`         | Last line in the buffer                          |
| `N,M`       | Range from N to M inclusive                      |
| `,`         | All lines (`1,$`)                                |

### Print

```
*  p          print current line
*  3p         print line 3
*  1,5p       print lines 1 through 5
*  ,p         print everything
```

A bare number or `.`/`$` (no command) advances the current line and
prints it — so just hitting Enter walks through the file.

### Append / insert

```
*  a
your text...
more text...
.
```

`a` enters insert mode after the current line; everything you type goes
into the buffer until a line containing **just a period** ends it.
`i` works the same but inserts *before* the current line.  `Na` inserts
after line N (`0a` inserts at the very top).

### Delete

```
*  d          delete current line
*  3d         delete line 3
*  2,4d       delete lines 2 through 4
```

### Save / quit

```
*  w          write buffer back to the file (prints "NN bytes")
*  q          quit (refuses if there are unsaved changes)
*  q!         force quit, discard changes
```

## Example session

```
kappara:/# cd /home
kappara:/home# touch poem
kappara:/home# ked poem
ked: /home/poem (0 lines)
* a
the quick brown fox
jumps over the lazy dog
and lives happily ever after
.
* ,p
1: the quick brown fox
2: jumps over the lazy dog
3: and lives happily ever after
* 2d
* ,p
1: the quick brown fox
2: and lives happily ever after
* w
49 bytes
* q
kappara:/home# cat poem
the quick brown fox
and lives happily ever after
```

## Why ed and not vi?

Ed's command grammar is tiny — a single character per command, plus
an optional address.  No screen-update logic, no terminfo, no escape
sequences.  Insert mode reads lines until a lone `.`, which is the
classic Unix idiom and works over any byte stream.  `ked` came first; the
full-screen editor followed, see [VI.md](VI.md).

## Implementation notes

- `ked` is the program `cmd/ked.c`.  How it keeps the text is told in [VI.md](VI.md).
- It reads whole lines.  Backspace and Ctrl-U are the work of the terminal (`ldterm`).  There is no
  history, and an arrow key would write its code, `ESC [ A`, into the line.
- When saving fails, for example on a full disk, `w` says `NOT saved`, and `q` still warns.
