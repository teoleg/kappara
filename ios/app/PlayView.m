/*
 * ios/app/PlayView.m -- the way of each block in a record of kappara, one after the other, slowly
 */
#import "PlayView.h"
#import "BlocksView.h"
#import "Charts.h"
#import "MapView.h"
#import "Parts.h"

#include <math.h>

/* What stands under each other.  Each has a name on the left and a line of yellow words. */
enum { ROW_PROGRAMS, ROW_SYSTEM, ROW_BUFFERS, ROW_DISKS, ROWS };
/* The parts of the yellow line. */
enum { TO_SYSTEM, TO_BUFFER, TO_DRIVER, TO_DISK, PARTS };
enum { PLACES = 12, CORNERS = 12 };		/* of programs beside each other, and of a way */

static const double STEP_SECONDS = 2, ALL_SECONDS = 60;		/* a step, and all of them at most */

/* A step, in parts of its time: first the line, then the block, which goes to its buffer and on from there.  A block that
 * was in memory needs no driver and no disk. */
struct span { double from, to; };
struct plan { struct span line[PARTS], block[2]; };
static const struct plan PLANS[] = {
	[STEP_FOUND] = { .line  = { { 0, 0.12 }, { 0.12, 0.32 } },
	                 .block = { { 0.40, 0.75 } } },
	[STEP_READ]  = { .line  = { { 0, 0.08 }, { 0.08, 0.20 }, { 0.20, 0.30 }, { 0.30, 0.36 } },
	                 .block = { { 0.38, 0.66 }, { 0.68, 0.84 } } },
	[STEP_WRITE] = { .line  = { { 0, 0.08 }, { 0.08, 0.20 }, { 0.20, 0.30 }, { 0.30, 0.36 } },
	                 .block = { { 0.38, 0.52 }, { 0.54, 0.82 } } },
};

static double done_of(struct span s, double now)
{
	return s.to > s.from ? fmin(fmax((now - s.from) / (s.to - s.from), 0), 1) : 0;
}

/* Slowly at its beginning and at its end. */
static double smooth(double x) { return x * x * (3 - 2 * x); }

/* ---- a way with corners ---------------------------------------------- */

struct way {
	int     n;
	CGPoint at[CORNERS];
};

static void corner(struct way *w, CGFloat x, CGFloat y)
{
	if (w->n < CORNERS) w->at[w->n++] = CGPointMake(x, y);
}

/* Where one is after this part of it. */
static CGPoint point_on(const struct way *w, double part)
{
	double left = 0;
	for (int i = 1; i < w->n; i++) left += hypot(w->at[i].x - w->at[i - 1].x, w->at[i].y - w->at[i - 1].y);
	left *= part;
	for (int i = 1; i < w->n; i++) {
		const CGPoint a = w->at[i - 1], b = w->at[i];
		const double far = hypot(b.x - a.x, b.y - a.y);
		if (far > 0 && left <= far)
			return CGPointMake(a.x + (b.x - a.x) * left / far, a.y + (b.y - a.y) * left / far);
		left -= far;
	}
	return w->n ? w->at[w->n - 1] : CGPointZero;
}

/* So far from the corner `a` on the way to `b`, and never farther than the middle of it. */
static CGPoint towards(CGPoint a, CGPoint b, CGFloat far)
{
	const CGFloat all = hypot(b.x - a.x, b.y - a.y), part = all > 0 ? MIN(far / all, 0.5) : 0;
	return CGPointMake(a.x + (b.x - a.x) * part, a.y + (b.y - a.y) * part);
}

/* Its corners are round. */
static UIBezierPath *path_of(const struct way *w)
{
	UIBezierPath *path = [UIBezierPath bezierPath];
	for (int i = 0; i < w->n; i++) {
		if (!i) {
			[path moveToPoint:w->at[i]];
		} else if (i == w->n - 1) {
			[path addLineToPoint:w->at[i]];
		} else {
			[path addLineToPoint:towards(w->at[i], w->at[i - 1], 7)];
			[path addQuadCurveToPoint:towards(w->at[i], w->at[i + 1], 7) controlPoint:w->at[i]];
		}
	}
	return path;
}

/* ---- what is yellow -------------------------------------------------- */

