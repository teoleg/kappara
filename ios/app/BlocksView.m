/*
 * ios/app/BlocksView.m -- what is in the kernel's buffers, as a drawing with a square for each
 */
#import "BlocksView.h"
#import "Charts.h"
#import "Parts.h"
#import "StreamsView.h"

enum { ACROSS = 16, BOXES = 7 };		/* so many squares stand in a row, and so many boxes */
static const CGFloat BETWEEN = 3, GAP = 5;	/* so much room is between two squares, and between two boxes */
static const double TOO_OLD = 2.5;		/* seconds: such an answer says nothing about the last one */

void square_at(CGRect r, int kind, CGFloat strong, BOOL used)
{
	NSArray<UIColor *> *colours = @[accent_colour(), third_colour(), second_colour(), fifth_colour(),
	                                [UIColor colorWithWhite:0.73 alpha:1]];
	const CGFloat round = 0.25 * r.size.width;
	NSCAssert(colours.count == KINDS_WITH_COLOUR, @"a colour for each of them");
	if (kind < KINDS_WITH_COLOUR) {
		[[colours[(NSUInteger)kind] colorWithAlphaComponent:strong] setFill];
		[[UIBezierPath bezierPathWithRoundedRect:r cornerRadius:round] fill];
	} else {
		UIBezierPath *edge = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, 0.6, 0.6)
		                                                cornerRadius:round - 0.6];
		const CGFloat gaps[] = { 2.5, 2 };
		edge.lineWidth = 1.2;
		if (kind > KINDS_WITH_COLOUR) [edge setLineDash:gaps count:2 phase:0];
		[[UIColor colorWithWhite:0.3 alpha:strong] setStroke];
		[edge stroke];
	}
	if (!used) return;
	UIBezierPath *edge = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, 0.9, 0.9) cornerRadius:round - 0.7];
	edge.lineWidth = 1.8;
	[UIColor.whiteColor setStroke];
	[edge stroke];
}

/* Up: it comes from a disk.  Down: it goes to one. */
static void arrow_at(CGFloat x, CGFloat middle, BOOL up, CGFloat big)
{
	const CGFloat half = 4.2 * big, tip = up ? -half / 2 : half / 2;
	UIBezierPath *line = [UIBezierPath bezierPath];
	[line moveToPoint:CGPointMake(x, middle - tip)];
	[line addLineToPoint:CGPointMake(x + half, middle + tip)];
	[line addLineToPoint:CGPointMake(x + 2 * half, middle - tip)];
	line.lineWidth     = 2;
	line.lineCapStyle  = kCGLineCapRound;
	line.lineJoinStyle = kCGLineJoinRound;
	[[UIColor colorWithWhite:0.54 alpha:1] setStroke];
	[line stroke];
}

CGFloat big_for(CGFloat room) { return MIN(MIN(text_scale(), 1.25) / 1.13, room / 320); }

NSMutableAttributedString *text_in(NSString *text, CGFloat size, UIFontWeight weight, UIColor *colour)
{
	return [[NSMutableAttributedString alloc] initWithString:text attributes:@{
		NSFontAttributeName: [UIFont monospacedDigitSystemFontOfSize:size weight:weight],
		NSForegroundColorAttributeName: colour,
	}];
}

void line_at(NSMutableAttributedString *text, CGFloat from, CGFloat to, CGFloat middle, NSTextAlignment at)
{
	NSMutableParagraphStyle *style = [NSMutableParagraphStyle new];
	style.alignment     = at;
	style.lineBreakMode = NSLineBreakByTruncatingHead;
	const CGFloat tall = ceil(text.size.height);
	[text addAttribute:NSParagraphStyleAttributeName value:style range:NSMakeRange(0, text.length)];
	[text drawInRect:CGRectMake(from, middle - tall / 2, to - from, tall)];
}

@implementation BlocksView {
	struct status_buf   _is, _was;		/* the last two answers */
	NSTimeInterval      _came;		/* when the last one did */
	BOOL                _compares;		/* the one before is about a second older */
	int                 _chosen;		/* the buffer that was tapped on, or -1 */
	NSLayoutConstraint *_tall;
}

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	_chosen = -1;
	self.backgroundColor = UIColor.clearColor;
	self.contentMode = UIViewContentModeRedraw;
	self.isAccessibilityElement = YES;
	_tall = [self.heightAnchor constraintEqualToConstant:0];
	_tall.active = YES;
	[self addGestureRecognizer:[[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(tapped:)]];
	return self;
}

/* ---- what there is to say ------------------------------------------- */

/* kappara's last kind is for blocks that are in no file system.  Mostly there is none, and then no box. */
- (int)kinds { return MAX(_is.kinds - (!_bare && !_is.kind[_is.kinds - 1].buffers), 1); }

