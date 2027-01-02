---
id: ADR-0054
title: files and disks get a tab of their own
status: accepted
date: 2027-01-01
paths:
  - "ios/app/FilesPage.m"
  - "ios/app/MemoryPage.m"
  - "ios/app/StreamsPage.m"
  - "ios/app/OverviewPage.m"
  - "ios/app/Pages.*"
  - "ios/app/Dashboard.m"
  - "tools/check-screens.py"
  - "tools/test-app.sh"
---

# ADR-0054: files and disks get a tab of their own

## Context

The owner: "i would to focus now on visualizing all fs system same educational tab move all disks and fs
related to ui", and "i like 2 views steeams like view and then yur block relation but has to be generic".

Today the app shows disks in three tabs: two cards in Memory, one in Streams, half a card in Overview.

This is the first of six parts.  Each gets its own text, its own yes and its own version.

1. The tab Files.  Everything about disks moves there.  Only the app.
2. VFS gets System V's table of file systems.  Only the kernel.
3. The view Layers.  kappara prints the kinds of files, the functions and the links.  The app draws them.
4. The view Blocks: the 64 buffers, what is in each, and how often a block was found there.
5. The map of each disk.
6. Play: one block after the other, in slow motion.

## Decision

### 1. What one sees

- The new tab Files stands between Memory and Streams.
- It has a card for every mounted disk: its directory, how full it is, what is read and written.
- Under them are the disk drivers with their numbers.
- Memory then has only memory, and Streams only streams.
- Overview gets a card Files.  It shows how full each disk is, and leads to the new tab.

### 2. The app shows the names that kappara says

"Your files" and "Programs" are the app's own words for two directories that it knows.  They go.

```objc
-	p.called.text = !strcmp(d->where, "/home") ? @"Your files, /home"
-	              : !strcmp(d->where, "/usr/bin") ? @"Programs, /usr/bin" : @(d->where);
+	p.called.text = @(d->where);
```

Every disk gets what only `/home` has today, the blocks read and written:

```objc
-	_read.text    = c ? bytes(4096 * c->read[at]) : @"–";
+	p.read.text   = c ? bytes(4096 * c->read[i]) : @"–";
```

"in memory" stays for a disk whose name begins with `ram`.  It is a warning: what is there is gone after a
restart.  kappara does not say that itself yet.  A later part changes that.

### 3. Eight keys in one row

```objc
enum { PAGE_OVERVIEW, PAGE_PROCESSOR, PAGE_SCHEDULER, PAGE_MEMORY, PAGE_FILES,
       PAGE_STREAMS, PAGE_NETWORK, PAGE_MODEL, PAGES };
```

On an iPhone that is 402 points wide, a key gets 44 points and not 50.  The words "Overview" and "Scheduler"
get about a tenth smaller.

### 4. New words in the manual, `man phone`

> The dashboard has eight screens, with keys at the bottom to choose one: Overview, CPU, Scheduler, Memory,
> Files, Streams, Network and Model.

> The screen Files of the dashboard shows every disk that is mounted: how full it is, and what is read from
> it and written to it. The command mount prints the same numbers.

## Files

| What | Files |
|---|---|
| the app | `ios/app/FilesPage.m` (new), `MemoryPage.m`, `StreamsPage.m`, `OverviewPage.m`, `Pages.h`, `Pages.m`, `Dashboard.m`, `ios/release` (48) |
| check | `tools/check-screens.py`, `tools/test-app.sh` |
| texts | `docs/APP.md`, `man/phone.txt`, `docs/ADR.md`, this ADR and its link |

The kernel is not touched.

*Found when it was built: a comment in `ios/app/Dashboard.h` has the number of each screen, so that comment
changes too.*

## Tests

No new one is written.  The two existing checks of the screens learn the new tab.  They compare each number on
the screen with kappara's answer, at GitHub, up to 26 minutes after the push.  The phone does not wait for them.

Before the version is sent: `make MODEL=none`, about 15 seconds.  It shows that the manual page has the right
form, and that no file of the app crosses the border to kappara.  The app itself is only compiled at GitHub.  If
that fails, no version goes out.

The owner checks on the phone:

1. Open Files, then type `mount`: the same disks and the same numbers.
2. `load -t 60 fs write &`, then Files: "Written now" of `/home` goes up.
3. Memory and Streams have nothing about disks any more.

## Consequences

- This part explains nothing yet.  The first picture comes with part 3.
- The app has room for four disks, as today.  kappara mounts two.
