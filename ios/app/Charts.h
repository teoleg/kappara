/*
 * ios/app/Charts.h -- the graph and the bars on the dashboard, the app's colours, and how big letters are
 */
#import <UIKit/UIKit.h>

/* On a dark ground, always: the terminal is dark too. */
UIColor *page_colour(void), *card_colour(void), *text_colour(void), *quiet_colour(void);
UIColor *line_colour(void), *accent_colour(void), *second_colour(void), *third_colour(void), *fourth_colour(void);
UIColor *fifth_colour(void);
UIColor *good_colour(void), *warning_colour(void);

/* 1: 46 letters go across a phone held upright, and 80 across an iPad.  What the user chose last, which the
 * app keeps; before that what the user set for all apps in iOS. */
CGFloat text_size(void);
void set_text_size(CGFloat size);
CGFloat text_scale(void);		/* for text that is not in the terminal: it follows, but not as far */

BOOL on_ipad(void);
/* On an iPad everything on the dashboard is so many times as big (ADR-0073).  On an iPhone this is 1. */
CGFloat screen_scale(void);

/* The last minute as a line: a share from 0 to 1, or bytes a second in and out as two lines on one
 * scale that fits them, or an amount of bytes on such a scale.  A finger that stays on it reads a
 * value. */
@interface LoadView : UIView
@property (nonatomic) BOOL plain;			/* a small one: no words, no finger */
- (void)add:(double)share;				/* one each second */
- (void)addReceived:(double)received sent:(double)sent;	/* or, in another picture, this */
- (void)addAmount:(double)bytes;			/* or this */
- (void)clear;
@end

/* A share from 0 to 1 as a bar. */
@interface MeterView : UIView
@property (nonatomic) double share;
@end

/* Amounts beside each other as columns, with a short name under each, or under some when there is no room for
 * all.  A column with the amount `full` is as high as the picture, if none is higher. */
@interface ColumnsView : UIView
- (void)show:(NSArray<NSNumber *> *)amounts names:(NSArray<NSString *> *)names full:(double)full;
@end

/* Parts of one whole as a bar: each a share from 0 to 1, in its colour, in the order given. */
@interface PartsView : UIView
@property (nonatomic) BOOL bare;	/* nothing under the parts: the bar is as long as they are */
@property (nonatomic) BOOL showsLast;	/* the last part is to be seen when there is any of it: 2 points wide at least */
- (void)show:(NSArray<NSNumber *> *)shares colours:(NSArray<UIColor *> *)colours;
@end
