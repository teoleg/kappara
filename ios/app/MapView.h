/*
 * ios/app/MapView.h -- the disks that are mounted, with a map of each
 *
 * Nothing here knows a name.  What is drawn is what kappara printed in /proc/extents a second ago, taken apart by
 * status_extents().
 */
#import <UIKit/UIKit.h>

#include "status.h"

/* Two disks stand side by side, each with its driver, its name, how full it is, and a map: the disk in parts of the
 * same size.  A part has the colour of what most of its blocks in use are for, which is the colour that a buffer with
 * such a block has (BlocksView.h), and is empty when none of them is in use.  It is bright when one of its blocks is
 * also in a buffer. */
@interface MapView : UIView
/* About once a second: the disks, and what was in the buffers then.  NULL: nothing. */
- (void)show:(const struct status_extents *)e with:(const struct status_buf *)b;
- (void)ring:(const struct status_block *)block;	/* around the part with this block.  NULL: around none */

/* For PlayView, which draws over this one: where a line can go from the driver of a disk to a block on it. */
struct map_way {
	CGRect  driver, part;		/* the box of the one, and the part that has the other */
	CGPoint down;			/* between the disk's name and how full it is, down to just over the map, */
	CGFloat beside;			/* and here on down between two columns */
};
- (BOOL)way:(struct map_way *)w to:(const struct status_block *)block;	/* NO: this disk has no map */
@end
