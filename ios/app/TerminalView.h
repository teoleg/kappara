/*
 * ios/app/TerminalView.h -- the screen and the keyboard
 *
 * It shows a struct vt (vt.h) and scrolls through its history.  Two fingers change the
 * size of the letters.
 */
#import <UIKit/UIKit.h>

@interface TerminalView : UIScrollView <UIKeyInput>
@property (nonatomic, copy) void (^typed)(NSData *bytes);
@property (nonatomic, readonly) BOOL showsEnd;	/* the last line can be seen */
- (void)write:(NSData *)bytes;
@end
