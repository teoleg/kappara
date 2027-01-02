/*
 * ios/app/KeyRow.h -- the keys under the terminal
 *
 * Above, two folders to go to, the word tellme, the size of the letters, a wheel for the dashboard,
 * and Enter, which so stays when the keyboard is hidden.  Below, the keys that an iPhone's keyboard
 * does not have, and the one that shows and hides that keyboard.
 */
#import <UIKit/UIKit.h>

@interface KeyRow : UIView
@property (nonatomic) BOOL control;			/* Ctrl is held for the next letter */
/* `pressed` gets what to type, or what to do: that begins with @ (main.m). */
- (instancetype)initWithPressed:(void (^)(NSString *what))pressed;
@end

UIColor *key_colour(void);			/* what a key lies on */
