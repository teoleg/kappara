/*
 * ios/app/KeyRow.m -- the keys under the terminal
 */
#import "KeyRow.h"

/* A key shows its name, or a symbol of iOS if there is one with that name. */
static const struct {
	const char *name, *symbol, *says, *does;
	CGFloat     letters;			/* their size */
	CGFloat     wide;			/* against the first key of the row */
} keys[] = {
	{ "/proc",   NULL, "Go to slash proc and list it", "@proc",    16, 1 },
	{ "/dev",    NULL, "Go to slash dev and list it",  "@dev",     16, 1 },
	{ "tellme",  NULL, "Ask tellme a question",        "@tellme",  16, 1.35 },
	{ "A\u2212", NULL, "Smaller letters",              "@smaller", 16, 1 },
	{ "A+",      NULL, "Bigger letters",               "@bigger",  19, 1 },
	{ "\u2699",  "gearshape", "Dashboard",             "@dashboard", 20, 1 },
	{ "\u23ce",  "return",    "Enter",                 "@enter",   20, 1 },

	{ "esc",  NULL,       "Escape",  "\033",   14, 1 },
	{ "ctrl", NULL,       "Control", "@ctrl",  14, 1 },
	{ "tab",  NULL,       "Tab",     "\t",     14, 1 },
	{ "\u2190", NULL,     "Left",    "\033[D", 18, 1 },
	{ "\u2191", NULL,     "Up",      "\033[A", 18, 1 },
	{ "\u2193", NULL,     "Down",    "\033[B", 18, 1 },
	{ "\u2192", NULL,     "Right",   "\033[C", 18, 1 },
	{ "|",    NULL,       "Bar",     "|",      18, 1 },
	{ "/",    NULL,       "Slash",   "/",      18, 1 },
	{ "kbd",  "keyboard", "Show or hide the keyboard", "@keyboard", 14, 1 },
};
enum { UPPER = 7, N_KEYS = sizeof keys / sizeof keys[0] };

@implementation KeyRow {
	void (^_pressed)(NSString *);
	UIStackView        *_rows;
	UIButton           *_control_key;
	NSLayoutConstraint *_beside;
}

static UIColor *key_colour(void) { return [UIColor colorWithWhite:1 alpha:0.16]; }

- (UIStackView *)rowFrom:(int)from to:(int)to
{
	UIStackView *row = [UIStackView new];
	row.spacing = 5;
	UIButton *first = nil;
	for (int i = from; i < to; i++) {
		UIButton *key = [UIButton buttonWithType:UIButtonTypeSystem];
		UIImage *symbol = keys[i].symbol ? [UIImage systemImageNamed:@(keys[i].symbol)] : nil;
		if (symbol) [key setImage:symbol forState:UIControlStateNormal];
		else [key setTitle:@(keys[i].name) forState:UIControlStateNormal];
		[key setTitleColor:UIColor.whiteColor forState:UIControlStateNormal];
		key.tintColor = UIColor.whiteColor;
		key.titleLabel.font = [UIFont systemFontOfSize:keys[i].letters];
		key.titleLabel.adjustsFontSizeToFitWidth = YES;
		key.backgroundColor = key_colour();
		key.layer.cornerRadius = 7;
		key.accessibilityLabel = @(keys[i].says);
		key.tag = i;
		/* A letter comes at once, and Ctrl is held from then on.  Anything else can still be left
		 * before the finger goes up; Enter too, which runs what was typed. */
		const BOOL at_once = keys[i].does[0] != '@' || !strcmp(keys[i].does, "@ctrl");
		[key addTarget:self action:@selector(press:)
		      forControlEvents:at_once ? UIControlEventTouchDown : UIControlEventTouchUpInside];
		[row addArrangedSubview:key];
		if (!first) first = key;
		else [key.widthAnchor constraintEqualToAnchor:first.widthAnchor multiplier:keys[i].wide].active = YES;
		if (!strcmp(keys[i].does, "@ctrl")) _control_key = key;
	}
	[row.heightAnchor constraintEqualToConstant:36].active = YES;
	return row;
}

- (instancetype)initWithPressed:(void (^)(NSString *))pressed
{
	self = [super initWithFrame:CGRectZero];
	if (!self) return nil;
	_pressed = [pressed copy];
	UIStackView *one = [self rowFrom:0 to:UPPER], *two = [self rowFrom:UPPER to:N_KEYS];
	_rows = [[UIStackView alloc] initWithArrangedSubviews:@[one, two]];
	_rows.axis    = UILayoutConstraintAxisVertical;
	_rows.spacing = 6;
	_rows.translatesAutoresizingMaskIntoConstraints = NO;
	[self addSubview:_rows];
	/* Only for the two rows side by side.  Not required, so that it cannot be in the way for a moment. */
	_beside = [two.widthAnchor constraintEqualToAnchor:one.widthAnchor multiplier:1.35];
	_beside.priority = UILayoutPriorityRequired - 1;
	[NSLayoutConstraint activateConstraints:@[
		[_rows.topAnchor constraintEqualToAnchor:self.topAnchor constant:6],
		[_rows.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-6],
		[_rows.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:6],
		[_rows.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-6],
	]];
	return self;
}

/* A phone held sideways has little height: there the two rows stand side by side. */
- (void)layoutSubviews
{
	const BOOL flat = self.traitCollection.verticalSizeClass == UIUserInterfaceSizeClassCompact;
	if (flat && _rows.axis == UILayoutConstraintAxisVertical) {
		_rows.axis = UILayoutConstraintAxisHorizontal;
		_beside.active = YES;
	} else if (!flat && _rows.axis == UILayoutConstraintAxisHorizontal) {
		_beside.active = NO;
		_rows.axis = UILayoutConstraintAxisVertical;
	}
	[super layoutSubviews];
}

- (void)setControl:(BOOL)control
{
	_control = control;
	_control_key.backgroundColor = control ? UIColor.systemGreenColor : key_colour();
}

- (void)press:(UIButton *)key
{
	NSString *does = @(keys[key.tag].does);
	if ([does isEqualToString:@"@ctrl"]) self.control = !self.control;
	_pressed(does);
}

@end
