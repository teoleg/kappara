/*
 * ios/app/Dashboard.h -- how kappara is, a screen for each subject: overview, processor, scheduler,
 * memory, files, streams, network, model
 *
 * It asks kappara once a second, and only while it is on the display.  The screens are in
 * Pages.h.
 */
#import <UIKit/UIKit.h>

#import "Machine.h"
#import "ModelDownload.h"

/* While others are connected, a replay goes on, or a test runs, the phone must not go to sleep: the app would stop. */
void keep_awake(Machine *machine);

@interface Dashboard : UIViewController
- (instancetype)initWithMachine:(Machine *)machine model:(ModelDownload *)model;

/* For tests.  The screens have numbers, in the order of the keys at the bottom and of the switch
 * above the cards: 0 Overview; 1, 2 CPU; 3 Scheduler; 4, 5 Memory; 6, 7, 8 Files; 9, 10 Streams;
 * 11, 12 Network; 13, 14 Model. */
+ (int)screens;
- (NSString *)goToScreen:(int)n;		/* its name: "CPU, Threads" */
- (void)scrollBy:(int)screens;
- (void)roomPressed;
- (void)recordPressed;				/* the two keys of the screen on the display: Snapshot or Record, */
- (void)playPressed;				/* and Play */
- (void)otherTab;				/* of the screen Scheduler */
- (void)schedulerPressed;			/* the key on Overview, which asks first */
- (void)choose:(BOOL)eevdf;			/* the scheduler, as when one says yes there */
/* What the last of these began has been seen: kappara was asked some times since, a record is there, and its
 * replay is over its first moment.  How long that takes depends on how busy the Mac is. */
@property (nonatomic, readonly) BOOL ready;
@end