- (BOOL)used:(int)i { return !_bare && _compares && status_used(&_was, &_is, i); }

- (NSString *)since:(double)before now:(double)now { return _compares ? count(now - before) : @"–"; }

/* Of the blocks asked for in the last second, how many needed no disk?  Rounded down: 100% is all. */
- (NSString *)found
{
	const double asked = _is.lread - _was.lread, came = _is.bread - _was.bread;
	if (!_compares) return @"–";
	if (!asked) return @"nothing asked for";
	return [NSString stringWithFormat:@"%.0f%% found here", floor(100 * (asked - came) / asked)];
}

- (const struct status_block *)chosenBlock
{
	return _chosen >= 0 && _chosen < _is.buffers && _is.block[_chosen].uses ? &_is.block[_chosen] : NULL;
}

/* The chosen buffer: what its block is, where that is, and the rest. */
- (NSArray<NSString *> *)chosen
{
	if (_chosen < 0 || _chosen >= _is.buffers) return nil;
	const struct status_block *b = &_is.block[_chosen];
	if (!b->uses)
		return @[@"Nothing yet", [NSString stringWithFormat:@"buffer %d", _chosen], @"it is still empty"];
	NSString *kind  = strcmp(b->kind, "-") ? @(b->kind) : @"in no file system";
	NSString *asked = [NSString stringWithFormat:@"asked for %@ since it is here",
	                   b->uses == 1 ? @"once" : [count(b->uses) stringByAppendingString:@" times"]];
	return @[b->file[0] ? @(b->file) : kind, [NSString stringWithFormat:@"%s, block %.0f", b->disk, b->block],
	         b->file[0] ? [NSString stringWithFormat:@"%@, %@", kind, asked] : asked];
}

- (NSString *)says
{
	NSMutableString *says = [NSMutableString string];
	int used = 0;
	if (!_is.buffers) return @"";
	[says appendFormat:@"%d buffers:", _is.buffers];
	for (int i = 0; i < self.kinds; i++)
		[says appendFormat:@"%s %s %d", i ? "," : "", _is.kind[i].name, _is.kind[i].buffers];
	[says appendString:@".  "];
	for (int i = 0; i < _is.buffers; i++) used += [self used:i];
	if (_compares)
		[says appendFormat:@"Used in the last second: %d.  %@, %@ read from a disk, %@ written to a disk.  ", used,
		                   self.found, [self since:_was.bread now:_is.bread], [self since:_was.bwrite now:_is.bwrite]];
	if (self.chosen) [says appendFormat:@"Chosen: %@.  ", [self.chosen componentsJoinedByString:@", "]];
	return says;
}

/* ---- what kappara says ------------------------------------------------ */

- (void)show:(const struct status_buf *)b
{
	const NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
	_was = _is;
	if (b) _is = *b;
	else memset(&_is, 0, sizeof _is);
	/* A kappara that was started anew counts from the beginning. */
	_compares = _is.buffers && _is.buffers == _was.buffers && now - _came < TOO_OLD && _is.lread >= _was.lread;
	_came = now;
	[self showIt];
}

- (void)showIt
{
	self.accessibilityLabel = self.says;
	[self setNeedsLayout];
	[self setNeedsDisplay];
}

/* ---- the drawing ----------------------------------------------------- */

- (CGRect)box:(int)kind
{
	const CGFloat room = self.bounds.size.width, tall = 34 * big_for(room);
	const int kinds = self.kinds, row = MIN(kinds, BOXES), i = MIN(kind, kinds - 1);
	const CGFloat each = (room - (row - 1) * GAP) / row;
	return CGRectMake(i % row * (each + GAP), i / row * (tall + GAP), each, tall);
}

/* Between the boxes and the squares is room for a line of words, around this height. */
- (CGFloat)between { return CGRectGetMaxY([self box:self.kinds - 1]) + 24 * big_for(self.bounds.size.width); }

- (CGRect)square:(int)i
{
	const CGFloat room = self.bounds.size.width, side = (room - (ACROSS - 1) * BETWEEN) / ACROSS, step = side + BETWEEN;
	return CGRectMake(i % ACROSS * step, self.between + 15 * big_for(room) + i / ACROSS * step, side, side);
}

- (CGFloat)beside:(int)buffer
{
	const CGRect r = [self square:buffer];
	return buffer % ACROSS < ACROSS - 1 ? CGRectGetMaxX(r) + BETWEEN / 2 : CGRectGetMinX(r) - BETWEEN / 2;
}

