/*
 * ios/app/CallView.h -- one read() or write() from top to bottom and back, as a drawing
 *
 * Nothing here knows a name.  What is drawn is one step of a record that kappara printed in /proc/bio, taken apart by
 * status_bio() and status_sight().
 */
#import <UIKit/UIKit.h>

#include "status.h"

/* At the top stands the program, under it the layers of the kernel, and the disk.  On the left the calls go down, on the
 * right the answers come back up.  Each arrow has the number of its step, and beside it stands what is handed over.
 * Yellow is the step that one sees, and the box that is at work in it.  What was before is a darker yellow, and what comes
 * later is grey.  Where the way does not go, all is faint.  Under the drawing stands what happens in this step.
 *
 * It is as high as the highest step of the whole record needs.  So the keys under it stay under the finger. */
@interface CallView : UIView
- (void)take:(const struct status_calls *)r;	/* another record, which has to stay where it is; NULL: none */
- (void)show:(int)call step:(int)step;		/* the first call is 0, and its first step 1 */
@end
