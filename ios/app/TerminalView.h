/*
 * ios/app/TerminalView.h -- the screen and the keyboard
 *
 * It shows a struct vt (vt.h) and scrolls through its history.  Two fingers change the
 * size of the letters, and so does -bigger:; the app keeps the size (text_size in Charts.h).
 * A long press selects a word, and more when the finger moves; then comes the menu with Copy,
 * Paste and Select All.
 */
#import <UIKit/UIKit.h>

@class KeyRow;

@interface TerminalView : UIScrollView <UIKeyInput>
@property (nonatomic, copy) void (^typed)(NSData *bytes);
@property (nonatomic, copy) void (^resized)(int cols, int rows);	/* so many letters fit now */
@property (nonatomic, weak) KeyRow *keys;	/* its Ctrl counts for the next letter */
@property (nonatomic, readonly) BOOL showsEnd;	/* the last line can be seen */
- (void)write:(NSData *)bytes;
- (BOOL)run:(NSString *)commands;		/* type them, with \r after each; NO: a program is in the way */
- (void)bigger:(BOOL)bigger;			/* the letters, by one step */
@end
