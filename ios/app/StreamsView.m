/*
 * ios/app/StreamsView.m -- the open streams of kappara as a drawing
 */
#import "StreamsView.h"
#import "Charts.h"

enum { NEW_FOR = 6 };			/* seconds that a new kind keeps its ring */

UIColor *piece_colour(int what)
{
	return what == PIECE_HEAD   ? [accent_colour() colorWithAlphaComponent:0.28]
	     : what == PIECE_DRIVER ? [second_colour() colorWithAlphaComponent:0.30]
	     : [UIColor colorWithRed:0.19 green:0.19 blue:0.2 alpha:1];
}

/* A little smaller than the widths say: with letters that just fit, iOS still cut "proc-stream" to
 * "proc-stre..." in the simulated iPhone. */
void put(NSString *text, CGRect in, UIFont *font, UIColor *colour)
{
	static NSMutableParagraphStyle *middle;
	if (!middle) {
		middle = [NSMutableParagraphStyle new];
		middle.alignment     = NSTextAlignmentCenter;
		middle.lineBreakMode = NSLineBreakByTruncatingTail;
	}
	CGSize size = [text sizeWithAttributes:@{ NSFontAttributeName: font }];
	if (size.width > in.size.width && size.width > 0) {
		const CGFloat least = MIN(8, 0.75 * font.pointSize);
		font = [font fontWithSize:MAX(font.pointSize * in.size.width / size.width * 0.94, least)];
		size = [text sizeWithAttributes:@{ NSFontAttributeName: font }];
	}
	[text drawInRect:CGRectMake(in.origin.x, CGRectGetMidY(in) - size.height / 2, in.size.width, size.height)
	  withAttributes:@{ NSFontAttributeName: font, NSForegroundColorAttributeName: colour,
	                    NSParagraphStyleAttributeName: middle }];
}

void box_at(CGRect r, const char *name, const char *under, int what, CGFloat letters)
{
	const CGFloat tall = r.size.height;
	CGRect in = CGRectInset(r, under ? 3.5 : 5, 0);
	[piece_colour(what) setFill];
	[[UIBezierPath bezierPathWithRoundedRect:r cornerRadius:8] fill];
	if (under) {
		put(@(under), CGRectMake(in.origin.x, r.origin.y + 0.5 * tall, in.size.width, 0.45 * tall),
		    [UIFont systemFontOfSize:0.74 * letters weight:UIFontWeightRegular],
		    [text_colour() colorWithAlphaComponent:0.75]);
		in = CGRectMake(in.origin.x, r.origin.y + 0.08 * tall, in.size.width, 0.55 * tall);
	}
	put(@(name), in, [UIFont systemFontOfSize:letters weight:UIFontWeightMedium], text_colour());
}

void link_at(CGFloat x, CGFloat from, CGFloat to, BOOL down)
{
	const CGFloat a = from + 3, b = to - 3, up = down ? x + 7 : x;
	if (b - a < 6) return;
	UIColor *grey = [UIColor colorWithWhite:0.46 alpha:1];
	UIBezierPath *lines = [UIBezierPath bezierPath], *heads = [UIBezierPath bezierPath];
	if (down) {
		[lines moveToPoint:CGPointMake(x - 7, a)];
		[lines addLineToPoint:CGPointMake(x - 7, b - 3)];
		[heads moveToPoint:CGPointMake(x - 7, b)];
		[heads addLineToPoint:CGPointMake(x - 10.2, b - 4.4)];
		[heads addLineToPoint:CGPointMake(x - 3.8, b - 4.4)];
		[heads closePath];
	}
	[lines moveToPoint:CGPointMake(up, b)];
	[lines addLineToPoint:CGPointMake(up, a + 3)];
	lines.lineWidth = 1.4;
	[heads moveToPoint:CGPointMake(up, a)];
	[heads addLineToPoint:CGPointMake(up - 3.2, a + 4.4)];
	[heads addLineToPoint:CGPointMake(up + 3.2, a + 4.4)];
	[heads closePath];
	[grey setStroke];
	[grey setFill];
	[lines stroke];
	[heads fill];
}

