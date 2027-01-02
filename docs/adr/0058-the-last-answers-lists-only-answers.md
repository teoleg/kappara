---
id: ADR-0058
title: '"The last answers" lists only answers'
status: accepted
date: 2027-01-01
paths:
  - "ios/emu/model.c"
  - "ios/app/ModelPage.m"
---

# ADR-0058: "The last answers" lists only answers

## Context

The owner, with a picture of the tab Model: "model stats stop show stats?".

The card "The last answers" has room for four.  Every text that the model gets counts as an answer there, also
one that it only reads.  `test model`, which `test all` runs too, gives it 46 to 86 short texts and wants no
answer.  Each of them pushes an answer out of the card.

## Decision

A text comes into the list when the model writes its first token for it.  In `ios/emu/model.c`:

```c
 	if (piece_of != text) {		/* another text */
-		memmove(work.last + 1, work.last, …);
-		work.pieces++;
+		memset(&piece, 0, sizeof piece);
 		piece_of = text;
 	}
+	if (!piece.wrote) return;	/* only read: no answer */
```

After that it is counted as today.  The numbers above the list stay as they are.

## Files

`ios/emu/model.c`, a comment in `ios/emu/emu.h`, one sentence in `docs/APP.md`, `ios/release` (53),
`docs/ADR.md`, this ADR and its link.

## Tests

No new one.  `make MODEL=none`, 15 seconds, shows that it compiles.
*When it was built: plain `make` compiles only the kernel, so `make MODEL=none build/emu` was run too.  That
compiles the app's machine.*

The owner checks: ask `tellme` something, then run `test model`.  The list must stay as it was.

## Consequences

While the model still reads a question, the list does not have it yet.  It comes with the first word.
