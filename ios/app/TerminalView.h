/*
 * ios/app/TerminalView.h -- the screen and the keyboard
 *
 * It shows a struct vt (vt.h) and scrolls through its history.  Two fingers change the
 * size of the letters.  A long press selects a word, and more when the finger moves; then comes
 * the menu with Copy, Paste and Select All.
 */
#import <UIKit/UIKit.h>

@interface TerminalView : UIScrollView <UIKeyInput>
@property (nonatomic, copy) void (^typed)(NSData *bytes);
@property (nonatomic, readonly) BOOL showsEnd;	/* the last line can be seen */
- (void)write:(NSData *)bytes;
- (BOOL)run:(NSString *)commands;		/* type them, with \r after each; NO: a program is in the way */
@end
