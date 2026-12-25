/*
 * ios/app/KeyRow.m -- the keys that an iPhone's keyboard does not have, in a row above it
 */
#import "KeyRow.h"

static const struct { const char *name, *says, *bytes; } keys[] = {
	{ "esc",  "Escape",       "\033" },
	{ "ctrl", "Control",      NULL },
	{ "tab",  "Tab",          "\t" },
	{ "←",    "Left",         "\033[D" },
	{ "↑",    "Up",           "\033[A" },
	{ "↓",    "Down",         "\033[B" },
	{ "→",    "Right",        "\033[C" },
	{ "|",    "Bar",          "|" },
	{ "/",    "Slash",        "/" },
	{ "⌄",    "Hide",         "" },
};
enum { N_KEYS = sizeof keys / sizeof keys[0], CONTROL = 1 };

@implementation KeyRow {
	void (^_pressed)(NSString *);
	void (^_hide)(void);
	UIButton *_control_key;
}

- (instancetype)initWithKeys:(void (^)(NSString *))pressed hide:(void (^)(void))hide
{
	self = [super initWithFrame:CGRectMake(0, 0, 320, 46)
	             inputViewStyle:UIInputViewStyleKeyboard];
	if (!self) return nil;
	_pressed = [pressed copy];
	_hide    = [hide copy];
	self.autoresizingMask = UIViewAutoresizingFlexibleWidth;

	UIStackView *row = [UIStackView new];
	row.distribution = UIStackViewDistributionFillEqually;
	row.spacing = 5;
	row.translatesAutoresizingMaskIntoConstraints = NO;
	for (int i = 0; i < N_KEYS; i++) {
		UIButton *key = [UIButton buttonWithType:UIButtonTypeSystem];
		[key setTitle:@(keys[i].name) forState:UIControlStateNormal];
		[key setTitleColor:UIColor.whiteColor forState:UIControlStateNormal];
		key.titleLabel.font = [UIFont systemFontOfSize:strlen(keys[i].says) > 5 || i == 2
		                                             ? 14 : 18];
		key.backgroundColor = [UIColor colorWithWhite:1 alpha:0.16];
		key.layer.cornerRadius = 7;
		key.accessibilityLabel = @(keys[i].says);
		key.tag = i;
		[key addTarget:self action:@selector(press:) forControlEvents:UIControlEventTouchDown];
		[row addArrangedSubview:key];
		if (i == CONTROL) _control_key = key;
	}
	[self addSubview:row];
	UILayoutGuide *safe = self.safeAreaLayoutGuide;
	[NSLayoutConstraint activateConstraints:@[
		[row.topAnchor constraintEqualToAnchor:self.topAnchor constant:5],
		[row.heightAnchor constraintEqualToConstant:36],
		[row.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:6],
		[row.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-6],
	]];
	return self;
}

- (void)setControl:(BOOL)control
{
	_control = control;
	_control_key.backgroundColor = control ? UIColor.systemGreenColor
	                                       : [UIColor colorWithWhite:1 alpha:0.16];
}

- (void)press:(UIButton *)key
{
	const char *bytes = keys[key.tag].bytes;
	if (!bytes) self.control = !self.control;
	else if (!*bytes) _hide();
	else _pressed(@(bytes));
}

@end
