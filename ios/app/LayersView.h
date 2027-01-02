/*
 * ios/app/LayersView.h -- what a read of each kind of file goes through, as a drawing
 *
 * Nothing here knows a name.  What is drawn is what kappara printed in /proc/layers a second ago, taken
 * apart by status_layers().
 */
#import <UIKit/UIKit.h>

#include "status.h"

/* A column for each kind of file: the directories, how many files there are, and under them the layers, from
 * the one that programs call down to the disk.  In each box stands the kernel's function that reads there.
 * Columns beside each other that go through the same layer have one box for it. */
@interface LayersView : UIView
- (void)show:(const struct status_layers *)l;	/* NULL: nothing */
@end

/* A disk in a drawing: its name, and how big it is, if that is known. */
void disk_at(CGRect r, const struct status_layer *l, CGFloat big);
