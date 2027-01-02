---
id: ADR-0073
title: The app fills the iPad, and the replay runs slower
status: accepted
date: 2027-01-01
paths:
  - "ios/app/Charts.m"
  - "ios/app/Dashboard.m"
  - "ios/app/Parts.m"
  - "ios/app/SchedulerView.m"
  - "ios/app/runq.c"
  - "ios/Info.plist"
---

# ADR-0073: The app fills the iPad, and the replay runs slower

*Two texts became one.  The owner, 2027-01-01: "i need both features 73 should have inckude all".  The number 0072 was the
slower replay alone, and is not used.*

## Context

- The owner: "testing on ipad mini sizing not good".  The app tells Apple that it is only for iPhones.  So the iPad gives it
  the size of a small iPhone SE, as worked out from the owner's picture, and magnifies that.
- That size is too short for Scheduler, so its two keys end up behind the menu.
- The owner: "slow down a little scheduler snapshot replay too fast cant really follow".  Play shows a second in 26 seconds at
  most.

```
now                 then
┌──────────────┐    ┌──────────────┐
│▒▒ cores    ▒▒│    │    cores     │
│▒▒ queues   ▒▒│    │    queues    │
│▒▒ core time▒▒│    │   core time  │
│▒▒ menu     ▒▒│    │ Snapshot Play│
│▒▒          ▒▒│    │     menu     │
└──────────────┘    └──────────────┘
```

## Decision

### 1. The app is for both

In the project file:

```
-TARGETED_DEVICE_FAMILY = 1;
+TARGETED_DEVICE_FAMILY = "1,2";
```

An iPad app in a window has to allow all four directions
([Apple](https://developer.apple.com/documentation/uikit/uiviewcontroller/supportedinterfaceorientations.md)), so
`Info.plist` gets them for the iPad only.

### 2. One number makes everything on the dashboard bigger

Letters, drawings, charts and keys.  It is how many times an iPhone's screen fits into the iPad's, 1.3 on an iPad mini.  On an
iPhone it is 1, so nothing changes there.

```objc
CGFloat screen_scale(void)
{
	if (!on_ipad()) return 1;
	return MAX(1, MIN(narrow / 402, tall / 874));
}
```

### 3. The terminal starts with 80 columns on an iPad

On an iPhone it has 46.  The letters are then about as big as there.  Pinching still changes them.

### 4. An iPad is called iPad

Where the app says "This iPhone", it says "This iPad" there.  iOS knows the word: `UIDevice.currentDevice.model`.

### 5. In a replay every moment takes half as long again

The same moments as today, in 39 seconds at most.  The live picture keeps its speed.

*Changed by [ADR-0074](0074-snapshot-records-everything.md) on 2027-01-01: Play shows every step, each twice as long as in
2.0.63, and a line says how fast.  The 39 seconds are gone.*

```c
 #define PACE		1.4
+#define REPLAY		(PACE / 1.5)	/* the same in a replay, which somebody wants to follow */
-#define LONGEST		26.0		/* seconds that a replay may take */
+#define LONGEST		39.0		/* seconds that a replay may take */
```

### Not in this part

Two columns side by side when the iPad is turned.  There one scrolls, as on an iPhone.

## Files

| What | Files |
|---|---|
| project | `ios/kappara.xcodeproj/project.pbxproj`, `ios/Info.plist`, `ios/release` (64) |
| the number | `ios/app/Charts.m`, `Charts.h` |
| sizes | `ios/app/Dashboard.m`, `Parts.m`, `SchedulerView.m`, `SchedulerPage.m`, `FileView.m`, `CallView.m`, `LayersView.m`, `StreamsView.m`, `MemoryPage.m`, `ProcessorPage.m`, `NetworkPage.m`, `OverviewPage.m`, `ModelPage.m`, `TerminalView.m` |
| the replay | `ios/app/runq.c` |
| tests | `tools/test-status.c`, `tools/test-app.sh` |
| texts | `docs/APP.md`, `docs/APPSTORE.md`, `docs/BUILDING.md`, `docs/ADR.md`, a line in ADR-0052, this ADR and its link |

## Tests

1. The compiler reads the changed files here: seconds.
2. `make check-status` here, under a minute.  It plays real pieces of both schedulers and looks at each picture.
3. At GitHub, one more start on a simulated iPad mini, with pictures of the terminal, Scheduler and Files.  Claude looks at
   them.  About 5 more minutes, as a guess, and the version does not wait for it.
4. The owner looks at it on the iPad.

## Consequences

- Once a version for the iPad has been in the App Store, the iPad cannot be taken out again, as
  [developers report](https://developer.apple.com/forums/thread/36520).  The versions so far are only for TestFlight.
- The App Store will also want
  [at least one picture of a 13-inch iPad](https://developer.apple.com/help/app-store-connect/reference/app-information/screenshot-specifications/).
- Who makes the window smaller on the iPad keeps letters as big, and scrolls.

## Alternatives

- **Only point 1.**  The app fills the screen, but drawings and letters stay as small as on a phone, with a lot of empty space
  around them.
- **The replay twice as slow.**  Up to 52 seconds.

## When it was built

- **Tests 1 and 2** passed.  Five replays took 35 to 39 seconds.
- `UIScreen.mainScreen` ends with iOS 26, so the size of the screen comes from the window's scene.
- A text in the drawing of Scheduler is a picture of its letters.  Made 1.3 times bigger it would not be sharp, so there it
  gets that many more pixels.
- The keys under the terminal and the line above it are as they were, but the letters of that line grow with those of the
  dashboard.