/* Lays the drawing out for the width that this view has and returns its height; draws it too when asked. */
- (CGFloat)walk:(BOOL)draw
{
	const CGFloat room = self.bounds.size.width;
	if (!_is.buffers || room < 60) return 0;
	const CGFloat big = big_for(room), letters = 12.5 * big;
	for (int i = 0; draw && i < self.kinds; i++) {
		const CGRect r = [self box:i];
		UIBezierPath *box = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, 0.5, 0.5) cornerRadius:8];
		[[UIColor colorWithWhite:0.17 alpha:1] setFill];
		[[UIColor colorWithWhite:0.29 alpha:1] setStroke];
		[box fill];
		[box stroke];
		put(@(_is.kind[i].name), CGRectMake(r.origin.x + 3, r.origin.y, r.size.width - 6, 20 * big),
		    [UIFont systemFontOfSize:10.3 * big], quiet_colour());
		NSAttributedString *many = text_in(count(_is.kind[i].buffers), 12 * big, UIFontWeightSemibold, text_colour());
		const CGSize size = many.size;
		const CGFloat side = 8 * big, middle = r.origin.y + 23 * big;
		const CGFloat left = CGRectGetMidX(r) - (side + 4 + size.width) / 2;
		square_at(CGRectMake(left, middle - side / 2, side, side), i, 1, NO);
		[many drawAtPoint:CGPointMake(left + side + 4, middle - size.height / 2)];
	}

	CGFloat y = self.between;
	for (int i = 0; draw && i < _is.buffers; i++) square_at([self square:i], _is.block[i].of, 1, [self used:i]);
	if (_bare) return CGRectGetMaxY([self square:_is.buffers - 1]);
	if (draw) {
		line_at(text_in(@"white edge: used in the last second", letters, UIFontWeightRegular, quiet_colour()),
		        0, room, y, NSTextAlignmentLeft);
		line_at(text_in(self.found, letters, UIFontWeightMedium, text_colour()), 0, room, y, NSTextAlignmentRight);
	}

	NSArray<NSString *> *chosen = self.chosen;
	if (draw && chosen) {			/* it lies over the squares beside it, and not outside of this view */
		const CGRect r = CGRectIntersection(CGRectInset([self square:_chosen], -2.5, -2.5),
		                                    CGRectInset(self.bounds, 0.9, 0.9));
		UIBezierPath *ring = [UIBezierPath bezierPathWithRoundedRect:r cornerRadius:7];
		ring.lineWidth = 1.8;
		[accent_colour() setStroke];
		[ring stroke];
	}
	y = CGRectGetMaxY([self square:_is.buffers - 1]) + 17 * big;
	for (int i = 0; draw && i < 2; i++) {
		const CGFloat x = i * (room / 2 + 7);
		NSMutableAttributedString *many = text_in(i ? [self since:_was.bwrite now:_is.bwrite]
		                                            : [self since:_was.bread now:_is.bread],
		                                          letters, UIFontWeightSemibold, text_colour());
		[many appendAttributedString:text_in(i ? @" written to a disk" : @" read from a disk", letters,
		                                     UIFontWeightRegular, quiet_colour())];
		arrow_at(x + 2, y, !i, big);
		line_at(many, x + 17 * big, i ? room : room / 2, y, NSTextAlignmentLeft);
	}
	if (!chosen) return y + 9 * big;

	y += 19 * big;
	if (draw) {
		[line_colour() setFill];
		UIRectFill(CGRectMake(0, y - 0.5, room, 1));
	}
	y += 20 * big;
	if (draw) {
		NSMutableAttributedString *where = text_in(chosen[1], letters, UIFontWeightRegular, quiet_colour());
		const CGFloat side = 14 * big, left = 23 * big;
		square_at(CGRectMake(0, y - side / 2, side, side), _is.block[_chosen].of, 1, [self used:_chosen]);
		line_at(text_in(chosen[0], 14 * big, UIFontWeightSemibold, text_colour()), left,
		        room - ceil(where.size.width) - 8, y, NSTextAlignmentLeft);
		line_at(where, left, room, y, NSTextAlignmentRight);
		line_at(text_in(chosen[2], letters, UIFontWeightRegular, quiet_colour()), left, room, y + 19 * big,
		        NSTextAlignmentLeft);
	}
	return y + 30 * big;
}

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGFloat tall = [self walk:NO];
	if (fabs(_tall.constant - tall) > 0.5) _tall.constant = tall;
}

- (void)drawRect:(CGRect)dirty
{
	[self walk:YES];
}

- (void)tapped:(UITapGestureRecognizer *)tap
{
	const CGPoint at = [tap locationInView:self];
	for (int i = 0; i < _is.buffers; i++)
		if (CGRectContainsPoint(CGRectInset([self square:i], -BETWEEN / 2, -BETWEEN / 2), at)) _chosen = i;
	[self showIt];
	if (self.tapped) self.tapped();
}

@end
