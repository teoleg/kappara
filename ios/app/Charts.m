/*
 * ios/app/Charts.m -- the two pictures on the dashboard, the app's colours, and how big letters are
 */
#import "Charts.h"

static UIColor *rgb(unsigned c)
{
	return [UIColor colorWithRed:(c >> 16) / 255.0 green:(c >> 8 & 255) / 255.0
	                        blue:(c & 255) / 255.0 alpha:1];
}

UIColor *page_colour(void)    { return rgb(0x0b0b0b); }
UIColor *card_colour(void)    { return rgb(0x191919); }
UIColor *text_colour(void)    { return rgb(0xefefef); }
UIColor *quiet_colour(void)   { return rgb(0x9c9c9c); }
UIColor *line_colour(void)    { return rgb(0x303030); }
UIColor *accent_colour(void)  { return rgb(0x338ced); }
UIColor *good_colour(void)    { return rgb(0x0aac23); }
UIColor *warning_colour(void) { return rgb(0xfbb315); }

static CGFloat between(CGFloat low, CGFloat x, CGFloat high) { return MIN(MAX(x, low), high); }

CGFloat text_size(void)
{
	const CGFloat own = [NSUserDefaults.standardUserDefaults doubleForKey:@"textSize"];
	if (own > 0) return between(0.5, own, 2.5);
	return between(0.9, [UIFontMetrics.defaultMetrics scaledValueForValue:100] / 100, 1.3);
}

void set_text_size(CGFloat size)
{
	[NSUserDefaults.standardUserDefaults setDouble:between(0.5, size, 2.5) forKey:@"textSize"];
}

CGFloat text_scale(void) { return 1.13 * between(0.9, text_size(), 1.3); }

enum { SECONDS = 60 };

@implementation LoadView {
	double _share[SECONDS + 1];		/* the oldest first */
	int    _n;
	int    _touched;			/* seconds ago, or -1 */
}

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	_touched = -1;
	self.backgroundColor = UIColor.clearColor;
	self.contentMode = UIViewContentModeRedraw;
	UILongPressGestureRecognizer *press = [[UILongPressGestureRecognizer alloc]
		initWithTarget:self action:@selector(pressed:)];
	press.minimumPressDuration = 0.15;	/* a quick finger scrolls */
	[self addGestureRecognizer:press];
	return self;
}

- (void)add:(double)share
{
	if (_n == SECONDS + 1) memmove(_share, _share + 1, SECONDS * sizeof _share[0]);
	else _n++;
	_share[_n - 1] = MIN(MAX(share, 0), 1);
	[self setNeedsDisplay];
}

- (void)clear
{
	_n = 0;
	[self setNeedsDisplay];
}

- (void)pressed:(UILongPressGestureRecognizer *)press
{
	_touched = -1;
	if (press.state == UIGestureRecognizerStateBegan
	 || press.state == UIGestureRecognizerStateChanged) {
		const CGRect r = self.plot;
		const double ago = (CGRectGetMaxX(r) - [press locationInView:self].x)
		                 / r.size.width * SECONDS;
		_touched = (int)MIN(MAX(ago + 0.5, 0), SECONDS);
		if (_touched >= _n) _touched = -1;
	}
	[self setNeedsDisplay];
}

/* Where the line is; the words are to the right of it and below. */
- (CGRect)plot
{
	const CGRect b = self.bounds;
	return CGRectMake(1, 7, b.size.width - 46, b.size.height - 28);
}

static CGPoint place(CGRect r, double ago, double share)
{
	return CGPointMake(CGRectGetMaxX(r) - ago / SECONDS * r.size.width,
	                   CGRectGetMaxY(r) - share * r.size.height);
}