static CAShapeLayer *yellow_line(CGFloat width)
{
	CAShapeLayer *l = [CAShapeLayer layer];
	l.fillColor   = NULL;
	l.strokeColor = fourth_colour().CGColor;
	l.lineWidth   = width;
	l.lineCap     = kCALineCapRound;
	l.lineJoin    = kCALineJoinRound;
	l.opacity     = 0;
	return l;
}

/* Around what the line has reached.  What is small has a soft shine too. */
static CAShapeLayer *yellow_ring(BOOL shines)
{
	CAShapeLayer *ring = yellow_line(shines ? 2.3 : 1.8), *shine = yellow_line(4);
	shine.opacity = 0.28;
	if (shines) [ring addSublayer:shine];
	return ring;
}

/* `r` is empty: there is nothing to go around. */
static void put_ring(CAShapeLayer *ring, CGRect r, CGFloat round)
{
	CAShapeLayer *shine = (CAShapeLayer *)ring.sublayers.firstObject;
	const CGFloat out = shine ? 1.6 : -0.5;
	ring.path = shine.path = NULL;
	if (CGRectIsEmpty(r)) return;
	ring.path  = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, -out, -out) cornerRadius:round + out].CGPath;
	shine.path = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, -3.5, -3.5) cornerRadius:round + 3.5].CGPath;
}

/* The block that moves: a square as in the pictures, with a yellow edge. */
static UIImage *moving_block(int kind, CGFloat side)
{
	UIGraphicsImageRenderer *paper = [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(side, side)];
	return [paper imageWithActions:^(UIGraphicsImageRendererContext *on) {
		(void)on;
		const CGRect r = CGRectInset(CGRectMake(0, 0, side, side), 1.2, 1.2);
		UIBezierPath *edge = [UIBezierPath bezierPathWithRoundedRect:r cornerRadius:0.25 * r.size.width];
		[card_colour() setFill];
		[edge fill];
		square_at(r, kind, 1, NO);
		edge.lineWidth = 2.4;
		[fourth_colour() setStroke];
		[edge stroke];
	}];
}

@implementation PlayView {
	struct status_bio     _record;
	struct status_buf     _buf;		/* the kinds, and what is in the buffers at this moment */
	struct status_layers  _layers;
	struct status_extents _maps;
	int                   _program[STATUS_STEPS];	/* of each step, the place of its program, */
	int                   _programs;		/* and how many places are taken */

	BlocksView         *_blocks;
	MapView            *_map;
	NSLayoutConstraint *_above, *_between;		/* the room over each of them */
	UIView             *_over;			/* has the line and the rings */
	NSArray<CAShapeLayer *> *_lines, *_rings;	/* the first ring is around the program, the others where a line ends */
	NSArray<UILabel *> *_titles, *_words;		/* of each row */
	NSArray<UILabel *> *_balls, *_names;		/* of each place */
	CGFloat             _big;			/* the letters fit this size now */
	UIImageView        *_block;			/* it moves */
	struct way          _high, _low;		/* from the box of its kind to its buffer, and from there to the disk */

	CADisplayLink      *_link;
	CFTimeInterval      _last;
	double              _at;		/* seconds since the first step began */
	int                 _now;		/* the step that it shows, from 0 */
	int                 _held;		/* so many steps are in what the pictures show */
}

