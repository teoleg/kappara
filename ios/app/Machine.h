/*
 * ios/app/Machine.h -- the emulated computer, as the app sees it
 *
 * There is one, and it runs from start until kappara is halted.  Its files are in the
 * app's folder, which the Files app shows:
 *
 *   home.img         the disk with /home; made here, kappara formats it
 *   smollm2.model    the big model, if it is there
 */
#import <Foundation/Foundation.h>

@protocol MachineScreen
- (void)machineWrote:(NSData *)bytes;		/* both on the main thread */
- (void)machineStopped;
@end

@interface Machine : NSObject
@property (nonatomic, weak) id<MachineScreen> screen;
@property (nonatomic, readonly) BOOL hasModel;	/* it was there at the start */
+ (NSString *)modelFile;
- (NSString *)start;				/* nil, or what is wrong */
- (void)type:(NSData *)bytes;
@end
