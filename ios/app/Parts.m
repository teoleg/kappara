/*
 * ios/app/Parts.m -- what the screens of the dashboard are built from: texts, cards, rows, tables
 */
#import "Parts.h"
#import "Charts.h"

#include <math.h>

UILabel *label(CGFloat size, UIFontWeight weight, UIColor *colour)
{
	UILabel *l = [UILabel new];
	l.font = [UIFont monospacedDigitSystemFontOfSize:size * text_scale() weight:weight];
	l.textColor = colour;
	l.adjustsFontSizeToFitWidth = YES;
	l.minimumScaleFactor = 0.6;
	return l;
}

UILabel *words(CGFloat size, UIColor *colour)
{
	UILabel *l = label(size, UIFontWeightRegular, colour);
	l.adjustsFontSizeToFitWidth = NO;
	l.numberOfLines = 0;
	return l;
}

UILabel *note(NSString *text)
{
	UILabel *l = words(13, quiet_colour());
	l.text = text;
	return l;
}

UILabel *title(NSString *text)
{
	UILabel *l = label(15, UIFontWeightSemibold, text_colour());
	l.text = text;
	l.accessibilityTraits = UIAccessibilityTraitHeader;
	return l;
}

UIStackView *stack(UILayoutConstraintAxis axis, CGFloat spacing, NSArray<UIView *> *views)
{
	UIStackView *s = [[UIStackView alloc] initWithArrangedSubviews:views];
	s.axis    = axis;
	s.spacing = spacing;
	return s;
}

UIStackView *across(NSArray<UIView *> *views) { return stack(UILayoutConstraintAxisHorizontal, 12, views); }
UIStackView *down(CGFloat spacing, NSArray<UIView *> *views) { return stack(UILayoutConstraintAxisVertical, spacing, views); }

UIStackView *tiles(NSArray<UIView *> *views)
{
	UIStackView *s = across(views);
	s.distribution = UIStackViewDistributionFillEqually;
	return s;
}

UIStackView *line(UILabel *left, UILabel *right)
{
	right.textAlignment = NSTextAlignmentRight;
	[right setContentHuggingPriority:UILayoutPriorityRequired
	                         forAxis:UILayoutConstraintAxisHorizontal];
	[right setContentCompressionResistancePriority:UILayoutPriorityRequired
	                                       forAxis:UILayoutConstraintAxisHorizontal];
	UIStackView *s = across(@[left, right]);
	s.alignment = UIStackViewAlignmentFirstBaseline;
	return s;
}

