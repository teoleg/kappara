/*
 * ios/app/CallView.m -- one read() or write() from top to bottom and back, as a drawing
 */
#import "CallView.h"
#import "Charts.h"
#import "LayersView.h"
#import "Parts.h"
#import "StreamsView.h"

/* How high a box is, the way between two of them, the one from the last of them to the disk, and the disk.  These and the
 * other lengths here go with the letters that iOS starts with; `big` makes them fit others. */
enum { BOX = 40, WAY = 34, TO_DISK = 17, DISK = 37 };

static const CGFloat SHINE = 4;			/* around a box there is so much room, for its yellow edge */

/* ---- the colours ------------------------------------------------------ */

enum { STEP_LATER, STEP_OVER, STEP_NOW };

/* `shown` is the step that one sees.  0 is no step. */
static int state_of(int step, int shown)
{
	return step == shown ? STEP_NOW : step && step < shown ? STEP_OVER : STEP_LATER;
}

static UIColor *grey(CGFloat light) { return [UIColor colorWithWhite:light alpha:1]; }

static UIColor *arrow_colour(int state)
{
	return state == STEP_NOW  ? fourth_colour()
	     : state == STEP_OVER ? [UIColor colorWithRed:0.79 green:0.66 blue:0.06 alpha:1] : grey(0.42);
}

/* Of the words beside an arrow, and of those inside a box. */
static UIColor *beside_colour(int state)
{
	return state == STEP_NOW ? fourth_colour() : state == STEP_OVER ? text_colour() : quiet_colour();
}

static UIColor *inside_colour(int state)
{
	return state == STEP_NOW ? [UIColor colorWithRed:0.95 green:0.91 blue:0.72 alpha:1]
	                         : grey(state == STEP_OVER ? 0.83 : 0.55);
}

/* ---- the pieces ------------------------------------------------------- */

static CGFloat width_of(NSString *text, UIFont *font)
{
	return [text sizeWithAttributes:@{ NSFontAttributeName: font }].width;
}

/* One line around the height `middle`, that begins at x, or `ends` there.  Is there less `room` than it needs, its letters
 * get smaller, and then it loses its middle: of a file's name one wants to see both ends.  Returns how wide it is. */
static CGFloat text_at(NSString *text, CGFloat x, CGFloat middle, CGFloat room, BOOL ends, UIFont *font, UIColor *colour)
{
	NSMutableParagraphStyle *style = [NSMutableParagraphStyle new];
	style.alignment     = ends ? NSTextAlignmentRight : NSTextAlignmentLeft;
	style.lineBreakMode = NSLineBreakByTruncatingMiddle;
	const CGFloat want = width_of(text, font);
	if (!text.length || room < 1) return 0;
	if (want > room) font = [font fontWithSize:font.pointSize * MAX(0.97 * room / want, 0.75)];
	const CGFloat wide = MIN(ceil(width_of(text, font)) + 1, room), tall = ceil(font.lineHeight);
	[text drawInRect:CGRectMake(ends ? x - wide : x, middle - tall / 2, wide, tall)
	  withAttributes:@{ NSFontAttributeName: font, NSForegroundColorAttributeName: colour,
	                    NSParagraphStyleAttributeName: style }];
	return wide;
}

/* `half`: half as wide is its head. */
static void arrow_at(CGFloat x, CGFloat from, CGFloat to, CGFloat half, CGFloat wide, UIColor *colour)
{
	const CGFloat back = to > from ? -1 : 1;
	UIBezierPath *shaft = [UIBezierPath bezierPath], *head = [UIBezierPath bezierPath];
	[shaft moveToPoint:CGPointMake(x, from)];
	[shaft addLineToPoint:CGPointMake(x, to + back * half)];
	shaft.lineWidth = wide;
	[head moveToPoint:CGPointMake(x, to)];
	[head addLineToPoint:CGPointMake(x - half, to + back * 1.36 * half)];
	[head addLineToPoint:CGPointMake(x + half, to + back * 1.36 * half)];
	[head closePath];
	[colour setStroke];
	[colour setFill];
	[shaft stroke];
	[head fill];
}

/* A line around a box, so far outside. */
static void edge_at(CGRect r, CGFloat out, CGFloat wide, UIColor *colour)
{
	UIBezierPath *edge = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, -out, -out) cornerRadius:8 + out];
	edge.lineWidth = wide;
	[colour setStroke];
	[edge stroke];
}

/* Under a drawing with so many boxes the words begin here. */
static CGFloat words_from(int boxes, BOOL disk, CGFloat big)
{
	return 2 * SHINE + big * (boxes * (BOX + WAY) - WAY + (disk ? TO_DISK + DISK : 0) + 10);
}

