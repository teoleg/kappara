/*
 * ios/app/TerminalView.h -- the screen and the keyboard
 *
 * It shows a struct history (history.h) and scrolls through it.  Two fingers change the
 * size of the letters, and so does -bigger:; the app keeps the size (text_size in Charts.h).
 * A long press selects a word, and more when the finger moves; then comes the menu with Copy,
 * Paste and Select All.  It has two looks, and as many letters fit in both.
 */
#import <UIKit/UIKit.h>

@class KeyRow;

@interface TerminalView : UIScrollView <UIKeyInput>
@property (nonatomic, copy) void (^typed)(NSData *bytes);
@property (nonatomic, copy) void (^resized)(int cols, int rows);	/* so many letters fit now */
@property (nonatomic, weak) KeyRow *keys;	/* its Ctrl counts for the next letter */
@property (nonatomic, readonly) BOOL showsEnd;	/* the last line can be seen */
@property (nonatomic) BOOL green;		/* the look of the PDP-11's time: green letters made of dots */
@property (nonatomic, readonly) double took;	/* the last picture of it: milliseconds */
- (void)write:(NSData *)bytes;
- (BOOL)run:(NSString *)commands;		/* type them, with \r after each; NO: a program is in the way */
- (void)bigger:(BOOL)bigger;			/* the letters, by one step */
@end

UIColor *terminal_green(void);			/* the letters of the green look */