UIStackView *line_to(UILabel *left, UILabel *right)
{
	UILabel *mark = label(18, UIFontWeightRegular, [quiet_colour() colorWithAlphaComponent:0.55]);
	mark.text = @"›";
	mark.isAccessibilityElement = NO;
	[mark setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
	[mark setContentCompressionResistancePriority:UILayoutPriorityRequired
	                                      forAxis:UILayoutConstraintAxisHorizontal];
	UIStackView *s = line(left, right);
	s.spacing = 8;
	[s addArrangedSubview:mark];
	return s;
}

/* `part` fills `box`, with this much room beside it, and above and below it.  Its lower edge is
 * held by a rule that gives way: see hideable() in Parts.h. */
static void put_into(UIView *box, UIView *part, CGFloat beside, CGFloat above)
{
	part.translatesAutoresizingMaskIntoConstraints = NO;
	[box addSubview:part];
	NSLayoutConstraint *below = [part.bottomAnchor constraintEqualToAnchor:box.bottomAnchor constant:-above];
	below.priority = UILayoutPriorityRequired - 1;
	[NSLayoutConstraint activateConstraints:@[
		[part.topAnchor constraintEqualToAnchor:box.topAnchor constant:above],
		[part.leadingAnchor constraintEqualToAnchor:box.leadingAnchor constant:beside],
		[part.trailingAnchor constraintEqualToAnchor:box.trailingAnchor constant:-beside],
		below,
	]];
}

UIView *hideable(UIView *part)
{
	UIView *box = [UIView new];
	put_into(box, part, 0, 0);
	return box;
}

static UIView *ground(UIStackView *parts, CGFloat above)
{
	UIView *box = [UIView new];
	box.backgroundColor = card_colour();
	box.layer.cornerRadius = 14;
	put_into(box, parts, 16, above);
	return box;
}

UIView *card(NSArray<UIView *> *views)       { return ground(down(12, views), 16); }
UIView *small_card(NSArray<UIView *> *views) { return ground(down(4, views), 14); }

/* One point high, by a rule that gives way: a line may be hidden (Parts.h, hideable). */
static UIView *thin(UIColor *colour)
{
	UIView *v = [UIView new];
	v.backgroundColor = colour;
	NSLayoutConstraint *high = [v.heightAnchor constraintEqualToConstant:1];
	high.priority = UILayoutPriorityRequired - 1;
	high.active = YES;
	return v;
}

/* Brighter than the lines of a picture, so that it is seen at once where one thing ends. */
UIView *divider(void) { return thin([quiet_colour() colorWithAlphaComponent:0.35]); }
UIView *rule(void)    { return thin(line_colour()); }

UIView *tile(NSString *what, UILabel *value)
{
	UILabel *l = label(13, UIFontWeightRegular, quiet_colour());
	l.text = what;
	return down(2, @[l, value]);
}

UIView *tile_of(NSString *what, UIColor *colour, UILabel *value)
{
	UILabel *l = label(13, UIFontWeightRegular, quiet_colour());
	l.attributedText = legend(colour, NO, what, nil);
	return down(2, @[l, value]);
}

/* The name and the value keep the colours of text: the dot beside them says which part it is. */
NSAttributedString *legend(UIColor *colour, BOOL hollow, NSString *name, NSString *value)
{
	UIFont *plain  = [UIFont monospacedDigitSystemFontOfSize:13 * text_scale() weight:UIFontWeightRegular];
	UIFont *strong = [UIFont monospacedDigitSystemFontOfSize:13 * text_scale() weight:UIFontWeightMedium];
	NSMutableAttributedString *text = [[NSMutableAttributedString alloc]
		initWithString:hollow ? @"○ " : @"● "
		    attributes:@{ NSFontAttributeName: plain, NSForegroundColorAttributeName: colour }];
	[text appendAttributedString:[[NSAttributedString alloc]
		initWithString:name
		    attributes:@{ NSFontAttributeName: plain, NSForegroundColorAttributeName: quiet_colour() }]];
	if (value)
		[text appendAttributedString:[[NSAttributedString alloc]
			initWithString:[@" " stringByAppendingString:value]
			    attributes:@{ NSFontAttributeName: strong,
			                  NSForegroundColorAttributeName: text_colour() }]];
	return text;
}

UIView *swatch(UIColor *fill, NSString *name)
{
	UIView *square = [UIView new];
	square.backgroundColor    = fill;
	square.layer.cornerRadius = 4;
	square.layer.borderWidth  = 1;
	square.layer.borderColor  = [UIColor colorWithWhite:1 alpha:0.16].CGColor;
	[square.widthAnchor constraintEqualToConstant:12 * screen_scale()].active = YES;
	[square.heightAnchor constraintEqualToConstant:12 * screen_scale()].active = YES;
	UILabel *l = label(13, UIFontWeightRegular, quiet_colour());
	l.text = name;
	UIStackView *s = stack(UILayoutConstraintAxisHorizontal, 6, @[square, l]);
	s.alignment = UIStackViewAlignmentCenter;
	return s;
}

UISegmentedControl *switch_of(NSArray<NSString *> *names, id target, SEL does)
{
	UISegmentedControl *s = [[UISegmentedControl alloc] initWithItems:names];
	s.selectedSegmentTintColor = [UIColor colorWithWhite:0.29 alpha:1];
	s.backgroundColor = [UIColor colorWithWhite:0.137 alpha:1];
	UIFont *letters = [UIFont systemFontOfSize:13 * MIN(text_scale(), 1.2 * screen_scale()) weight:UIFontWeightSemibold];
	[s setTitleTextAttributes:@{ NSFontAttributeName: letters, NSForegroundColorAttributeName: quiet_colour() }
	                 forState:UIControlStateNormal];
	[s setTitleTextAttributes:@{ NSFontAttributeName: letters, NSForegroundColorAttributeName: text_colour() }
	                 forState:UIControlStateSelected];
	[s addTarget:target action:does forControlEvents:UIControlEventValueChanged];
	/* A screen without it hides it, so its height gives way (Parts.h, hideable). */
	NSLayoutConstraint *high = [s.heightAnchor constraintEqualToConstant:34 * screen_scale()];
	high.priority = UILayoutPriorityRequired - 1;
	high.active = YES;
	return s;
}

UIButton *button(NSString *text, id target, SEL does)
{
	const CGFloat big = screen_scale();
	UIButtonConfiguration *look = UIButtonConfiguration.grayButtonConfiguration;
	look.title = text;
	if (big > 1)		/* else they stay as iOS has them for a button */
		look.titleTextAttributesTransformer = ^(NSDictionary<NSAttributedStringKey, id> *is) {
			UIFont *font = is[NSFontAttributeName] ?: [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
			NSMutableDictionary<NSAttributedStringKey, id> *to = [is mutableCopy];
			to[NSFontAttributeName] = [font fontWithSize:font.pointSize * big];
			return (NSDictionary<NSAttributedStringKey, id> *)to;
		};
	look.baseForegroundColor = text_colour();
	look.baseBackgroundColor = line_colour();
	look.contentInsets = NSDirectionalEdgeInsetsMake(13 * big, 12 * big, 13 * big, 12 * big);
	UIButton *b = [UIButton buttonWithConfiguration:look primaryAction:nil];
	[b addTarget:target action:does forControlEvents:UIControlEventTouchUpInside];
	return b;
}

void name_button(UIButton *b, NSString *text)
{
	UIButtonConfiguration *look = b.configuration;
	if ([look.title isEqualToString:text]) return;
	look.title = text;
	b.configuration = look;
}

const CGFloat DIM = 0.35;

static UIColor *blue(void) { return [UIColor colorWithRed:0.29 green:0.608 blue:0.961 alpha:1]; }
static UIColor *red(void)  { return [UIColor colorWithRed:1 green:0.416 blue:0.369 alpha:1]; }

static UIImage *symbol(NSString *name, CGFloat points)
{
	return [UIImage systemImageNamed:name
	               withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:points * screen_scale()]];
}

static UIButton *round_key(id target, SEL does)
{
	const CGFloat wide = 34 * screen_scale();
	UIButton *b = [UIButton buttonWithType:UIButtonTypeSystem];
	b.backgroundColor    = [UIColor colorWithRed:0.188 green:0.188 blue:0.2 alpha:1];
	b.tintColor          = text_colour();
	b.layer.cornerRadius = wide / 2;
	[b addTarget:target action:does forControlEvents:UIControlEventTouchUpInside];
	[NSLayoutConstraint activateConstraints:@[
		[b.widthAnchor constraintEqualToConstant:wide], [b.heightAnchor constraintEqualToConstant:wide],
	]];
	return b;
}

static void show_key(UIButton *b, NSString *picture, NSString *name, BOOL can)
{
	if (can && b.alpha == 1 && [b.accessibilityLabel isEqualToString:name]) return;	/* it does already */
	[b setImage:symbol(picture, 14) forState:UIControlStateNormal];
	b.alpha = can ? 1 : DIM;
	b.accessibilityLabel  = name;
	b.accessibilityTraits = UIAccessibilityTraitButton | (can ? 0 : UIAccessibilityTraitNotEnabled);
}

/* ---- a line with handles ----------------------------------------------- */

/* The line moves it.  For who cannot see it, it is a thing that goes up and down by a twentieth. */
@interface HandleView : UIView
@property (nonatomic, copy) void (^goes)(int up);
@end
@implementation HandleView
- (void)accessibilityIncrement { if (self.goes) self.goes(1); }
- (void)accessibilityDecrement { if (self.goes) self.goes(-1); }
@end

@implementation HandleLine {
	UIView     *_track, *_blue, *_now;
	HandleView *_handle[2];
	int         _first;			/* 0: there are both, 1: only the second */
	int         _held;			/* 1 or 2; 0: nobody holds one */
	CGFloat     _wide, _x;			/* of a handle; and where the finger was */
	double      _wants;			/* where the handle would be without `step` */
}

- (instancetype)initWithHandles:(int)n
{
	self = [super initWithFrame:CGRectZero];
	if (!self) return nil;
	_first = 2 - n;
	_wide  = 25 * screen_scale();
	_at    = -1;
	_track = [UIView new];
	_blue  = [UIView new];
	_now   = [UIView new];
	_track.backgroundColor = [UIColor colorWithRed:0.227 green:0.227 blue:0.243 alpha:1];
	_blue.backgroundColor  = accent_colour();
	_now.backgroundColor   = UIColor.whiteColor;
	for (UIView *v in @[_track, _blue, _now]) {
		v.userInteractionEnabled = NO;
		[self addSubview:v];
	}
	for (int i = _first; i < 2; i++) {
		HandleView *h = [[HandleView alloc] initWithFrame:CGRectMake(0, 0, _wide, _wide)];
		h.backgroundColor     = [UIColor colorWithRed:0.957 green:0.957 blue:0.961 alpha:1];
		h.layer.cornerRadius  = _wide / 2;
		h.layer.shadowColor   = UIColor.blackColor.CGColor;
		h.layer.shadowOpacity = 0.45;
		h.layer.shadowRadius  = 3;
		h.layer.shadowOffset  = CGSizeMake(0, 1.5);
		h.layer.shadowPath    = [UIBezierPath bezierPathWithOvalInRect:h.bounds].CGPath;
		h.userInteractionEnabled = NO;
		h.isAccessibilityElement = YES;
		h.accessibilityTraits    = UIAccessibilityTraitAdjustable;
		h.accessibilityRespondsToUserInteraction = YES;
		__weak HandleLine *me = self;
		h.goes = ^(int up) { [me handle:i + 1 goes:up]; };
		_handle[i] = h;
		[self addSubview:h];
	}
	return self;
}

- (void)names:(NSArray<NSString *> *)names
{
	for (int i = _first; i < 2; i++) _handle[i].accessibilityLabel = names[(NSUInteger)(i - _first)];
}

/* The two stand outside of what is between them.  So they never lie on each other, however short that is. */
- (CGFloat)room { return MAX(1, self.bounds.size.width - _wide * (2 - _first)); }
- (CGFloat)x:(double)value { return (CGFloat)(_most > 0 ? value / _most : 0) * self.room; }

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGFloat middle = self.bounds.size.height / 2, high = 5 * screen_scale(), half = _wide / 2;
	const CGFloat left  = _first ? half : half + [self x:_from];
	const CGFloat right = (_first ? half : half + _wide) + [self x:_to];
	_track.frame = CGRectMake(half, middle - high / 2, MAX(0, self.bounds.size.width - _wide), high);
	_blue.frame  = CGRectMake(left, middle - high / 2, MAX(0, right - left), high);
	_track.layer.cornerRadius = _blue.layer.cornerRadius = high / 2;
	_handle[0].center = CGPointMake(left, middle);
	_handle[1].center = CGPointMake(right, middle);
	_now.hidden = _at < 0;
	_now.frame  = CGRectMake(_wide + [self x:_at] - 1.5, middle - 4.2 * high / 2, 3, 4.2 * high);
}

