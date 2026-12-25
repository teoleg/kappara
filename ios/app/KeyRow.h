/*
 * ios/app/KeyRow.h -- the keys that an iPhone's keyboard does not have, in a row above it
 */
#import <UIKit/UIKit.h>

@interface KeyRow : UIInputView
@property (nonatomic) BOOL control;			/* Ctrl is held for the next letter */
- (instancetype)initWithKeys:(void (^)(NSString *bytes))pressed hide:(void (^)(void))hide;
@end
