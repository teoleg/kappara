/*
 * ios/app/SchedulerView.h -- the run queues of kappara as a drawing in which its threads move
 *
 * At the top is a box for each kind of interrupt.  Under them are the cores, then the lanes of those that
 * are ready, and at the bottom those that sleep.  With the scheduler of System V a lane is the queue of a
 * priority, and with EEVDF it says how much time those in it are owed.  A thread is a ball with its number,
 * and a core with nothing to do shows its idle thread as a ring.  When an interrupt stops a core in a
 * snapshot, its handler is there, a yellow ball with a flash (ADR-0047), and the threads that it woke have a
 * yellow ring (ADR-0052).  A scheduler that does not run is grey, with nobody in it.  What is where, and how
 * it gets there, is in runq.c.
 */
#import <UIKit/UIKit.h>

#include "runq.h"

@interface SchedulerView : UIView
/* How it is now: the threads go there.  `all` are those of ps, without the idle threads. */
- (void)now:(const struct runq_record *)r threads:(const struct runq_thread *)all count:(int)n;
/* A snapshot, in slow motion. */
- (void)play:(const struct runq_record *)r threads:(const struct runq_thread *)all count:(int)n;
@property (nonatomic, readonly) const struct runq *shown;	/* what the drawing shows */
@property (nonatomic, copy) void (^moved)(void);	/* another moment of a replay has begun */
@property (nonatomic, copy) void (^drew)(void);		/* another picture, as long as something changes */
@property (nonatomic) BOOL stands;		/* it stands still, until this is NO again */
@property (nonatomic, readonly) double cost;	/* so many ms of work a picture is, since play: */
/* The names of the threads by their numbers.  A replay has those of its snapshot: a number that is
 * free again is given to another thread. */
@property (nonatomic, copy) NSDictionary<NSNumber *, NSString *> *called;
@property (nonatomic) int eevdf;		/* the lanes have the names for this scheduler: that of the last now:
						 * or play: */
@property (nonatomic) BOOL off;			/* the scheduler with these lanes does not run */
- (void)idle:(int)tid on:(int)core;		/* the thread of a core with nothing to do */
/* This box is for the interrupts with this name and this number; below 0: they have no handler.  In the last second
 * so many came; below 0: nobody knows. */
- (void)interrupts:(double)times number:(int)irq from:(const char *)name in:(int)box;
- (void)clear;					/* nothing to see, and it costs nothing */
@end