- (void)say
{
	for (int i = _first; i < 2; i++) {
		const double is = i ? _to : _from;
		_handle[i].accessibilityValue = _step > 0 ? [NSString stringWithFormat:@"%.0f of %.0f", is, _most]
		                                          : [NSString stringWithFormat:@"%.0f%%", 100 * is / MAX(_most, 1e-9)];
	}
	[self setNeedsLayout];
}

- (void)setMost:(double)most { _most = most; [self say]; }
- (void)setStep:(double)step { _step = step; [self say]; }
- (void)setFrom:(double)from { _from = from; [self say]; }
- (void)setTo:(double)to     { _to = to; [self say]; }
- (void)setAt:(double)at     { _at = at; [self setNeedsLayout]; }

/* As near to what the finger wants as it can go. */
- (void)move
{
	const double least = _held == 1 ? 0 : _from + _step, most = _held == 1 ? _to - _step : _most;
	_wants = MAX(least, MIN(most, _wants));
	const double is = _step > 0 ? MAX(least, MIN(most, round(_wants / _step) * _step)) : _wants;
	if (_held == 1) self.from = is;
	else self.to = is;
	if (self.holds) self.holds(_held);
}

- (void)let
{
	const int held = _held;
	_held = 0;
	if (held && self.lets) self.lets(held);
}

