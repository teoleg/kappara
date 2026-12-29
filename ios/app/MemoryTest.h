/*
 * ios/app/MemoryTest.h -- the test in memtest.h, for the dashboard
 *
 * There is one.  It goes on when the dashboard is closed, and ends when the app is left:
 * iOS stops the app then, and the times would mean nothing.
 */
#import <Foundation/Foundation.h>

@interface MemoryTest : NSObject
@property (nonatomic, readonly) BOOL works;		/* it is running */
@property (nonatomic, readonly) int percent;
@property (nonatomic, readonly) NSString *result;	/* in a sentence, nil: none yet */
@property (nonatomic, readonly) NSArray<NSArray<NSString *> *> *rows;	/* the numbers */
@property (nonatomic, copy) void (^ended)(void);	/* on the main thread */
+ (instancetype)shared;
- (void)start;
@end