static NSDictionary *words_look(CGFloat big)
{
	NSMutableParagraphStyle *style = [NSMutableParagraphStyle new];
	style.lineSpacing = 2;
	return @{ NSFontAttributeName: [UIFont monospacedDigitSystemFontOfSize:15 * big weight:UIFontWeightRegular],
	          NSForegroundColorAttributeName: text_colour(), NSParagraphStyleAttributeName: style };
}

/* ---- the drawing ------------------------------------------------------ */

@implementation CallView {
	const struct status_calls *_record;
	struct status_sight  _is;		/* what one sees */
	int                  _step;
	NSSet<NSString *>   *_words;		/* what stands under each step of the record */
	int                  _boxes;		/* so many has the highest drawing, */
	BOOL                 _disk;		/* and this one has a disk too */
	CGFloat              _room;		/* for this width the height is right */
	NSLayoutConstraint  *_tall;
}

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	self.backgroundColor = UIColor.clearColor;
	self.contentMode = UIViewContentModeRedraw;
	self.isAccessibilityElement = YES;
	_tall = [self.heightAnchor constraintEqualToConstant:0];
	_tall.active = YES;
	return self;
}

- (void)take:(const struct status_calls *)r
{
	NSMutableSet<NSString *> *all = [NSMutableSet set];
	struct status_sight v;
	_record = r;
	_boxes  = 0;
	_disk   = NO;
	for (int call = 0; r && call < r->calls; call++)
		for (int step = 1; step <= r->call[call].steps; step++) {
			status_sight(&v, r, call, step);
			[all addObject:@(v.words)];
			_boxes = MAX(_boxes, v.boxes);
			_disk |= v.disk[0] != 0;
		}
	_words = all;
	_room  = 0;
	memset(&_is, 0, sizeof _is);
	self.accessibilityLabel = nil;
	[self setNeedsLayout];
	[self setNeedsDisplay];
}

- (void)show:(int)call step:(int)step
{
	status_sight(&_is, _record, call, step);
	_step = step;
	self.accessibilityLabel = [self says];
	[self setNeedsDisplay];
}

/* All that one sees, from top to bottom. */
- (NSString *)says
{
	NSMutableString *all = [NSMutableString stringWithString:@(_is.words)];
	for (int i = 0; i < _is.boxes; i++) {
		for (int up = 0; i && up < 2; up++)
			if (_is.arrow[i - 1][up].step)
				[all appendFormat:@"  %d %s: %@.", _is.arrow[i - 1][up].step, up ? "up" : "down",
				                  @(_is.arrow[i - 1][up].says)];
		[all appendFormat:@"  %@, %@", @(_is.box[i].name), @(_is.box[i].fn)];
		if (i == _is.at) [all appendString:@", at work"];
		if (_is.box[i].dark) [all appendString:@", not used"];
		for (int k = 0; k < 2; k++)
			if (_is.box[i].does[k][0])
				[all appendFormat:@": %@", [@(_is.box[i].does[k]) stringByReplacingOccurrencesOfString:@"\n"
				                                                                            withString:@" "]];
		[all appendString:@"."];
	}
	if (_is.disk[0]) [all appendFormat:@"  %@, %@.", @(_is.disk), size(_is.kb)];
	return all;
}

/* 1 with the letters that iOS starts with.  On a narrow phone all of it is a little smaller. */
- (CGFloat)big { return MIN(MIN(text_scale(), 1.25) / 1.13, self.bounds.size.width / 320); }

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGFloat room = self.bounds.size.width, big = self.big;
	CGFloat tall = 0;
	if (room == _room) return;
	_room = room;
	if (_boxes && room >= 60) {
		NSDictionary *look = words_look(big);
		for (NSString *text in _words)
			tall = MAX(tall, [text boundingRectWithSize:CGSizeMake(room, CGFLOAT_MAX)
			                                    options:NSStringDrawingUsesLineFragmentOrigin
			                                 attributes:look context:nil].size.height);
		tall = ceil(tall) + words_from(_boxes, _disk, big);
	}
	if (fabs(_tall.constant - tall) > 0.5) _tall.constant = tall;
}

/* The two arrows above a box. */
- (void)arrows:(int)i to:(CGFloat)low
{
	const CGFloat big = self.big, top = low - WAY * big, middle = (top + low) / 2, r = 8.6 * big;
	const CGFloat left = SHINE + 16 * big, right = self.bounds.size.width - left;
	CGFloat room = right - left - 30 * big;
	for (int up = 1; up >= 0; up--) {	/* an answer is short: what is left of the line is for the other text */
		const int step = _is.arrow[i][up].step, state = state_of(step, _step);
		const BOOL now = state == STEP_NOW;
		const CGFloat x = up ? right : left;
		UIColor *colour = arrow_colour(state);
		arrow_at(x, up ? low - 3 : top + 3, up ? top + 3 : low - 3, 4, now ? 2.4 : 1.7, colour);
		if (!step) continue;		/* nothing goes this way */
		const CGRect ring = CGRectMake(x - r, middle - r, 2 * r, 2 * r);
		UIBezierPath *round = [UIBezierPath bezierPathWithOvalInRect:ring];
		round.lineWidth = 1.4;
		[(now ? colour : card_colour()) setFill];
		[colour setStroke];
		[round fill];
		[round stroke];
		put(count(step), CGRectInset(ring, 1.5, 0),
		    [UIFont monospacedDigitSystemFontOfSize:10.5 * big weight:UIFontWeightBold],
		    now ? card_colour() : beside_colour(state));
		room -= 10 + text_at(@(_is.arrow[i][up].says), up ? x - 15 * big : x + 15 * big, middle, room, up,
		                     [UIFont monospacedDigitSystemFontOfSize:12.3 * big
		                                                      weight:now ? UIFontWeightMedium : UIFontWeightRegular],
		                     beside_colour(state));
	}
}