/* A place with a dashed edge: no piece of a stream stands there, and the words say what does. */
static void dashed_at(CGRect r, NSString *says, CGFloat letters)
{
	const CGFloat dash[] = { 4, 3 };
	UIBezierPath *edge = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, 0.5, 0.5) cornerRadius:8];
	[edge setLineDash:dash count:2 phase:0];
	edge.lineWidth = 1;
	[line_colour() setStroke];
	[edge stroke];
	put(says, CGRectInset(r, 5, 0), [UIFont systemFontOfSize:letters - 1 weight:UIFontWeightRegular],
	    quiet_colour());
}

static void ring_at(CGRect r)
{
	UIBezierPath *ring = [UIBezierPath bezierPathWithRoundedRect:r cornerRadius:12];
	ring.lineWidth = 1.6;
	[accent_colour() setStroke];
	[ring stroke];
}

/* What stands side by side in the drawing: one kind, or the kinds that meet at one driver. */
struct block {
	int units;				/* how many places beside each other it takes */
	int kind;				/* that kind; -1: several */
	int above[STATUS_STREAMS], aboves;	/* those that end in the driver */
	int below[STATUS_STREAMS], belows;	/* those that are linked under it */
};

/* The sizes of one drawing. */
struct measures {
	CGFloat wide, gap;			/* a place for a kind, and the room between two */
	CGFloat box, link, top;			/* a piece; between two pieces; name and number above them */
	CGFloat head;				/* a stream head, and VFS over it: there is a function under the name */
	CGFloat letters;
};

/* A stream head in a row of the drawing, and who reads and writes there. */
struct column {
	CGFloat x;
	int     kernel;
};

