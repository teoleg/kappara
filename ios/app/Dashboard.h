/*
 * ios/app/Dashboard.h -- how kappara is: model, processor, memory, disk, programs, power
 *
 * It asks kappara once a second, and only while it is on the screen.
 */
#import <UIKit/UIKit.h>

#import "Machine.h"
#import "ModelDownload.h"

/* While others are connected, or a test runs, the phone must not go to sleep: the app would stop. */
void keep_awake(Machine *machine);

@interface Dashboard : UIViewController
- (instancetype)initWithMachine:(Machine *)machine model:(ModelDownload *)model;
- (void)scrollBy:(int)screens;			/* for tests */
- (void)roomPressed;
@end
