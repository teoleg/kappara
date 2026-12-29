---
id: ADR-0031
title: Floating point in every program, without a flag
status: accepted
date: 2026-12-28
paths:
  - "tools/kappara-cc.in"
  - "lib/libc/include/stdio.h"
  - "lib/libc/include/stdlib.h"
  - "lib/libc/include/math.h"
  - "lib/libc/src/printf.c"
  - "lib/libc/src/varargs.c"
  - "lib/libc/src/strtod.c"
  - "lib/libm/**"
---

# ADR-0031: Floating point in every program, without a flag

## Context

The owner, 2026-12-27: "why no floting point in user spce? thought it been fixd when we started to
deal with models".

The kernel's part is done.  Since ADR-0002 it keeps the floating-point registers of every thread that
uses them, and `modeld` calculates with them.  But who writes a program meets three gaps:

- `kappara-cc` refuses `float` and `double` without the flag `--fp`.
- `printf` has no `%f`, and nothing reads a number such as 3.14.
- There is no `<math.h>`: no `sqrt`, no `sin`, no `exp`.

## Decision

1. **No flag.**  `kappara-cc` compiles a file with whole numbers only, as today.  When the compiler
   refuses, `kappara-cc` compiles it again with floating point allowed, and shows the messages of that.
   `--fp` stays and leaves out the first attempt.  Only gcc refuses, on a Mac too.  With another
   compiler, named by `KAPPARA_CC`, floating point is always allowed.
2. **`printf` and its family write `%f`, `%e` and `%g`**, rounded as C wants it.  `strtod` and `atof`
   read such numbers.
3. **`libc.so` has `printf` twice**, for whole numbers as today, and with floating point.  A `printf`
   that can take a `double` saves the floating-point registers at its beginning, so with only one of
   them every program would pay for registers that it never uses.  `<stdio.h>` chooses by what the
   compiler was allowed, as the headers of Solaris choose between `fopen` and `fopen64`.  A program
   notices nothing of this.
4. **`<math.h>` comes from fdlibm**, the library that Sun wrote in 1993 and gave away.  The ones of BSD
   and of Java come from it too.  It goes into `libc.so`.

## Consequences

- An ordinary C program with `double` builds with `kappara-cc prog.c -o prog` and runs.
- A program without floating point costs what it costs today.
- A file with floating point is compiled twice, which takes a moment longer.
- `libc.so` gets bigger.  It has 25 KB now; how much it grows is measured when it is built.
- Programs that exist go on running: no name in `libc.so` and no system call changes.
- It is done when `printf` writes the same as the PC's for a million random numbers, when the functions
  of `<math.h>` differ from the PC's in the last digit at most, and when `make smoke-sdk` builds and runs
  such a program.
- *Found when it was built, 2026-12-28:*
  - *`printf` wrote the same as the PC's for all of 2.8 million random numbers.  `strtod` read them the
    same, but for one hexadecimal number where the PC's library is wrong.  `make smoke-sdk` runs such a
    program, and the app's emulator gives the same numbers.*
  - *`<math.h>`, up to 12 million numbers for each function: most are the PC's or one unit in the last
    place beside it.  `cosh`, `sinh`, `log10`, `pow`, `cbrt`, `tanh`, `erfc` and `tgamma` are 2 to 6 units
    beside it, more than this decision asked for.  Against exact values kappara's are wrong by 3.3 units
    at most, and the PC's by 5.9.*
  - ***Not met:** `lgamma` below 0, near the places where it is 0.  There only about 10 of 16 digits are
    right.  The PC's library repairs this with code under the LGPL, which cannot go into this one.*
  - *`libc.so` has 79 KB.  Every program has its own copy in memory, so **a program without floating point
    costs more than before after all**: 52 KB, beside the 2.1 MB that it takes anyway, and about 2% more
    time to start.  Its registers cost nothing.*
  - *The comparison found three faults in BSD's files, in `remainder`, `remquo` and `tgamma`.  They are
    repaired, and "kappara:" marks them.*
  - *One case still needs `--fp`.  [`DEVELOP.md`](../DEVELOP.md) says which.*
  - *`nm`, `ldd`, `objdump` and `dlopen` read 64 KB of a file at most, and `libc.so` is bigger now.  They
    read 256 KB now, and `dlopen` 128 KB.*

## Alternatives

- **Allow floating point in all programs**, as other Unix systems do.  Simpler.  But the compiler then
  uses these registers for other things too, such as copying memory.  Tried on 45 files of `cmd/` and the
  library, 14 used them without calculating with them, and still 8 with the option that forbids most of
  it (`+nosimd`).  Each such thread has 528 bytes more to save, which ADR-0002 avoids.
- **Keep the flag** and explain it better.  Then the first program with a `double` still fails.
- **Functions of our own for `<math.h>`.**  `cmd/maths.h` has an `exp` that is good enough for the model.
  Right to the last digit for every number is long work that Sun has done.