- (void)box:(int)i in:(CGRect)r
{
	const CGFloat big = self.big, letters = 13.2 * big, tall = r.size.height;
	NSString *name = @(_is.box[i].name), *fn = @(_is.box[i].fn);
	UIFont *large = [UIFont systemFontOfSize:letters weight:UIFontWeightMedium];
	UIFont *small = [UIFont systemFontOfSize:0.74 * letters weight:UIFontWeightRegular];
	if (i) {
		box_at(r, _is.box[i].name, _is.box[i].fn,
		       i == 1 ? PIECE_HEAD : i == CALLS_DEEP ? PIECE_DRIVER : PIECE_MODULE, letters);
	} else {				/* the program is not a part of the kernel, and its box is empty */
		edge_at(r, -0.6, 1.2, grey(0.36));
		put(name, CGRectMake(r.origin.x + 5, r.origin.y + 0.08 * tall, r.size.width - 10, 0.55 * tall), large,
		    text_colour());
		put(fn, CGRectMake(r.origin.x + 5, r.origin.y + 0.5 * tall, r.size.width - 10, 0.45 * tall), small,
		    [text_colour() colorWithAlphaComponent:0.75]);
	}
	if (i == _is.at) {
		edge_at(r, 2.2, 3.5, [fourth_colour() colorWithAlphaComponent:0.25]);
		edge_at(r, 0, 2, fourth_colour());
	}
	/* What it does, on the side of the arrow that it goes with. */
	const CGFloat room = (r.size.width - MAX(width_of(name, large), width_of(fn, small))) / 2 - 18 * big;
	for (int k = 0; k < 2; k++) {
		NSArray<NSString *> *lines = [@(_is.box[i].does[k]) componentsSeparatedByString:@"\n"];
		for (NSUInteger n = 0; n < lines.count; n++)
			text_at(lines[n], k ? CGRectGetMaxX(r) - 12 * big : r.origin.x + 12 * big,
			        CGRectGetMidY(r) + (n - (lines.count - 1) / 2.0) * 13.2 * big, room, k,
			        [UIFont monospacedDigitSystemFontOfSize:10.8 * big weight:UIFontWeightRegular],
			        inside_colour(state_of(_is.box[i].when[k], _step)));
	}
}

- (void)drawRect:(CGRect)dirty
{
	const CGFloat big = self.big, room = self.bounds.size.width;
	CGContextRef on = UIGraphicsGetCurrentContext();
	CGRect r = CGRectMake(SHINE, SHINE, room - 2 * SHINE, BOX * big);
	BOOL faint = NO;
	if (!_is.boxes) return;
	for (int i = 0; i < _is.boxes; i++) {
		if (i) r.origin.y += (BOX + WAY) * big;
		if (_is.box[i].dark && !faint) {	/* from here on nothing is used */
			faint = YES;
			CGContextSaveGState(on);
			CGContextSetAlpha(on, 0.3);
			CGContextBeginTransparencyLayer(on, NULL);
		}
		if (i) [self arrows:i - 1 to:r.origin.y];
		[self box:i in:r];
	}
	if (_is.disk[0]) {
		struct status_layer disk = { .kb = _is.kb };
		const CGFloat x = CGRectGetMidX(r), low = CGRectGetMaxY(r), top = low + TO_DISK * big;
		UIColor *colour = arrow_colour(state_of(_is.arrow[CALLS_DEEP - 1][0].step, _step));
		strcpy(disk.name, _is.disk);
		arrow_at(x - 8 * big, low + 2, top, 3.2, 1.5, colour);
		arrow_at(x + 8 * big, top, low + 2, 3.2, 1.5, colour);
		disk_at(CGRectMake(r.origin.x, top, r.size.width, (DISK - 3) * big), &disk, big);
	}
	if (faint) {
		CGContextEndTransparencyLayer(on);
		CGContextRestoreGState(on);
	}
	const CGFloat from = words_from(_is.boxes, _is.disk[0] != 0, big);
	[@(_is.words) drawInRect:CGRectMake(0, from, room, self.bounds.size.height - from) withAttributes:words_look(big)];
}

@end
