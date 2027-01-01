/*
 * ios/app/PlayView.h -- the way of each block in a record of kappara, one after the other, slowly
 *
 * Nothing here knows a name, and nothing moves that kappara did not write down.  The steps are those of /proc/bio, taken
 * apart by status_bio().  The file system and the functions have their names from /proc/layers.
 */
#import <UIKit/UIKit.h>

#include "status.h"

/* From the top: the programs; the file system, with a box for each kind of block; the buffers; the disks.  A yellow line
 * goes from the program that asked for a block to the box of its kind and to its buffer, and when it was not in memory,
 * or is written, on to the driver and the disk.  Then the block itself moves: up when it is read, down when it is
 * written. */
@interface PlayView : UIView
/* What it is to play: a record, and how the kinds of blocks, the layers and the disks were when it ended. */
- (void)take:(const struct status_bio *)r kinds:(const struct status_buf *)b layers:(const struct status_layers *)l
        maps:(const struct status_extents *)e;
- (void)play;					/* from the first step */
- (void)stop;					/* its clock holds on to this view, so it must not be left behind */
@property (nonatomic) BOOL stands;		/* it stands still, until this is NO again */
@property (nonatomic, readonly) int step;	/* the one that it shows, from 1, */
@property (nonatomic, readonly) int steps;	/* and how many there are */
@property (nonatomic, readonly) BOOL drawn;	/* the whole line of this step is there */
@property (nonatomic, readonly) double done;	/* so much of all steps is over.  At 1 its clock stops */
@property (nonatomic, copy) void (^drew)(void);	/* called after each picture */
@end
