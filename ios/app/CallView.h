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

/* ---- what FileView.h draws with too ----------------------------------- */

CGFloat width_of(NSString *text, UIFont *font);
/* One line around the height `middle`, that begins at x, or `ends` there.  Is there less `room` than it needs, its letters
 * get smaller, and then it loses its middle: of a file's name one wants to see both ends.  Returns how wide it is. */
CGFloat text_at(NSString *text, CGFloat x, CGFloat middle, CGFloat room, BOOL ends, UIFont *font, UIColor *colour);
/* Up or down.  `half`: half as wide is its head. */
void arrow_at(CGFloat x, CGFloat from, CGFloat to, CGFloat half, CGFloat wide, UIColor *colour);