- (void)handle:(int)handle goes:(int)up
{
	if (_held) return;
	_held  = handle;
	_wants = (handle == 1 ? _from : _to) + up * MAX(_step, _most / 20);
	[self move];
	[self let];
}

- (BOOL)beginTrackingWithTouch:(UITouch *)touch withEvent:(UIEvent *)event
{
	(void)event;
	CGFloat near = 36 * screen_scale();
	_x    = [touch locationInView:self].x;
	_held = 0;
	for (int i = _first; i < 2; i++) {
		const CGFloat far = fabs(_handle[i].center.x - _x);
		if (far >= near) continue;
		near  = far;
		_held = i + 1;
	}
	if (!_held) return NO;
	_wants = _held == 1 ? _from : _to;
	[self move];
	return YES;
}

/* As fast as the finger, until that is 30 points below the line.  From there on it gets finer, and at 150 points four of them
 * are one step. */
- (BOOL)continueTrackingWithTouch:(UITouch *)touch withEvent:(UIEvent *)event
{
	(void)event;
	const CGPoint p = [touch locationInView:self];
	const double same = _most / self.room, fine = _step > 0 ? MIN(same, _step / 4) : same;
	const double below = (p.y - self.bounds.size.height / 2) / screen_scale();
	_wants += (p.x - _x) * same * pow(fine / same, MAX(0, MIN(1, (below - 30) / 120)));
	_x = p.x;
	[self move];
	return YES;
}

