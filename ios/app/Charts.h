/*
 * ios/app/Charts.h -- the two pictures on the dashboard, the app's colours, and how big letters are
 */
#import <UIKit/UIKit.h>

/* On a dark ground, always: the terminal is dark too. */
UIColor *page_colour(void), *card_colour(void), *text_colour(void), *quiet_colour(void);
UIColor *line_colour(void), *accent_colour(void), *second_colour(void);
UIColor *good_colour(void), *warning_colour(void);

/* 1: 46 letters go across a phone held upright.  What the user chose last, which the app keeps; before
 * that what the user set for all apps in iOS. */
CGFloat text_size(void);
void set_text_size(CGFloat size);
CGFloat text_scale(void);		/* for text that is not in the terminal: it follows, but not as far */

/* The last minute as a line: a share from 0 to 1, or bytes a second in and out as two lines on one
 * scale that fits them.  A finger that stays on it reads a value. */
@interface LoadView : UIView
- (void)add:(double)share;				/* one each second */
- (void)addReceived:(double)received sent:(double)sent;	/* or, in another picture, this */
- (void)clear;
@end

/* A share from 0 to 1 as a bar. */
@interface MeterView : UIView
@property (nonatomic) double share;
@end
