/*
 * ios/app/Machine.h -- the emulated computer, as the app sees it
 *
 * There is one.  Its files are in the app's folder, which the Files app shows:
 *
 *   home.img         the disk with /home; made here, kappara formats it
 *   smollm2.model    the big model, if it is there
 */
#import <Foundation/Foundation.h>

#include "status.h"

@protocol MachineScreen
- (void)machineWrote:(NSData *)bytes;		/* both on the main thread */
- (void)machineStopped;
@end

@interface Machine : NSObject
@property (nonatomic, weak) id<MachineScreen> screen;
@property (nonatomic, readonly) BOOL isOn;
@property (nonatomic, readonly) BOOL hasModel;		/* it was there at the start */
@property (nonatomic, readonly) NSTimeInterval onFor;	/* seconds since the start */
+ (NSString *)modelFile;
- (NSString *)start;				/* nil, or what is wrong */
- (void)type:(NSData *)bytes;

/* Ask kappara to switch itself off, as its command `halt` does.  If it does not react, it is
 * stopped all the same.  Then machineStopped comes, or it starts again. */
- (void)switchOff;
- (void)restart;

/* Other computers may use telnet and FTP, as long as the app is open.  `guests` is this phone's address
 * for them; nil: they may not, or there is no Wi-Fi.  Returns NO when it did not work. */
@property (nonatomic, readonly) NSString *guests;
- (BOOL)letGuestsIn:(BOOL)on;

/* What kappara's /proc says; ok is NO when it did not answer.  On the main thread, later. */
- (void)status:(void (^)(BOOL ok, struct status s))then;
/* How many tokens a second the model reads and writes, 0: not known yet.  YES: it works. */
- (BOOL)modelReads:(double *)reads writes:(double *)writes;
@end
