/*
 * ios/app/SchedulerView.h -- the run queues of kappara as a drawing in which its threads move
 *
 * The cores are at the top, and under them a lane for the queue of each priority.  A thread is a
 * ball with its number.  What is where, and how it gets there, is in runq.c.
 */
#import <UIKit/UIKit.h>

#include "runq.h"
#include "status.h"

@interface SchedulerView : UIView
- (void)play:(const struct runq_record *)r;	/* now, or when the one that is on has ended */
@property (nonatomic, readonly) BOOL hasNext;	/* one waits for that */
@property (nonatomic, readonly) double left;	/* seconds of the one that is on */
@property (nonatomic, readonly) const struct runq *replay;
@property (nonatomic, copy) void (^moved)(void);	/* another moment has begun */
@property (nonatomic) BOOL stands;		/* it stands still, until this is NO again */
/* Which threads there are: their names, and which of them are the kernel's. */
- (void)threads:(const struct status *)s;
- (void)clear;					/* nothing to see, and it costs nothing */
@end
