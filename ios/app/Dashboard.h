/*
 * ios/app/Dashboard.h -- how kappara is: model, processor, memory, disk, programs, power
 *
 * It asks kappara once a second, and only while it is on the screen.
 */
#import <UIKit/UIKit.h>

#import "Machine.h"
#import "ModelDownload.h"

@interface Dashboard : UIViewController
- (instancetype)initWithMachine:(Machine *)machine model:(ModelDownload *)model;
@end
