/*
 * ios/app/Parts.m -- what the screens of the dashboard are built from: texts, cards, rows, tables
 */
#import "Parts.h"
#import "Charts.h"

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
	[square.widthAnchor constraintEqualToConstant:12].active = YES;
	[square.heightAnchor constraintEqualToConstant:12].active = YES;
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
	UIFont *letters = [UIFont systemFontOfSize:13 * MIN(text_scale(), 1.2) weight:UIFontWeightSemibold];
	[s setTitleTextAttributes:@{ NSFontAttributeName: letters, NSForegroundColorAttributeName: quiet_colour() }
	                 forState:UIControlStateNormal];
	[s setTitleTextAttributes:@{ NSFontAttributeName: letters, NSForegroundColorAttributeName: text_colour() }
	                 forState:UIControlStateSelected];
	[s addTarget:target action:does forControlEvents:UIControlEventValueChanged];
	/* A screen without it hides it, so its height gives way (Parts.h, hideable). */
	NSLayoutConstraint *high = [s.heightAnchor constraintEqualToConstant:34];
	high.priority = UILayoutPriorityRequired - 1;
	high.active = YES;
	return s;
}

UIButton *button(NSString *text, id target, SEL does)
{
	UIButtonConfiguration *look = UIButtonConfiguration.grayButtonConfiguration;
	look.title = text;
	look.baseForegroundColor = text_colour();
	look.baseBackgroundColor = line_colour();
	look.contentInsets = NSDirectionalEdgeInsetsMake(13, 12, 13, 12);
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