- (void)endTrackingWithTouch:(UITouch *)touch withEvent:(UIEvent *)event
{
	(void)touch; (void)event;
	[self let];
}
- (void)cancelTrackingWithEvent:(UIEvent *)event
{
	(void)event;
	[self let];
}

/* What begins here is for the handles: the screen does not scroll with it, and the card takes no tap. */
- (BOOL)gestureRecognizerShouldBegin:(UIGestureRecognizer *)gesture
{
	(void)gesture;
	return NO;
}
@end

/* ---- the keys ---------------------------------------------------------- */

@implementation PlayKeys {
	UIButton    *_back, *_round, *_capsule;
	UIStackView *_player, *_rows;
	UILabel     *_word;
	UIView      *_bar, *_lines;
}

- (instancetype)initWithName:(NSString *)name
{
	const CGFloat big = screen_scale();
	self = [super init];
	if (!self) return nil;
	_round  = round_key(self, @selector(playPressed));
	_word   = label(15, UIFontWeightRegular, text_colour());
	_player = across(@[_round, _word]);
	_player.alignment = UIStackViewAlignmentCenter;

	UIButtonConfiguration *look = UIButtonConfiguration.filledButtonConfiguration;
	look.cornerStyle   = UIButtonConfigurationCornerStyleCapsule;
	look.contentInsets = NSDirectionalEdgeInsetsMake(0, 14 * big, 0, 14 * big);
	look.imagePadding  = 6 * big;
	look.image         = symbol(@"record.circle", 14);
	look.attributedTitle = [[NSAttributedString alloc] initWithString:name attributes:@{
		NSFontAttributeName: [UIFont systemFontOfSize:14.5 * text_scale() weight:UIFontWeightSemibold] }];
	_capsule = [UIButton buttonWithConfiguration:look primaryAction:nil];
	[_capsule addTarget:self action:@selector(recordPressed) forControlEvents:UIControlEventTouchUpInside];
	[_capsule setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
	[_capsule setContentCompressionResistancePriority:UILayoutPriorityRequired
	                                          forAxis:UILayoutConstraintAxisHorizontal];
	[_capsule.heightAnchor constraintEqualToConstant:32 * big].active = YES;
	UIStackView *keys = across(@[_player, _capsule]);
	keys.alignment = UIStackViewAlignmentCenter;
	_rows = down(5, @[keys]);
	_view = card(@[_rows]);
	_view.clipsToBounds = YES;		/* its corners are round, and the bar's are not */
	_bar  = [UIView new];
	[_view addSubview:_bar];
	[_view addGestureRecognizer:[[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(cardPressed:)]];
	return self;
}

- (void)setBacks:(void (^)(void))backs
{
	_backs = [backs copy];
	if (_back) return;
	_back = round_key(self, @selector(backPressed));
	[_player insertArrangedSubview:_back atIndex:0];
}

- (void)backPressed   { if (self.backs) self.backs(); }
- (void)playPressed   { if (self.plays) self.plays(); }
- (void)recordPressed { if (self.records) self.records(); }

static UIView *named(NSString *name, HandleLine *line)
{
	UILabel *says = label(13.5, UIFontWeightRegular, quiet_colour());
	says.text = name;
	UIStackView *row = stack(UILayoutConstraintAxisHorizontal, 0, @[says, line]);
	[NSLayoutConstraint activateConstraints:@[
		[says.widthAnchor constraintEqualToConstant:54 * screen_scale()],
		[row.heightAnchor constraintEqualToConstant:34 * screen_scale()],
	]];
	return row;
}

- (void)lines:(int)steps from:(int)from to:(int)to
{
	if (!_lines) {
		_part  = [[HandleLine alloc] initWithHandles:2];
		_speed = [[HandleLine alloc] initWithHandles:1];
		[_part names:@[@"Part, where it begins", @"Part, where it ends"]];
		[_speed names:@[@"Speed"]];
		_part.step  = 1;
		_speed.most = 1;
		_word.numberOfLines = 0;	/* it can also say why there is nothing to play */
		_lines = hideable(down(0, @[named(@"Part", _part), named(@"Speed", _speed)]));
		[_rows insertArrangedSubview:_lines atIndex:0];
	}
	_lines.hidden = !steps;
	_part.most = steps;
	_part.from = from;
	_part.to   = to;
	_part.at   = from;
}

- (void)cardPressed:(UITapGestureRecognizer *)tap
{
	if (_lines && !_lines.hidden && [tap locationInView:_lines].y < _lines.bounds.size.height) return;
	if (!_round.superview || [tap locationInView:_capsule].x > -8) [self recordPressed];
	else if (_back && [tap locationInView:_round].x < -6) [self backPressed];
	else [self playPressed];
}

- (void)play:(BOOL)can goes:(BOOL)goes word:(NSString *)word
{
	show_key(_round, goes ? @"pause.fill" : @"play.fill", goes ? @"Pause" : @"Play", can);
	_word.text = word;
}

- (void)back:(BOOL)back on:(BOOL)on word:(NSString *)word
{
	show_key(_back, @"chevron.left", @"One step back", back);
	show_key(_round, @"chevron.right", @"One step on", on);
	_word.text = word;
}

- (void)only:(NSString *)word
{
	[_round removeFromSuperview];
	_word.text = word;
}

- (void)record:(BOOL)can now:(BOOL)now
{
	UIButtonConfiguration *look = _capsule.configuration;
	look.baseForegroundColor = now ? red() : can ? blue() : quiet_colour();
	look.baseBackgroundColor = now ? [UIColor colorWithRed:0.227 green:0.125 blue:0.125 alpha:1]
	                               : [UIColor colorWithRed:0.173 green:0.173 blue:0.188 alpha:1];
	_capsule.configuration = look;
	_capsule.alpha = can ? 1 : DIM;
	_capsule.accessibilityTraits = UIAccessibilityTraitButton | (can ? 0 : UIAccessibilityTraitNotEnabled);
}

- (void)bar:(double)part colour:(UIColor *)colour
{
	const CGSize room = _view.bounds.size;
	const CGFloat high = 4 * screen_scale();
	_bar.backgroundColor = colour;
	_bar.frame = CGRectMake(0, room.height - high, room.width * part, high);
}

- (void)bar:(double)part
{
	[_bar.layer removeAllAnimations];
	[self bar:part colour:accent_colour()];
}

- (void)barFor:(NSTimeInterval)seconds
{
	[self bar:0 colour:red()];
	[UIView animateWithDuration:seconds delay:0 options:UIViewAnimationOptionCurveLinear
	                 animations:^{ [self bar:1 colour:red()]; } completion:nil];
}

@end

NSString *size(long kb)
{
	if (kb < 1024) return [NSString stringWithFormat:@"%ld KB", kb];
	if (kb < 1024 * 1024)
		return [NSString stringWithFormat:kb < 10240 ? @"%.1f MB" : @"%.0f MB", kb / 1024.0];
	return [NSString stringWithFormat:@"%.1f GB", kb / 1024.0 / 1024.0];
}

NSString *bytes(double n)
{
	return n < 1024 ? [NSString stringWithFormat:@"%.0f B", n] : size((long)(n / 1024));
}

NSString *count(double n) { return [NSString stringWithFormat:@"%.0f", n]; }

@implementation DashboardRow

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	_left  = label(15, UIFontWeightRegular, text_colour());
	_right = label(15, UIFontWeightRegular, quiet_colour());
	_under = label(13, UIFontWeightRegular, quiet_colour());
	UIStackView *both = line(_left, _right);
	/* A long value does not push its name off the row: the name keeps a third of it, and the
	 * value gets smaller letters. */
	[_right setContentCompressionResistancePriority:UILayoutPriorityDefaultHigh
	                                        forAxis:UILayoutConstraintAxisHorizontal];
	[_left.widthAnchor constraintGreaterThanOrEqualToAnchor:both.widthAnchor multiplier:0.34].active = YES;
	self.axis    = UILayoutConstraintAxisVertical;
	self.spacing = 2;
	[self addArrangedSubview:both];
	[self addArrangedSubview:_under];
	return self;
}

@end

void fill(UIStackView *rows, NSArray<NSArray<NSString *> *> *texts)
{
	while (rows.arrangedSubviews.count < texts.count)
		[rows addArrangedSubview:[[DashboardRow alloc] initWithFrame:CGRectZero]];
	for (NSUInteger i = 0; i < rows.arrangedSubviews.count; i++) {
		DashboardRow *row = (DashboardRow *)rows.arrangedSubviews[i];
		row.hidden = i >= texts.count;
		if (row.hidden) {		/* 0 points high now: nothing in it may ask for room */
			row.under.hidden = YES;
			continue;
		}
		row.left.text    = texts[i][0];
		row.right.text   = texts[i][1];
		row.under.hidden = texts[i].count < 3;
		if (!row.under.hidden) row.under.text = texts[i][2];
	}
}

static UIStackView *table_row(NSArray<NSNumber *> *widths, CGFloat letters, UIColor *first)
{
	NSMutableArray<UIView *> *cells = [NSMutableArray array];
	[cells addObject:label(letters, UIFontWeightRegular, first)];
	for (NSNumber *wide in widths) {
		UILabel *l = label(letters, UIFontWeightRegular, quiet_colour());
		l.textAlignment = NSTextAlignmentRight;
		[l.widthAnchor constraintEqualToConstant:wide.doubleValue * text_scale()].active = YES;
		[cells addObject:l];
	}
	UIStackView *row = stack(UILayoutConstraintAxisHorizontal, 8, cells);
	row.alignment = UIStackViewAlignmentFirstBaseline;
	return row;
}

void fill_table(UIStackView *rows, NSArray<NSNumber *> *widths, NSArray<NSArray<NSString *> *> *texts)
{
	while (rows.arrangedSubviews.count < texts.count)
		[rows addArrangedSubview:table_row(widths, 15, text_colour())];
	for (NSUInteger i = 0; i < rows.arrangedSubviews.count; i++) {
		UIStackView *row = (UIStackView *)rows.arrangedSubviews[i];
		row.hidden = i >= texts.count;
		if (row.hidden) continue;
		for (NSUInteger k = 0; k < row.arrangedSubviews.count; k++)
			((UILabel *)row.arrangedSubviews[k]).text = k < texts[i].count ? texts[i][k] : @"";
	}
}

UILabel *cell(UIStackView *rows, NSUInteger row, NSUInteger column)
{
	return (UILabel *)((UIStackView *)rows.arrangedSubviews[row]).arrangedSubviews[column];
}

UIStackView *table_head(NSArray<NSNumber *> *widths, NSArray<NSString *> *names)
{
	UIStackView *row = table_row(widths, 12, quiet_colour());
	for (NSUInteger k = 0; k < row.arrangedSubviews.count && k < names.count; k++)
		((UILabel *)row.arrangedSubviews[k]).text = names[k];
	return row;
}
