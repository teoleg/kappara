/*
 * ios/app/KeyRow.h -- the keys under the terminal
 *
 * Above, two folders to go to, the dashboard, and the size of the letters.  Below, the keys that an
 * iPhone's keyboard does not have, and the one that shows and hides that keyboard.
 */
#import <UIKit/UIKit.h>

@interface KeyRow : UIView
@property (nonatomic) BOOL control;			/* Ctrl is held for the next letter */
/* `pressed` gets what to type, or what to do: that begins with @ (main.m). */
- (instancetype)initWithPressed:(void (^)(NSString *what))pressed;
@end
