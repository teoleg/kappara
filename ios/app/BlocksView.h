/*
 * ios/app/BlocksView.h -- what is in the kernel's buffers, as a drawing with a square for each
 *
 * Nothing here knows a name.  What is drawn is what kappara printed in /proc/buf a second ago, taken apart by
 * status_buf().
 */
#import <UIKit/UIKit.h>

#include "status.h"

/* A square for a block of this kind, also a small one in the map of a disk (MapView.h).  A kind looks as its place in
 * kappara's table says: so many of them have a colour, the next one is empty, and those after it are empty and have
 * gaps in their edge.  `strong`: 1, or less for a faint one.  `used`: it gets a white edge. */
enum { KINDS_WITH_COLOUR = 5 };
void square_at(CGRect r, int kind, CGFloat strong, BOOL used);

/* How big everything is in a drawing that is so wide: 1 with the letters that iOS starts with.  On a narrow phone all
 * of it is a little smaller. */
CGFloat big_for(CGFloat room);

/* A text for a drawing, and where it stands: in one line around this height.  One that is too long for it loses its
 * beginning. */
NSMutableAttributedString *text_in(NSString *text, CGFloat size, UIFontWeight weight, UIColor *colour);
void line_at(NSMutableAttributedString *text, CGFloat from, CGFloat to, CGFloat middle, NSTextAlignment at);

/* At the top stands a box for each kind of block: its colour, and how many buffers have one.  Under them is a
 * square for each buffer in the colour of its kind, with a white edge if it was used in the last second.  A tap
 * on a square shows what is in it. */
@interface BlocksView : UIView
@property (nonatomic, copy) void (^tapped)(void);	/* called when another square was chosen */
- (void)show:(const struct status_buf *)b;	/* about once a second.  NULL: nothing */
- (const struct status_block *)chosenBlock;	/* what is in the chosen one.  NULL: none was chosen, or it is empty */

/* For PlayView, which draws over this one: only the boxes and the squares, without a word between them.  Every kind that
 * show: brings has a box then, also one without a block. */
@property (nonatomic) BOOL bare;
- (CGRect)box:(int)kind;
- (CGRect)square:(int)buffer;
- (CGFloat)beside:(int)buffer;	/* here a line can go down to this square: between two columns */
@end