- (void)drawRect:(CGRect)dirty
{
	const CGRect r = self.plot;
	NSDictionary *words = @{
		NSFontAttributeName: [UIFont systemFontOfSize:11 * text_scale()],
		NSForegroundColorAttributeName: quiet_colour(),
	};
	[line_colour() setFill];
	for (int i = 0; i <= 2; i++) {
		const CGFloat y = CGRectGetMaxY(r) - i / 2.0 * r.size.height;
		UIRectFill(CGRectMake(r.origin.x, y - 0.25, r.size.width, 0.5));
		[[NSString stringWithFormat:@"%d%%", 50 * i]
			drawAtPoint:CGPointMake(CGRectGetMaxX(r) + 10, y - 7) withAttributes:words];
	}
	const CGFloat under = CGRectGetMaxY(r) + 6;
	[@"1 minute ago" drawAtPoint:CGPointMake(r.origin.x, under) withAttributes:words];
	const CGFloat wide = [@"now" sizeWithAttributes:words].width;
	[@"now" drawAtPoint:CGPointMake(CGRectGetMaxX(r) - wide, under) withAttributes:words];
	if (!_n) return;

	UIBezierPath *line = [UIBezierPath bezierPath];
	for (int i = 0; i < _n; i++) {
		const CGPoint p = place(r, _n - 1 - i, _share[i]);
		if (i) [line addLineToPoint:p];
		else [line moveToPoint:p];
	}
	UIBezierPath *area = [line copy];
	[area addLineToPoint:place(r, 0, 0)];
	[area addLineToPoint:place(r, _n - 1, 0)];
	[area closePath];
	[[accent_colour() colorWithAlphaComponent:0.16] setFill];
	[area fill];
	line.lineWidth = 2;
	line.lineJoinStyle = kCGLineJoinRound;
	[accent_colour() setStroke];
	[line stroke];

	const int ago = MAX(_touched, 0);
	if (ago >= _n) return;
	const double share = _share[_n - 1 - ago];
	const CGPoint p = place(r, ago, share);
	if (_touched >= 0) {
		[quiet_colour() setFill];
		UIRectFill(CGRectMake(p.x - 0.5, r.origin.y, 1, r.size.height));
	}
	[card_colour() setFill];			/* a ring that parts the dot from the line */
	[[UIBezierPath bezierPathWithOvalInRect:CGRectMake(p.x - 6, p.y - 6, 12, 12)] fill];
	[accent_colour() setFill];
	[[UIBezierPath bezierPathWithOvalInRect:CGRectMake(p.x - 4, p.y - 4, 8, 8)] fill];
	if (_touched < 0) return;

	NSString *says = [NSString stringWithFormat:@"%.0f%%, %d s ago", 100 * share, ago];
	NSDictionary *strong = @{
		NSFontAttributeName: [UIFont systemFontOfSize:13 * text_scale() weight:UIFontWeightSemibold],
		NSForegroundColorAttributeName: text_colour(),
	};
	const CGSize size = [says sizeWithAttributes:strong];
	const CGFloat x = MIN(MAX(p.x - size.width / 2, r.origin.x + 8),
	                      CGRectGetMaxX(r) - size.width - 8);
	const CGFloat y = p.y > r.origin.y + 40 ? r.origin.y : CGRectGetMaxY(r) - size.height - 12;
	[page_colour() setFill];
	[[UIBezierPath bezierPathWithRoundedRect:CGRectMake(x - 8, y, size.width + 16, size.height + 8)
	                            cornerRadius:6] fill];
	[says drawAtPoint:CGPointMake(x, y + 4) withAttributes:strong];
}

@end

@implementation MeterView

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	self.backgroundColor = UIColor.clearColor;
	self.contentMode = UIViewContentModeRedraw;
	[self.heightAnchor constraintEqualToConstant:8].active = YES;
	return self;
}

- (void)setShare:(double)share
{
	_share = MIN(MAX(share, 0), 1);
	[self setNeedsDisplay];
}

- (void)drawRect:(CGRect)dirty
{
	CGRect r = self.bounds;
	UIColor *colour = _share > 0.9 ? warning_colour() : accent_colour();
	[[colour colorWithAlphaComponent:0.22] setFill];
	[[UIBezierPath bezierPathWithRoundedRect:r cornerRadius:4] fill];
	if (_share <= 0) return;
	r.size.width = MAX(r.size.width * _share, 8);
	[colour setFill];
	[[UIBezierPath bezierPathWithRoundedRect:r cornerRadius:4] fill];
}

@end