static NSArray<UILabel *> *labels(NSUInteger n, UIView *in, UIColor *colour)
{
	NSMutableArray<UILabel *> *all = [NSMutableArray array];
	while (all.count < n) {
		UILabel *l = label(12.5, UIFontWeightRegular, colour);
		[in addSubview:l];
		[all addObject:l];
	}
	return all;
}

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	self.isAccessibilityElement = YES;
	_blocks = [BlocksView new];
	_map    = [MapView new];
	_over   = [UIView new];
	_blocks.bare = YES;
	_blocks.isAccessibilityElement = _map.isAccessibilityElement = NO;
	_blocks.userInteractionEnabled = NO;
	_blocks.translatesAutoresizingMaskIntoConstraints = _map.translatesAutoresizingMaskIntoConstraints = NO;
	[self addSubview:_blocks];
	[self addSubview:_map];
	[self addSubview:_over];
	_above   = [_blocks.topAnchor constraintEqualToAnchor:self.topAnchor];
	_between = [_map.topAnchor constraintEqualToAnchor:_blocks.bottomAnchor];
	[NSLayoutConstraint activateConstraints:@[
		_above, _between,
		[_map.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
		[_blocks.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
		[_blocks.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
		[_map.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
		[_map.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
	]];

	NSMutableArray<CAShapeLayer *> *lines = [NSMutableArray array];
	NSMutableArray<CAShapeLayer *> *rings = [NSMutableArray arrayWithObject:yellow_ring(YES)];
	for (int i = 0; i < PARTS; i++) {
		[lines addObject:yellow_line(2.4)];
		[rings addObject:yellow_ring(i == TO_BUFFER || i == TO_DISK)];
	}
	for (CAShapeLayer *l in [lines arrayByAddingObjectsFromArray:rings]) [_over.layer addSublayer:l];
	_lines = lines;
	_rings = rings;

	_balls  = labels(PLACES, self, UIColor.whiteColor);
	_names  = labels(PLACES, self, text_colour());
	_titles = labels(ROWS, self, text_colour());
	_words  = labels(ROWS, self, fourth_colour());
	for (UILabel *l in _balls) {
		l.textAlignment       = NSTextAlignmentCenter;
		l.backgroundColor     = accent_colour();
		l.layer.masksToBounds = YES;
	}
	/* The line can go under these. */
	for (UILabel *l in [_titles arrayByAddingObjectsFromArray:_words]) l.backgroundColor = card_colour();
	for (UILabel *l in _words) {
		l.minimumScaleFactor = 0.85;
		l.lineBreakMode = NSLineBreakByTruncatingMiddle;
	}
	_titles[ROW_PROGRAMS].text = @"Programs";
	_titles[ROW_BUFFERS].text  = @"Buffers";
	_titles[ROW_DISKS].text    = @"Disks";
	_block = [UIImageView new];
	[self addSubview:_block];
	return self;
}

/* ---- what it plays --------------------------------------------------- */

/* Each program gets its place when it comes, and keeps it: nothing jumps.  When there are more than places, the last ones
 * have the last one together. */
- (void)take:(const struct status_bio *)r kinds:(const struct status_buf *)b layers:(const struct status_layers *)l
        maps:(const struct status_extents *)e
{
	int tid[STATUS_STEPS], n = 0, last = b->kinds - 1;
	[self stop];
	_record = *r;
	_buf    = *b;
	_layers = *l;
	_maps   = *e;
	for (int i = 0; i < r->steps; i++) {
		int at = 0;
		while (at < n && tid[at] != r->step[i].tid) at++;
		if (at == n) tid[n++] = r->step[i].tid;
		_program[i] = MIN(at, PLACES - 1);
	}
	_programs = MIN(n, PLACES);
	for (int i = r->steps - 1; i >= 0; i--) [self name:_program[i] after:&r->step[i]];
	/* kappara's last kind is for blocks that are in no file system.  Mostly the whole record has none, and then that kind
	 * gets no box. */
	BOOL needed = last < 1;
	for (int i = 0; i < r->buffers; i++) needed |= r->held[i].of >= last;
	for (int i = 0; i < r->steps; i++) needed |= r->step[i].block.of >= last;
	if (!needed) _buf.kinds = last;
}

- (void)name:(int)place after:(const struct status_step *)s
{
	_balls[(NSUInteger)place].text = [NSString stringWithFormat:@"%d", s->tid];
	_names[(NSUInteger)place].text = @(s->who);
}

/* What is said of a step, for each row. */
- (NSArray<NSString *> *)tell:(const struct status_step *)s
{
	const struct status_block *b = &s->block;
	const struct status_layer *driver = status_above(&_layers, b->disk, 1), *buffers = status_above(&_layers, b->disk, 2);
	const BOOL writes = s->does == STEP_WRITE;
	NSString *what  = b->file[0] ? @(b->file) : strcmp(b->kind, "-") ? @(b->kind) : @"a block";
	NSString *where = writes ? @"to the disk" : s->does == STEP_READ ? @"not in memory" : @"in memory", *took = @"";
	if (buffers) where = [NSString stringWithFormat:@"%s: %@", writes ? buffers->writes : buffers->reads, where];
	/* A disk that is not mounted has the name of its driver. */
	if (s->does != STEP_FOUND)
		took = [NSString stringWithFormat:@"%s: %.0f µs",
		        driver ? (writes ? driver->writes : driver->reads) : b->disk, s->took];
	return @[
		[NSString stringWithFormat:@"%@ %@", writes ? @"writes" : @"reads", what],
		[NSString stringWithFormat:@"block %.0f of %s", b->block, b->disk],
		where,
		took,
	];
}

- (NSString *)says
{
	const struct status_step *s = &_record.step[_now];
	const struct status_layer *system = status_above(&_layers, s->block.disk, 3);
	NSArray<NSString *> *tell = [self tell:s];
	NSMutableString *says = [NSMutableString stringWithFormat:@"Block %d of %d: %@, %d, %@.  ", self.step, self.steps,
	                         @(s->who), s->tid, tell[ROW_PROGRAMS]];
	if (system) [says appendFormat:@"In %s: ", system->name];
	[says appendFormat:@"%s, %@.  In buffer %d, %@.  ", s->block.kind, tell[ROW_SYSTEM], s->buffer, tell[ROW_BUFFERS]];
	if (s->does != STEP_FOUND) [says appendFormat:@"%@.  ", tell[ROW_DISKS]];
	return says;
}

/* ---- where everything stands ----------------------------------------- */

static void letters_of(NSArray<UILabel *> *all, CGFloat size, UIFontWeight weight)
{
	for (UILabel *l in all) l.font = [UIFont monospacedDigitSystemFontOfSize:size weight:weight];
}

/* Another step has begun. */
- (void)begin
{
	const struct status_step *s = &_record.step[_now];
	const struct status_layer *system = status_above(&_layers, s->block.disk, 3);
	[self name:_program[_now] after:s];
	_titles[ROW_SYSTEM].text = system ? @(system->name) : nil;
	self.accessibilityLabel = self.says;
	[self lay];
}

/* The programs, each in its place.  Returns how far those are apart. */
- (CGFloat)layPrograms:(CGFloat)first big:(CGFloat)big
{
	const CGFloat round = 12.5 * big, y = 38 * big;
	const CGFloat pitch = MIN(120 * big, (self.bounds.size.width - first + round) / _programs);
	for (int i = 0; i < PLACES; i++) {
		UILabel *ball = _balls[(NSUInteger)i], *name = _names[(NSUInteger)i];
		const CGFloat x = first + i * pitch;
		ball.hidden = i >= _programs;
		name.hidden = i >= _programs || pitch < 80 * big;	/* then it stands in the yellow words */
		ball.frame  = CGRectMake(x - round, y - round, 2 * round, 2 * round);
		name.frame  = CGRectMake(x + round + 8 * big, y - 9 * big, MAX(pitch - 2 * round - 14 * big, 0), 18 * big);
		ball.layer.cornerRadius = round;
		ball.alpha = name.alpha = i == _program[_now] ? 1 : 0.45;
	}
	return pitch;
}

/* The name of a row, from here on, and its yellow words at the right end.  When the line goes through there, at `line`,
 * they stand beside it, where there is more room. */
- (void)layRow:(int)row at:(CGFloat)y from:(CGFloat)left words:(NSString *)text line:(CGFloat)line big:(CGFloat)big
{
	UILabel *name = _titles[(NSUInteger)row], *says = _words[(NSUInteger)row];
	const CGFloat room = self.bounds.size.width, tall = 18 * big;
	if (![says.text isEqualToString:text]) says.text = text;
	const CGFloat wide = ceil(name.intrinsicContentSize.width), next = left + wide + 8 * big;
	CGFloat need = MIN(ceil(says.intrinsicContentSize.width), room - next), at = room - need;
	if (line > at - 6) {
		const CGFloat before = line - 6 - next, behind = room - line - 6;
		at   = before > behind ? next : line + 6;
		need = MIN(need, MAX(before, behind));
	}
	name.frame = CGRectMake(left, y - tall / 2, wide, tall);
	says.frame = CGRectMake(at, y - tall / 2, need, tall);
}

- (void)lay
{
	const CGFloat room = self.bounds.size.width, big = big_for(room);
	if (!_record.steps || room < 60) return;
	if (big != _big) {
		_big = big;
		letters_of(_balls, 11 * big, UIFontWeightBold);
		letters_of(_names, 12.5 * big, UIFontWeightSemibold);
		letters_of(_titles, 14 * big, UIFontWeightSemibold);
		letters_of(_words, 12.5 * big, UIFontWeightMedium);
	}
	const struct status_step *s = &_record.step[_now];
	const CGFloat blocks = CGRectGetMinY(_blocks.frame), map = CGRectGetMinY(_map.frame);
	const CGRect box    = CGRectOffset([_blocks box:s->block.of], 0, blocks);
	const CGRect square = CGRectOffset([_blocks square:s->buffer], 0, blocks);
	const CGFloat first = CGRectGetMidX([_blocks box:0]), pitch = [self layPrograms:first big:big];
	const CGRect ball   = _balls[(NSUInteger)_program[_now]].frame;
	struct way line[PARTS] = { { 0 } };
	struct map_way to;
	const BOOL mapped = [_map way:&to to:&s->block];
	const CGRect driver = CGRectOffset(to.driver, 0, map), part = CGRectOffset(to.part, 0, map);

	/* From the program to the box of this kind, and on between two columns to its buffer. */
	const CGFloat from = CGRectGetMidX(ball), kind = CGRectGetMidX(box), middle = CGRectGetMidY(square);
	const CGFloat beside = [_blocks beside:s->buffer], under = CGRectGetMaxY(box) + 8.5 * big;
	corner(&line[TO_SYSTEM], from, CGRectGetMaxY(ball) + 2.7);
	corner(&line[TO_SYSTEM], from, 62 * big);
	corner(&line[TO_SYSTEM], kind, 62 * big);
	corner(&line[TO_SYSTEM], kind, CGRectGetMinY(box));
	corner(&line[TO_BUFFER], kind, CGRectGetMaxY(box));
	corner(&line[TO_BUFFER], kind, under);
	corner(&line[TO_BUFFER], beside, under);
	corner(&line[TO_BUFFER], beside, middle);
	_high.n = 0;
	corner(&_high, kind, CGRectGetMidY(box));
	for (int i = 1; i < 4; i++) corner(&_high, line[TO_BUFFER].at[i].x, line[TO_BUFFER].at[i].y);
	corner(&_high, CGRectGetMidX(square), middle);

	/* On to the driver of its disk, and through the disk's name and its map to the block.  A disk without a map has no box
	 * for its driver either: there the line ends under the buffers. */
	const CGFloat low = CGRectGetMaxY(_blocks.frame), bend = low + (mapped ? 17 : 30) * big;
	const CGFloat in = mapped ? CGRectGetMaxX(driver) - 17 * big : beside;
	corner(&line[TO_DRIVER], beside, middle);
	corner(&line[TO_DRIVER], beside, bend);
	corner(&line[TO_DRIVER], in, bend);
	_low.n = 0;
	corner(&_low, CGRectGetMidX(square), middle);
	for (int i = 0; i < 3; i++) corner(&_low, line[TO_DRIVER].at[i].x, line[TO_DRIVER].at[i].y);
	if (mapped) {
		const CGFloat turn = map + to.down.y;
		corner(&line[TO_DRIVER], in, CGRectGetMinY(driver));
		corner(&line[TO_DISK], to.down.x, CGRectGetMaxY(driver));
		corner(&line[TO_DISK], to.down.x, turn);
		corner(&line[TO_DISK], to.beside, turn);
		corner(&line[TO_DISK], to.beside, CGRectGetMidY(part));
		corner(&_low, in, CGRectGetMidY(driver));
		corner(&_low, to.down.x, CGRectGetMidY(driver));
		for (int i = 1; i < 4; i++) corner(&_low, line[TO_DISK].at[i].x, line[TO_DISK].at[i].y);
		corner(&_low, CGRectGetMidX(part), CGRectGetMidY(part));
	}

	NSArray<NSString *> *tell = [self tell:s];
	NSString *who = pitch < 80 * big ? [NSString stringWithFormat:@"%@ %@", @(s->who), tell[ROW_PROGRAMS]] : tell[ROW_PROGRAMS];
	[self layRow:ROW_PROGRAMS at:8 * big from:0 words:who line:0 big:big];
	[self layRow:ROW_SYSTEM at:80 * big from:first + 14 * big words:tell[ROW_SYSTEM] line:kind big:big];
	[self layRow:ROW_BUFFERS at:blocks + CGRectGetMinY([_blocks square:0]) - 15 * big from:0 words:tell[ROW_BUFFERS]
	        line:beside big:big];
	[self layRow:ROW_DISKS at:low + 43 * big from:0 words:tell[ROW_DISKS] line:in big:big];

	const CGFloat side = 16.4 * big;
	_block.bounds = CGRectMake(0, 0, side, side);
	_block.image  = moving_block(s->block.of, side);

	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	for (int i = 0; i < PARTS; i++) _lines[(NSUInteger)i].path = path_of(&line[i]).CGPath;
	put_ring(_rings[0], ball, ball.size.width / 2);
	put_ring(_rings[1 + TO_SYSTEM], box, 8);
	put_ring(_rings[1 + TO_BUFFER], square, 0.25 * square.size.width);
	put_ring(_rings[1 + TO_DRIVER], driver, 8);
	put_ring(_rings[1 + TO_DISK], part, 0.25 * part.size.width);
	[CATransaction commit];
}

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGFloat big = big_for(self.bounds.size.width);
	if (fabs(_above.constant - 92 * big) > 0.5) _above.constant = 92 * big;
	if (fabs(_between.constant - 56 * big) > 0.5) _between.constant = 56 * big;
	_over.frame = self.bounds;
	[self lay];
	[self draw];
}

/* ---- what moves ------------------------------------------------------ */

- (double)each { return MIN(STEP_SECONDS, ALL_SECONDS / MAX(_record.steps, 1)); }

/* What is in the buffers after so many steps, in both pictures: on its disk a part is bright when it is in one. */
- (void)hold:(int)steps
{
	_held = steps;
	status_after(&_buf, &_record, steps);
	[_blocks show:&_buf];
	[_map show:&_maps with:&_buf];
}

- (void)draw
{
	if (!_record.steps) return;
	const struct status_step *s = &_record.step[_now];
	const struct plan *plan = &PLANS[s->does];
	const double now = _at / self.each - _now, first = done_of(plan->block[0], now), second = done_of(plan->block[1], now);
	const double end = fmax(plan->block[0].to, plan->block[1].to);
	/* A buffer has the block when it got there. */
	const int held = _now + (s->does == STEP_FOUND || first >= 1);
	if (held != _held) [self hold:held];

	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	_rings[0].opacity = 1;
	for (int i = 0; i < PARTS; i++) {
		const double part = done_of(plan->line[i], now);
		_lines[(NSUInteger)i].strokeEnd = part;
		_lines[(NSUInteger)i].opacity   = part > 0;
		_rings[(NSUInteger)i + 1].opacity = part >= 1;
		if (i + 1 < ROWS) _words[(NSUInteger)i + 1].hidden = part < 1;
	}
	_block.center = s->does == STEP_FOUND ? point_on(&_high, 1 - smooth(first))
	              : s->does == STEP_READ  ? second > 0 ? point_on(&_high, 1 - smooth(second)) : point_on(&_low, 1 - smooth(first))
	              : second > 0 ? point_on(&_low, smooth(second)) : point_on(&_high, smooth(first));
	_block.alpha = first > 0 ? fmin(fmax(1 - (now - end) / 0.06, 0), 1) : 0;	/* it got there, and is gone */
	[CATransaction commit];
}

/* ---- the clock ------------------------------------------------------- */

- (int)step    { return _record.steps ? _now + 1 : 0; }
- (int)steps   { return _record.steps; }
- (double)done { return _record.steps ? _at / (self.each * _record.steps) : 1; }

- (BOOL)drawn
{
	const struct plan *plan = &PLANS[_record.step[_now].does];
	return _at / self.each - _now >= fmax(plan->line[TO_BUFFER].to, plan->line[TO_DISK].to);
}

- (void)tick:(CADisplayLink *)link
{
	const CFTimeInterval now = link.timestamp;
	if (_last > 0) _at = MIN(_at + MIN(now - _last, 0.1), self.each * _record.steps);
	_last = now;
	const int step = MIN((int)(_at / self.each), _record.steps - 1);
	if (step != _now) {
		_now = step;
		[self begin];
	}
	[self draw];
	if (self.done >= 1) [self stop];
	if (self.drew) self.drew();
}

- (void)run
{
	if (_link || _stands || self.done >= 1) return;
	_last = 0;
	_link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
	_link.preferredFrameRateRange = CAFrameRateRangeMake(30, 60, 60);
	[_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}

- (void)play
{
	[self stop];
	_at  = 0;
	_now = 0;
	_stands = NO;
	if (!_record.steps) return;
	[self hold:0];
	[self begin];
	[self draw];
	[self run];
}

- (void)stop
{
	[_link invalidate];
	_link = nil;
}

- (void)setStands:(BOOL)stands
{
	_stands = stands;
	if (stands) [self stop];
	else [self run];
}

@end