@implementation StreamsView {
	struct status_stream _kind[STATUS_STREAMS];	/* in the order that they are drawn in */
	BOOL                 _fresh[STATUS_STREAMS];	/* it came a moment ago */
	int                  _kinds;
	struct status_layer  _entry[STATUS_ENTRIES];	/* what a read of a program goes through: VFS, the stream head */
	int                  _entries;
	NSMutableDictionary<NSString *, NSNumber *> *_seen;	/* the kinds that are open: when each came */
	BOOL                 _looked;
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

/* Two kinds are the same when kappara printed the same pieces and remarks for them. */
static NSString *key_of(const struct status_stream *k)
{
	NSMutableString *key = [NSMutableString string];
	for (int i = 0; i < k->pieces; i++) [key appendFormat:@"%s>", k->piece[i]];
	[key appendFormat:@"[%s][%s]%d%d", k->note, k->under, k->left_out, k->kernel];
	return key;
}

/* Which of two kinds stands first.  Only what the kinds are made of decides it, never how many
 * are open or which came first, so that the same streams give the same drawing at every look.
 *
 * Those that programs have open come before the kernel's own.  Then the kind with more pieces comes
 * first, and of two with as many the one whose pieces come first by their names.  So a stream that is
 * a head and no more, as a pipe is whose other end was closed, stands behind the others of programs,
 * and moves none of them when it comes and goes. */
static BOOL before(const struct status_stream *a, const struct status_stream *b)
{
	const int ta = a->pieces + a->left_out, tb = b->pieces + b->left_out;
	if (a->kernel != b->kernel) return b->kernel;
	if (ta != tb) return ta > tb;
	for (int i = 0; i < a->pieces && i < b->pieces; i++) {
		const int c = strcmp(a->piece[i], b->piece[i]);
		if (c) return c < 0;
	}
	const int c = strcmp(a->note, b->note);
	return c ? c < 0 : strcmp(a->under, b->under) < 0;
}

- (void)show:(const struct status *)s
{
	const NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
	const int n = MIN(s->streams, STATUS_STREAMS);
	NSMutableDictionary<NSString *, NSNumber *> *seen = [NSMutableDictionary dictionary];
	for (int i = 0; i < n; i++) {
		NSString *key = key_of(&s->stream[i]);
		seen[key] = _seen[key] ?: @(_looked ? now : -1e9);
	}
	/* What a full list of kappara left out is not gone, and is not new when it is back. */
	if (s->streams_cut)
		for (NSString *key in _seen)
			if (!seen[key]) seen[key] = _seen[key];
	_seen   = seen;
	_looked = YES;

	NSMutableString *says = [NSMutableString string];
	_entries = s->entries;
	memcpy(_entry, s->entry, sizeof _entry);
	for (int i = 0; i < _entries; i++) [says appendFormat:@"%s, %s.  ", _entry[i].name, _entry[i].reads];
	_kinds = 0;
	for (int i = 0; i < n; i++) {
		int at = _kinds++;
		for (; at && before(&s->stream[i], &_kind[at - 1]); at--) {
			_kind[at]  = _kind[at - 1];
			_fresh[at] = _fresh[at - 1];
		}
		_kind[at]  = s->stream[i];
		_fresh[at] = now - _seen[key_of(&s->stream[i])].doubleValue < NEW_FOR;
	}
	for (int i = 0; i < _kinds; i++) {
		[says appendFormat:_kind[i].kernel ? @"%s, %d open, kernel:" : @"%s, %d open:", _kind[i].name,
		                   _kind[i].count];
		for (int k = 0; k < _kind[i].pieces; k++) {
			if (_kind[i].left_out && k == _kind[i].pieces - 1)
				[says appendFormat:@" %d more modules", _kind[i].left_out];
			[says appendFormat:@" %s", _kind[i].piece[k]];
		}
		[says appendString:_kind[i].under[0] ? [NSString stringWithFormat:@", linked under %s.  ",
		                                                                  _kind[i].under] : @".  "];
	}
	self.accessibilityLabel = says;
	[self setNeedsLayout];
	[self setNeedsDisplay];
}

- (void)clear
{
	_kinds  = _entries = 0;
	_seen   = nil;
	_looked = NO;
	self.accessibilityLabel = nil;
	[self setNeedsLayout];
	[self setNeedsDisplay];
}

/* Kinds with the same number meet at one driver.  When none of them is above it, nothing shows
 * that driver, and each is drawn by itself. */
- (int)blocks:(struct block *)block
{
	int n = 0;
	BOOL done[STATUS_STREAMS] = { NO };
	for (int i = 0; i < _kinds; i++) {
		if (done[i]) continue;
		struct block *b = &block[n++];
		memset(b, 0, sizeof *b);
		b->kind  = i;
		b->units = 1;
		done[i]  = YES;
		const int group = _kind[i].group;
		int above = 0;
		for (int k = 0; group && k < _kinds; k++) above += _kind[k].group == group && !_kind[k].below;
		if (!above) continue;
		b->kind = -1;
		for (int k = 0; k < _kinds; k++) {
			if (_kind[k].group != group) continue;
			done[k] = YES;
			if (_kind[k].below) b->below[b->belows++] = k;
			else b->above[b->aboves++] = k;
		}
		b->units = MAX(b->aboves, b->belows);
	}
	return n;
}

/* The pieces `from` up to `to` of a kind, downwards from `top`; returns where the last one
 * ends.  The first piece of a stream is its head, by what /proc/streams is; a piece of the same
 * name further down is a head too, as the other end of a pipe is.  The last one is the driver.
 * A kind with more modules than there is room for has a place above its driver that says how
 * many more there are.  Under the name of a stream head that a program reads from stands the
 * function that VFS calls there. */
- (CGFloat)pieces:(const struct status_stream *)k from:(int)from to:(int)to x:(CGFloat)x top:(CGFloat)top
             with:(const struct measures *)m draw:(BOOL)draw
{
	for (int i = from; i < to; i++) {
		const CGFloat tall = i ? m->box : m->head;
		const char *reads = NULL;
		for (int e = 0; e < _entries && !i && !k->kernel; e++)
			if (!strcmp(_entry[e].name, k->piece[0]) && _entry[e].reads[0]) reads = _entry[e].reads;
		if (draw && i > from) link_at(x + m->wide / 2, top - m->link, top, YES);
		if (draw)
			box_at(CGRectMake(x, top, m->wide, tall), k->piece[i], reads,
			       !strcmp(k->piece[i], k->piece[0]) ? PIECE_HEAD
			       : i == k->pieces - 1 ? PIECE_DRIVER : PIECE_MODULE, m->letters);
		top += tall + m->link;
		if (!k->left_out || i != k->pieces - 2) continue;
		if (draw) {
			link_at(x + m->wide / 2, top - m->link, top, YES);
			dashed_at(CGRectMake(x, top, m->wide, m->box),
			          [NSString stringWithFormat:@"%d more", k->left_out], m->letters);
		}
		top += m->box + m->link;
	}
	return top - m->link;
}

/* The name of a kind and how many of it are open, above its pieces; and what kappara remarks
 * about these streams, when that says more than their name: "EOF" for a pipe whose other end
 * was closed. */
- (void)name:(const struct status_stream *)k x:(CGFloat)x y:(CGFloat)y with:(const struct measures *)m
{
	const CGRect all = CGRectMake(x - m->gap / 2 + 2, y, m->wide + m->gap - 4, m->top);
	NSString *open = [NSString stringWithFormat:@"%d open", k->count];
	if (k->note[0] && strcmp(k->note, k->name)) open = [open stringByAppendingFormat:@", %s", k->note];
	put(@(k->name), CGRectMake(all.origin.x, y, all.size.width, m->top * 0.5),
	    [UIFont systemFontOfSize:m->letters weight:UIFontWeightSemibold], text_colour());
	put(open,
	    CGRectMake(all.origin.x, y + m->top * 0.42, all.size.width, m->top * 0.5),
	    [UIFont monospacedDigitSystemFontOfSize:m->letters - 1 weight:UIFontWeightRegular], quiet_colour());
}

/* What stands over the stream heads of one row (ADR-0066).  A program reads and writes through VFS, which
 * stands over its streams as it does over the files in the picture Stack.  The kernel's own streams no
 * program has open, and the place over them says so.  Neighbours have one box. */
- (void)over:(const struct column *)row count:(int)n y:(CGFloat)y with:(const struct measures *)m
{
	for (int i = 0, end = 0; _entries && i < n; i = end) {
		for (end = i + 1; end < n && row[end].kernel == row[i].kernel; end++) { }
		const CGRect r = CGRectMake(row[i].x, y + m->top, row[end - 1].x + m->wide - row[i].x, m->head);
		if (row[i].kernel) dashed_at(r, @"kernel", m->letters + 1);
		else box_at(r, _entry[0].name, _entry[0].reads[0] ? _entry[0].reads : NULL, PIECE_HEAD, m->letters);
		for (int k = i; k < end; k++)
			link_at(row[k].x + m->wide / 2, CGRectGetMaxY(r), CGRectGetMaxY(r) + m->link, YES);
	}
}

/* Lays the drawing out for the width that this view has and returns its height; draws it too
 * when asked.  Four kinds stand in a row, and more when one driver has more above or under it;
 * what does not fit begins a new row. */
- (CGFloat)walk:(BOOL)draw
{
	struct block block[STATUS_STREAMS];
	const int blocks = [self blocks:block];
	const CGFloat edge = 5;			/* a ring is wider than what it is around */
	const CGFloat room = self.bounds.size.width - 2 * edge;
	if (!blocks || room < 60) return 0;
	int in_row = 4;
	for (int i = 0; i < blocks; i++) in_row = MAX(in_row, block[i].units);
	const CGFloat big = MIN(text_scale(), 1.25 * screen_scale());
	struct measures m = { .box = 30 * big, .link = 18, .top = 40 * big, .letters = 13 * big };
	m.head = (_entries ? 38 : 30) * big;
	m.wide = MIN(84 * screen_scale(), (room - (in_row - 1) * 6) / in_row);
	m.gap  = (room - in_row * m.wide) / (in_row - 1);

	const CGFloat over = m.top + (_entries ? m.head + m.link : 0);	/* from the top of a row to its stream heads */
	struct column row[STATUS_STREAMS];
	CGFloat y = edge + 1, lowest = 0;
	int used = 0, columns = 0;
	for (int i = 0; i < blocks; i++) {
		const struct block *b = &block[i];
		if (used + b->units > in_row) {
			if (draw) [self over:row count:columns y:y with:&m];
			y = lowest + 26;
			used = columns = 0;
		}
		const CGFloat x = edge + used * (m.wide + m.gap);
		used += b->units;
		if (b->kind >= 0) {
			const struct status_stream *k = &_kind[b->kind];
			row[columns++] = (struct column){ x, k->kernel };
			if (draw) [self name:k x:x y:y with:&m];
			const CGFloat end = [self pieces:k from:0 to:k->pieces x:x top:y + over with:&m draw:draw];
			if (draw && _fresh[b->kind]) ring_at(CGRectMake(x - 4, y - 5, m.wide + 8, end - y + 9.5));
			lowest = MAX(lowest, end);
			continue;
		}
		/* A multiplexor: its kinds above it without their last piece, which is the driver
		 * itself, as one wide box; under it the others without their heads, which the
		 * driver took the place of. */
		int deep = 0;
		for (int k = 0; k < b->aboves; k++) {
			const struct status_stream *of = &_kind[b->above[k]];
			deep = MAX(deep, of->pieces - 1 + (of->left_out ? 1 : 0));
		}
		const CGFloat all = b->units * m.wide + (b->units - 1) * m.gap;
		const CGFloat bar = y + over + deep * (m.box + m.link) + m.head - m.box;
		for (int k = 0; k < b->aboves; k++) {
			const struct status_stream *of = &_kind[b->above[k]];
			const CGFloat at = x + (k + (b->units - b->aboves) / 2.0) * (m.wide + m.gap);
			row[columns++] = (struct column){ at, of->kernel };
			if (draw) [self name:of x:at y:y with:&m];
			const CGFloat end = [self pieces:of from:0 to:of->pieces - 1 x:at top:y + over with:&m draw:draw];
			if (!draw) continue;
			link_at(at + m.wide / 2, end, bar, YES);
			if (_fresh[b->above[k]]) ring_at(CGRectMake(at - 4, y - 5, m.wide + 8, end - y + 9.5));
		}
		const struct status_stream *first = &_kind[b->above[0]];
		if (draw)
			box_at(CGRectMake(x, bar, all, m.box), first->piece[first->pieces - 1], NULL, PIECE_DRIVER,
			       m.letters);
		CGFloat end = bar + m.box;
		for (int k = 0; k < b->belows; k++) {
			const struct status_stream *of = &_kind[b->below[k]];
			const CGFloat at = x + (k + (b->units - b->belows) / 2.0) * (m.wide + m.gap);
			const CGFloat top = bar + m.box + m.link;
			if (of->pieces < 2) continue;
			if (draw) link_at(at + m.wide / 2, bar + m.box, top, YES);
			const CGFloat last = [self pieces:of from:1 to:of->pieces x:at top:top with:&m draw:draw];
			if (draw && _fresh[b->below[k]]) ring_at(CGRectMake(at - 4, top - 4, m.wide + 8, last - top + 8));
			end = MAX(end, last);
		}
		lowest = MAX(lowest, end);
	}
	if (draw) [self over:row count:columns y:y with:&m];
	return lowest + edge + 1;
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

@end

@implementation ChipsView {
	NSArray<NSString *> *_names;
	NSSet<NSString *>   *_filled;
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

- (void)show:(NSArray<NSString *> *)names filled:(NSSet<NSString *> *)filled
{
	if ([names isEqualToArray:_names] && [filled isEqualToSet:_filled]) return;
	_names  = names;
	_filled = filled;
	self.accessibilityLabel = [names componentsJoinedByString:@", "];
	[self setNeedsLayout];
	[self setNeedsDisplay];
}

- (CGFloat)walk:(BOOL)draw
{
	const CGFloat room = self.bounds.size.width, between = 8;
	UIFont *plain  = [UIFont systemFontOfSize:13 * text_scale() weight:UIFontWeightRegular];
	UIFont *strong = [UIFont systemFontOfSize:13 * text_scale() weight:UIFontWeightSemibold];
	const CGFloat tall = plain.lineHeight + 10;
	CGFloat x = 0, y = 0;
	if (room < 60) return 0;
	for (NSString *name in _names) {
		const BOOL on = [_filled containsObject:name];
		NSDictionary *look = @{ NSFontAttributeName: on ? strong : plain,
		                        NSForegroundColorAttributeName: on ? text_colour() : quiet_colour() };
		const CGFloat wide = MIN([name sizeWithAttributes:look].width + 20, room);
		if (x > 0 && x + wide > room) {
			x = 0;
			y += tall + between;
		}
		if (draw) {
			const CGRect r = CGRectMake(x, y, wide, tall);
			if (on) {
				[[UIColor colorWithRed:0.23 green:0.23 blue:0.24 alpha:1] setFill];
				[[UIBezierPath bezierPathWithRoundedRect:r cornerRadius:8] fill];
			} else {
				UIBezierPath *edge = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, 0.5, 0.5)
				                                                cornerRadius:8];
				edge.lineWidth = 1;
				[line_colour() setStroke];
				[edge stroke];
			}
			put(name, CGRectInset(r, 8, 0), on ? strong : plain, on ? text_colour() : quiet_colour());
		}
		x += wide + between;
	}
	return _names.count ? y + tall : 0;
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

@end
