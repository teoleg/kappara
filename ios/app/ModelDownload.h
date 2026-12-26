/*
 * ios/app/ModelDownload.h -- fetch the big model, once
 *
 * 3 GB in two files, over Wi-Fi, from this project's releases on GitHub.  iOS does it, so it goes
 * on when the app is not on the screen.  Only a file with the right SHA-256 is kept.
 */
#import <Foundation/Foundation.h>

typedef NS_ENUM(NSInteger, ModelState) {
	ModelMissing, ModelComing, ModelChecking, ModelHere, ModelFailed
};

@interface ModelDownload : NSObject
@property (nonatomic, copy) void (^changed)(void);	/* on the main thread */
@property (nonatomic, readonly) ModelState state;
@property (nonatomic, readonly) int64_t have, size;	/* in bytes */
@property (nonatomic, readonly) NSString *problem;
- (instancetype)initWithFile:(NSString *)path;
- (void)start;
- (void)stop;
@end
