/*
 * ios/app/Charts.h -- the two pictures on the dashboard, and its colours
 */
#import <UIKit/UIKit.h>

/* On a dark ground, always: the terminal is dark too. */
UIColor *page_colour(void), *card_colour(void), *text_colour(void), *quiet_colour(void);
UIColor *line_colour(void), *accent_colour(void), *good_colour(void), *warning_colour(void);

/* A share from 0 to 1 as a line of the last minute.  A finger that stays on it reads a value. */
@interface LoadView : UIView
- (void)add:(double)share;			/* one each second */
- (void)clear;
@end

/* A share from 0 to 1 as a bar. */
@interface MeterView : UIView
@property (nonatomic) double share;
@end
