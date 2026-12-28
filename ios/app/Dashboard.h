/*
 * ios/app/Dashboard.h -- how kappara is, a screen for each subject: overview, processor, memory,
 * streams, network, model
 *
 * It asks kappara once a second, and only while it is on the display.  The screens are in
 * Pages.h.
 */
#import <UIKit/UIKit.h>

#import "Machine.h"
#import "ModelDownload.h"

/* While others are connected, or a test runs, the phone must not go to sleep: the app would stop. */
void keep_awake(Machine *machine);

@interface Dashboard : UIViewController
- (instancetype)initWithMachine:(Machine *)machine model:(ModelDownload *)model;

/* For tests.  The screens have numbers, in the order of the keys at the bottom and of the switch
 * above the cards: 0 Overview; 1, 2 CPU; 3, 4 Memory; 5, 6 Streams; 7, 8 Network; 9, 10 Model. */
+ (int)screens;
- (NSString *)goToScreen:(int)n;		/* its name: "CPU, Threads" */
- (void)scrollBy:(int)screens;
- (void)roomPressed;
@end
