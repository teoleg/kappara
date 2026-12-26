/*
 * ios/app/Machine.h -- the emulated computer, as the app sees it
 *
 * There is one.  Its files are in the app's folder, which the Files app shows:
 *
 *   home.img         the disk with /home; made here, kappara formats it
 *   gemma4.model     the language model, if it is there, and gemma4.model.2, its table
 */
#import <Foundation/Foundation.h>

#include "status.h"

/* What the model does, how many tokens that were so far, and how many a second it read and wrote
 * lately, 0: not known yet. */
struct model_now {
	enum { ModelIdle, ModelReads, ModelWrites } does;
	int    tokens;
	double reads, writes;
};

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
@property (nonatomic, readonly) struct model_now model;

/* What computes the model: the loops that cmd/bigmodel.h was built with for this chip, and on how
 * many threads; nil when there is no model.  And the processor that kappara's programs find, which
 * is the emulator's and not this chip. */
@property (nonatomic, readonly) NSString *modelLoops, *processor;

/* The terminal has so many columns and rows. */
- (void)windowIs:(int)cols by:(int)rows;
@end
