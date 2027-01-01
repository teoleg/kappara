/*
 * ios/app/BlocksView.h -- what is in the kernel's buffers, as a drawing with a square for each
 *
 * Nothing here knows a name.  What is drawn is what kappara printed in /proc/buf a second ago, taken apart by
 * status_buf().
 */
#import <UIKit/UIKit.h>

#include "status.h"

/* At the top stands a box for each kind of block: its colour, and how many buffers have one.  Under them is a
 * square for each buffer in the colour of its kind, with a white edge if it was used in the last second.  A tap
 * on a square shows what is in it. */
@interface BlocksView : UIView
- (void)show:(const struct status_buf *)b;	/* about once a second.  NULL: nothing */
@end
