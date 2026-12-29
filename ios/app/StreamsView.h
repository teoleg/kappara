/*
 * ios/app/StreamsView.h -- the open streams of kappara as a drawing
 *
 * A stream is what a program has open on a device that is built from STREAMS: a stream head at the
 * top, modules that were pushed on it, and a driver at the bottom.  kappara lists the open ones
 * in /proc/streams, and status.c puts those with the same pieces together as one kind.
 */
#import <UIKit/UIKit.h>

#include "status.h"

/* What a piece of a stream is.  The boxes of the drawing have the colour of it. */
enum { PIECE_HEAD, PIECE_MODULE, PIECE_DRIVER };
UIColor *piece_colour(int what);

/* One drawing for each kind of open stream, not for each stream: its name, how many are open, and
 * its pieces from the stream head down.  Kinds that end in a driver which has other streams
 * linked under it, a multiplexor, are drawn as one: side by side above that driver, and under
 * it what is linked there.
 *
 * Nothing here knows a name.  What is drawn is what kappara printed a second ago, so a module
 * that was pushed in the shell is in the drawing a second later.  A kind that came while the
 * drawing was looked at has a ring for some seconds, and stands behind the others, so that
 * nothing else moves. */
@interface StreamsView : UIView
- (void)show:(const struct status *)s;		/* once a second */
- (void)clear;					/* kappara is off, or another one began */
@end

/* Names as small boxes, as many in a row as fit; some of them filled. */
@interface ChipsView : UIView
- (void)show:(NSArray<NSString *> *)names filled:(NSSet<NSString *> *)filled;
@end
