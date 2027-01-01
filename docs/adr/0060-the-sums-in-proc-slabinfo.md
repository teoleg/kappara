---
id: ADR-0060
title: The sums in /proc/slabinfo stand under their columns
status: accepted
date: 2027-01-01
paths:
  - "uts/os/fs/procfs.c"
---

# ADR-0060: The sums in /proc/slabinfo stand under their columns

## Context

GitHub's tests of 2.0.53 and 2.0.54 stop at `cat /proc/slabinfo`.  Its last row is 47 letters wide, and the phone's
window has 46.  The two sums in that row stand 8 columns too far to the right.  The fault is old.

## Decision

```c
-	       "NAME           OBJSZ   USED   FREE  TOTAL  SLABS    KB\n");
+	       "NAME          OBJSZ   USED   FREE  TOTAL  SLABS    KB\n");

-	pb_str(&slab_pb, "                                                ");	/* 48 blanks */
+	pb_pad_str(&slab_pb, "", 40);		/* under SLABS and KB */
```

The words of the first row stood one column too far to the right, so they move too.

## Files

`uts/os/fs/procfs.c`, the example in `docs/PROCFS.md`, `docs/ADR.md`, this ADR and its link.

It gets no version of its own.  The next one brings it.

## Tests

1. `make MODEL=none`, about 15 seconds.  It shows that kappara compiles.
2. `tools/test-window.py`, about 15 seconds: the check that stopped at GitHub.

## Consequences

GitHub's tests get past this point again.  What comes after it there, for example `test all`, is looked at again.
