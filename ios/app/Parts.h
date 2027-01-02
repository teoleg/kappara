/*
 * ios/app/Parts.h -- what the screens of the dashboard are built from: texts, cards, rows, tables
 *
 * Every text here is as big as the keys A- and A+ under the terminal made it (Charts.h).
 */
#import <UIKit/UIKit.h>

/* One line, in smaller letters if it must be. */
UILabel *label(CGFloat size, UIFontWeight weight, UIColor *colour);
/* Several lines.  Only for a text that has the whole width of its card: a text of several lines
 * wants another width after each change of its width, and two beside each other may never agree. */
UILabel *words(CGFloat size, UIColor *colour);
UILabel *note(NSString *text);			/* such a text, small and quiet */
UILabel *title(NSString *text);			/* the name of a card */

UIStackView *stack(UILayoutConstraintAxis axis, CGFloat spacing, NSArray<UIView *> *views);
UIStackView *across(NSArray<UIView *> *views);
UIStackView *down(CGFloat spacing, NSArray<UIView *> *views);
UIStackView *tiles(NSArray<UIView *> *views);	/* beside each other, each as wide as the others */
UIStackView *line(UILabel *left, UILabel *right);	/* a name on the left, a value on the right */
UIStackView *line_to(UILabel *left, UILabel *right);	/* the same for a card that leads on: with a mark */
UIView *card(NSArray<UIView *> *views);		/* its parts under each other, on a ground of its own */
UIView *small_card(NSArray<UIView *> *views);	/* for two beside each other: less room inside */
UIView *divider(void);				/* between two things that do not belong together */
UIView *rule(void);				/* a fainter one, between two parts of one thing */

/* What a stack hides it makes 0 points high.  A part with a height of its own, or one that is a
 * stack with room between its parts, cannot be that: iOS then writes into its log that rules fight,
 * and drops one of them, which one it does not say.  So such a part goes into a plain view, to which
 * its lower edge is tied by a rule that gives way, and that view is what is hidden.  A card is made
 * like this already, and a rule has a height that gives way.  A text alone needs none of it, nor
 * does a row of fill(). */
UIView *hideable(UIView *part);

/* A number with what it is above it; tile_of has a dot in the colour that the number has in the
 * picture next to it. */
UIView *tile(NSString *what, UILabel *value);
UIView *tile_of(NSString *what, UIColor *colour, UILabel *value);

/* What a colour stands for, as a text for a label: a dot in the colour, the name, and a value or
 * nil.  A hollow dot is for what has no colour in the picture: the part that is left over. */
NSAttributedString *legend(UIColor *colour, BOOL hollow, NSString *name, NSString *value);
/* The same with a square of a colour that fills boxes in a drawing. */
UIView *swatch(UIColor *fill, NSString *name);

/* A switch between a few things, one of which is chosen. */
UISegmentedControl *switch_of(NSArray<NSString *> *names, id target, SEL does);

UIButton *button(NSString *text, id target, SEL does);
void name_button(UIButton *b, NSString *text);

extern const CGFloat DIM;			/* so much is left of what cannot be used now */

/* A line with two round handles and what is between them in blue, or with one, and blue on its left (ADR-0074).  A handle
 * follows the finger that holds it, and the further that is below the line, the finer it moves. */
@interface HandleLine : UIControl
- (instancetype)initWithHandles:(int)n;
@property (nonatomic) double most;		/* the right end; the left one is 0 */
@property (nonatomic) double step;		/* a handle goes by so much, and two are so far apart; 0: as it likes */
@property (nonatomic) double from, to;		/* where the handles are; with one of them, only `to` */
@property (nonatomic) double at;		/* a white line is there; below 0: none */
@property (nonatomic, copy) void (^holds)(int handle);	/* somebody holds the first, 1, or the second, 2, and when it moves */
@property (nonatomic, copy) void (^lets)(int handle);	/* and lets it go */
- (void)names:(NSArray<NSString *> *)names;	/* of the handles, for who cannot see them */
@end

/* The card with the keys of a picture of what kappara has written down.  On the left is Play, a round key, or two of them
 * for one step back and one step on; and a word beside that.  On the right is the key that records.  They are small for a
 * finger, so the card around each belongs to it.  A bar at the bottom says how far it is. */
@interface PlayKeys : NSObject
- (instancetype)initWithName:(NSString *)name;		/* of the key that records */
@property (nonatomic, readonly) UIView *view;
@property (nonatomic, copy) void (^plays)(void);	/* called when they are tapped */
@property (nonatomic, copy) void (^records)(void);
@property (nonatomic, copy) void (^backs)(void);	/* with this the keys go by steps, and `plays` is one step on */
/* `can`: there is something to play.  `goes`: it plays now, and the key is to hold it.  `word`: or nil. */
- (void)play:(BOOL)can goes:(BOOL)goes word:(NSString *)word;
- (void)back:(BOOL)back on:(BOOL)on word:(NSString *)word;	/* by steps: is there one before, and one after? */
- (void)only:(NSString *)word;				/* there is nothing to play: only this, and the key that records */
- (void)record:(BOOL)can now:(BOOL)now;			/* `now`: it records, and the key is red */
- (void)bar:(double)part;				/* so much of a replay is over */
- (void)barFor:(NSTimeInterval)seconds;			/* it fills in red meanwhile */
/* Over the keys, while it plays: Part, which of so many steps it plays, and Speed (ADR-0074).  0: they go. */
- (void)lines:(int)steps from:(int)from to:(int)to;
@property (nonatomic, readonly) HandleLine *part, *speed;	/* there from the first time on.  speed: 0 to 1 */
@end

NSString *size(long kb);			/* 512 KB, 2.5 MB, 12 MB, 2.8 GB */
NSString *bytes(double n);			/* the same from bytes: 380 B */
NSString *count(double n);			/* a whole number: 21406 */

/* A row of two texts, and a third one in small letters under them when there is one. */
@interface DashboardRow : UIStackView
@property (nonatomic, readonly) UILabel *left, *right, *under;
@end

/* Rows of two or three texts, as many as there are now.  Rows that are too many stay, hidden. */
void fill(UIStackView *rows, NSArray<NSArray<NSString *> *> *texts);

/* The same as a table: the first text of a row takes the room that is left, and each other one
 * has the width given for its column and stands at the right end of it.  cell() is one of its
 * texts, for a colour of its own. */
void fill_table(UIStackView *rows, NSArray<NSNumber *> *widths, NSArray<NSArray<NSString *> *> *texts);
UILabel *cell(UIStackView *rows, NSUInteger row, NSUInteger column);
UIStackView *table_head(NSArray<NSNumber *> *widths, NSArray<NSString *> *names);
