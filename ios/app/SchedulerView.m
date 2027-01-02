/*
 * ios/app/SchedulerView.m -- the run queues of kappara as a drawing in which its threads move
 *
 * All places are in the points of runq.h, a drawing of 364 by 544.  On a narrower phone the whole of it
 * gets smaller, and on an iPad bigger.
 */
#import <QuartzCore/QuartzCore.h>

#import "SchedulerView.h"
#import "Charts.h"

#include <math.h>
#include <stdlib.h>

static const CGFloat BALL = 34, GROOVE = 43;	/* the bar in the box of a core is so long when it is full */
static const CGFloat EDGE[3] = { 0x3a, 0x3a, 0x3e };	/* of a core */

static UIColor *grey(CGFloat red, CGFloat green, CGFloat blue)
{
	return [UIColor colorWithRed:red / 255 green:green / 255 blue:blue / 255 alpha:1];
}

/* From one colour to another: 0 to 1. */
static UIColor *between(const CGFloat a[3], const CGFloat b[3], CGFloat t)
{
	return grey(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t);
}

/* From a grey to a light: 0 to 1. */
static UIColor *toward(UIColor *light, const CGFloat from[3], CGFloat t)
{
	CGFloat to[3], alpha;
	[light getRed:&to[0] green:&to[1] blue:&to[2] alpha:&alpha];
	for (int i = 0; i < 3; i++) to[i] *= 255;
	return between(from, to, t);
}
/* To the yellow of an interrupt. */
static UIColor *yellow(const CGFloat from[3], CGFloat t) { return toward(fourth_colour(), from, t); }

/* The flash of an interrupt, so many points high, around this place. */
static UIImageView *flash_at(UIView *in, CGFloat x, CGFloat y, CGFloat high, UIColor *colour)
{
	UIImageView *v = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"bolt.fill"]];
	v.contentMode = UIViewContentModeScaleAspectFit;
	v.tintColor   = colour;
	v.frame       = CGRectMake(x - high / 2, y - high / 2, high, high);
	[in addSubview:v];
	return v;
}

static UILabel *text_at(UIView *in, CGRect at, CGFloat size, UIFontWeight weight, UIColor *colour, NSTextAlignment to)
{
	UILabel *l = [[UILabel alloc] initWithFrame:at];
	l.font = [UIFont monospacedDigitSystemFontOfSize:size weight:weight];
	l.textColor = colour;
	l.textAlignment = to;
	[in addSubview:l];
	return l;
}

/* CGPathRelease() it. */
static CGPathRef new_path(const struct runq_path *p)
{
	CGMutablePathRef path = CGPathCreateMutable();
	for (int i = 0; i < p->points; i++) {
		if (i) CGPathAddLineToPoint(path, NULL, p->x[i], p->y[i]);
		else   CGPathMoveToPoint(path, NULL, p->x[i], p->y[i]);
	}
	return path;
}

static CAShapeLayer *line_layer(UIColor *colour, CGFloat width)
{
	CAShapeLayer *l = [CAShapeLayer layer];
	l.fillColor   = NULL;
	l.strokeColor = colour.CGColor;
	l.lineWidth   = width;
	l.lineCap     = kCALineCapRound;
	l.lineJoin    = kCALineJoinRound;
	return l;
}

/* A thread, the trail that it leaves on the tracks, and the ring that it has when an interrupt woke it. */
@interface BallView : UIView {
@public
	UILabel      *_number;
	CAShapeLayer *_trail, *_ring;
	int           _tid;
	enum runq_kind _kind;
	float         _light, _woken, _x, _y;
	double        _start;			/* of the way that the trail has now */
	BOOL          _moves;
}
@end
@implementation BallView
@end

@implementation SchedulerView {
	UIView       *_scene;			/* 364 by 544 */
	CALayer      *_trails;
	UIView       *_lanes[RUNQ_LANES];
	UILabel      *_unit;			/* what the names of the lanes are */
	UILabel      *_priorities[RUNQ_LANES], *_more[RUNQ_LANES];
	CGFloat       _light[RUNQ_LANES];
	UIView       *_cores[RUNQ_CORES], *_bars[RUNQ_CORES], *_idle[RUNQ_CORES];
	UILabel      *_rings[RUNQ_CORES], *_idleNames[RUNQ_CORES], *_names[RUNQ_CORES];
	int           _runs[RUNQ_CORES];
	enum runq_kind _barKinds[RUNQ_CORES];
	/* Those that interrupt, with the numbers of kappara, and in each core the handler.  How much of its light is to
	 * be seen: at its box, at the core, and the handler itself.  And when another core called, at that one. */
	UIView       *_boxes[RUNQ_SOURCES], *_handlers[RUNQ_CORES];
	UILabel      *_kinds[RUNQ_SOURCES], *_came[RUNQ_SOURCES];
	UIImageView  *_flashes[RUNQ_SOURCES];
	int           _numbers[RUNQ_SOURCES];
	CAShapeLayer *_wires[RUNQ_CORES], *_callWires[RUNQ_CORES];
	int           _wiredTo[RUNQ_CORES], _calledTo[RUNQ_CORES];
	CGFloat       _shines[RUNQ_SOURCES], _lit[RUNQ_CORES], _handles[RUNQ_CORES], _calls[RUNQ_CORES];
	UILabel      *_unseen, *_notRunning;
	NSMutableArray<BallView *> *_balls;	/* the first is for the first ball of runq.c */

	struct runq  *_is;
	CADisplayLink *_link;
	CFTimeInterval _last;
	CGFloat        _pixels;			/* of a letter, for each point of the drawing; 0: as iOS has them */
	double        _worked;			/* ms, for so many pictures */
	int           _pictures;
	int           _at, _times[RUNQ_SOURCES], _mores[RUNQ_LANES], _without;	/* the step, and the numbers that stand there */
	id            _keeps;			/* it has the snapshot that is shown */
}

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	_is     = calloc(1, sizeof *_is);
	runq_clear(_is);
	_balls  = [NSMutableArray array];
	for (int i = 0; i < RUNQ_SOURCES; i++) _numbers[i] = -1;
	self.isAccessibilityElement = YES;
	/* As high as it is wide on a phone, but no bigger than it was drawn, or than screen_scale() makes it.  On
	 * a short display it gives way to what is under it (the 740 in Dashboard.m), until its letters would be
	 * too small. */
	const CGFloat drawn = RUNQ_HIGH * screen_scale();
	NSLayoutConstraint *high = [self.heightAnchor constraintEqualToAnchor:self.widthAnchor
	                                                           multiplier:RUNQ_HIGH / RUNQ_WIDE];
	high.priority = 730;
	[NSLayoutConstraint activateConstraints:@[
		high, [self.heightAnchor constraintLessThanOrEqualToConstant:drawn],
		[self.heightAnchor constraintGreaterThanOrEqualToConstant:drawn * 0.74],
	]];
	[self build];
	[self say];
	return self;
}

- (void)dealloc { free(_is); }

/* A text is a picture of its letters.  Where the drawing is made bigger, that picture needs more pixels, or the
 * letters are not sharp. */
static void sharpen(UIView *v, CGFloat pixels)
{
	if ([v isKindOfClass:UILabel.class]) v.contentScaleFactor = pixels;
	for (UIView *in in v.subviews) sharpen(in, pixels);
}

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGSize room = self.bounds.size;
	const CGFloat scale = MIN(room.width / RUNQ_WIDE, room.height / RUNQ_HIGH);
	_scene.transform = CGAffineTransformMakeScale(scale, scale);
	if (scale > 1) {
		_pixels = scale * self.traitCollection.displayScale;
		sharpen(self, _pixels);
	}
	_scene.center    = CGPointMake(room.width / 2, room.height / 2);
	/* In the middle of the lanes. */
	_notRunning.transform = _scene.transform;
	_notRunning.center    = [_scene convertPoint:CGPointMake(RUNQ_LANE_LEFT + 135, runq_lane_y(3) + 14.2)
	                                      toView:self];
}

/* ---- what does not move ---------------------------------------------- */

/* All lines of one kind: runq_rail() or runq_line(). */
- (void)lines:(int (*)(int, struct runq_path *))next colour:(UIColor *)colour width:(CGFloat)width
{
	struct runq_path p;
	CGMutablePathRef all = CGPathCreateMutable();
	for (int i = 0; next(i, &p); i++) {
		CGPathRef one = new_path(&p);
		CGPathAddPath(all, NULL, one);
		CGPathRelease(one);
	}
	CAShapeLayer *l = line_layer(colour, width);
	l.path = all;
	CGPathRelease(all);
	[_scene.layer addSublayer:l];
}

/* A box for each kind of interrupt: its number and its name, and under them a flash and how many came. */
- (void)buildRow
{
	text_at(_scene, CGRectMake(0, 5.5, 54, 18), 13, UIFontWeightSemibold, text_colour(),
	        NSTextAlignmentRight).text = @"IRQ";
	for (int i = 0; i < RUNQ_SOURCES; i++) {
		UIView *box = [[UIView alloc] initWithFrame:CGRectMake(runq_source_x(i) - 25, 0.5, 50, 28)];
		box.layer.cornerRadius = 8;
		[_scene addSubview:box];
		_boxes[i]   = box;
		_kinds[i]   = text_at(box, CGRectMake(1, 1.5, 48, 13), 10.5, UIFontWeightRegular, quiet_colour(),
		                      NSTextAlignmentCenter);
		_kinds[i].adjustsFontSizeToFitWidth = YES;
		_kinds[i].minimumScaleFactor = 0.7;
		_flashes[i] = flash_at(box, 25, 19.8, 9, fourth_colour());
		_came[i]    = text_at(box, CGRectMake(1, 13, 48, 13.5), 11, UIFontWeightSemibold, text_colour(),
		                      NSTextAlignmentCenter);
	}
}

- (void)build
{
	_scene = [[UIView alloc] initWithFrame:CGRectMake(0, 0, RUNQ_WIDE, RUNQ_HIGH)];
	[self addSubview:_scene];
	[self lines:runq_rail colour:grey(0x3c, 0x3c, 0x40) width:3];
	[self lines:runq_line colour:grey(0x4a, 0x45, 0x36) width:1.6];
	for (int i = 0; i < RUNQ_CORES; i++) {		/* the way of a call from this core, under the yellow ones */
		_callWires[i] = line_layer(fifth_colour(), 2.6);
		_callWires[i].opacity = 0;
		[_scene.layer addSublayer:_callWires[i]];
	}
	for (int i = 0; i < RUNQ_CORES; i++) {		/* the way of an interrupt to this core */
		_wires[i] = line_layer(fourth_colour(), 2.6);
		_wires[i].opacity = 0;
		_wiredTo[i] = _calledTo[i] = -1;
		[_scene.layer addSublayer:_wires[i]];
	}
	[self buildRow];

	/* Which way it goes: up on the left, over the cores to the right, down there, in from the left. */
	static const struct { CGFloat x, y, turn; } arrow[] = {
		{ 44, RUNQ_ROW + 163, 0 }, { 350, RUNQ_ROW + 163, M_PI }, { 203, RUNQ_ROW + 18, M_PI_2 },
		{ 68, RUNQ_ROW + 138, M_PI_2 },
	};
	UIBezierPath *arrows = [UIBezierPath bezierPath];
	for (size_t i = 0; i < sizeof arrow / sizeof arrow[0]; i++) {
		UIBezierPath *one = [UIBezierPath bezierPath];
		[one moveToPoint:CGPointMake(-4.5, 4)];
		[one addLineToPoint:CGPointMake(0, -4)];
		[one addLineToPoint:CGPointMake(4.5, 4)];
		[one applyTransform:CGAffineTransformRotate(CGAffineTransformMakeTranslation(arrow[i].x, arrow[i].y),
		                                            arrow[i].turn)];
		[arrows appendPath:one];
	}
	CAShapeLayer *heads = line_layer(grey(0x8a, 0x8a, 0x8e), 2.4);
	heads.path = arrows.CGPath;
	[_scene.layer addSublayer:heads];

	_trails = [CALayer layer];
	[_scene.layer addSublayer:_trails];

	const CGFloat left = RUNQ_LANE_LEFT, right = left + 270;
	UILabel *ready = text_at(_scene, CGRectMake(left, RUNQ_ROW + 154, 60, 18), 14, UIFontWeightSemibold,
	                         text_colour(), NSTextAlignmentLeft);
	ready.text = @"Ready";
	/* With Bold Text, a setting of the iPhone, all words are wider. */
	const CGFloat behind = left + ceil(ready.intrinsicContentSize.width) + 4;
	_unit = text_at(_scene, CGRectMake(behind, RUNQ_ROW + 154.5, right - behind, 18), 13, UIFontWeightRegular,
	                quiet_colour(), NSTextAlignmentLeft);
	for (int i = 0; i < RUNQ_LANES; i++) {
		const CGFloat y = runq_lane_y(i);
		UIView *lane = [[UIView alloc] initWithFrame:CGRectMake(left, y - RUNQ_LANE_HIGH / 2, 270, RUNQ_LANE_HIGH)];
		lane.layer.cornerRadius = RUNQ_LANE_HIGH / 2;
		lane.layer.borderWidth  = 1;
		[_scene addSubview:lane];
		_lanes[i] = lane;
		_priorities[i] = text_at(_scene, CGRectMake(-14, y - 9, 48, 18), 13, UIFontWeightSemibold,
		                         text_colour(), NSTextAlignmentRight);
		_priorities[i].adjustsFontSizeToFitWidth = YES;		/* "kernel" is never cut */
		_priorities[i].minimumScaleFactor = 0.7;
		_more[i] = text_at(_scene, CGRectMake(282, y - 9, 40, 18), 12, UIFontWeightRegular, quiet_colour(),
		                   NSTextAlignmentRight);
		_light[i] = -1;
	}

	const CGFloat middle = RUNQ_ASLEEP_Y;
	CAShapeLayer *dashes = line_layer(grey(0x3f, 0x3f, 0x43), 1);
	dashes.path = [UIBezierPath bezierPathWithRoundedRect:
		CGRectMake(left + 0.5, middle - RUNQ_ASLEEP_HIGH / 2 + 0.5, 269, RUNQ_ASLEEP_HIGH - 1) cornerRadius:14].CGPath;
	dashes.lineCap = kCALineCapButt;
	dashes.lineDashPattern = @[@3, @3];
	[_scene.layer addSublayer:dashes];
	text_at(_scene, CGRectMake(0, middle - 9, 54, 18), 13, UIFontWeightSemibold, text_colour(),
	        NSTextAlignmentRight).text = @"Sleep";
	/* On the last seat, when there are more threads than seats. */
	_unseen = text_at(_scene, CGRectMake(297, middle + RUNQ_LANE_HIGH - 9, 40, 18), 12, UIFontWeightRegular,
	                  quiet_colour(), NSTextAlignmentCenter);

	for (int i = 0; i < RUNQ_CORES; i++) {
		UIView *core = [[UIView alloc] initWithFrame:CGRectMake(runq_core_x(i) - 32, RUNQ_CORE_TOP, 64, 84)];
		core.backgroundColor    = grey(0x24, 0x24, 0x27);
		core.layer.cornerRadius = 14;
		core.layer.borderWidth  = 1.5;
		core.layer.borderColor  = yellow(EDGE, 0).CGColor;
		[_scene addSubview:core];
		_cores[i] = core;
		text_at(core, CGRectMake(0, 6.5, 64, 14), 11, UIFontWeightRegular, quiet_colour(),
		        NSTextAlignmentCenter).text = [NSString stringWithFormat:@"Core %d", i];
		/* The idle thread, where another thread has its ball and its name. */
		_idle[i] = [[UIView alloc] initWithFrame:core.bounds];
		[core addSubview:_idle[i]];
		_rings[i] = text_at(_idle[i], CGRectMake(32 - BALL / 2, 38 - BALL / 2, BALL, BALL), 15, UIFontWeightSemibold,
		                    quiet_colour(), NSTextAlignmentCenter);
		_rings[i].layer.cornerRadius = BALL / 2;
		_rings[i].layer.borderWidth  = 2;
		_rings[i].layer.borderColor  = grey(0x68, 0x68, 0x6d).CGColor;
		const CGRect name = CGRectMake(4.5, 59, 55, 14);
		_idleNames[i] = text_at(_idle[i], name, 10.5, UIFontWeightRegular, quiet_colour(), NSTextAlignmentCenter);
		_idleNames[i].text = @"idle";
		_names[i] = text_at(core, name, 10.5, UIFontWeightRegular, text_colour(), NSTextAlignmentCenter);
		UIView *groove = [[UIView alloc] initWithFrame:CGRectMake(10.5, 71.5, GROOVE, 4)];
		groove.backgroundColor    = grey(0x3a, 0x3a, 0x3e);
		groove.layer.cornerRadius = 2;
		groove.clipsToBounds      = YES;
		[core addSubview:groove];
		_bars[i] = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 0, 4)];
		_bars[i].layer.cornerRadius = 2;
		[groove addSubview:_bars[i]];
		/* The handler of an interrupt, before all balls. */
		_handlers[i] = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 33, 33)];
		_handlers[i].layer.cornerRadius = 16.5;
		_handlers[i].layer.zPosition    = 6;
		_handlers[i].backgroundColor    = fourth_colour();
		_handlers[i].alpha              = 0;
		flash_at(_handlers[i], 16.5, 16.5, 22, grey(0x24, 0x24, 0x27));
		[_scene addSubview:_handlers[i]];
	}
	/* Not in the scene, which gets dim then. */
	_notRunning = text_at(self, CGRectMake(0, 0, 270, 30), 23, UIFontWeightSemibold, text_colour(),
	                      NSTextAlignmentCenter);
	_notRunning.text   = @"Not running";
	_notRunning.hidden = YES;
	_eevdf = -1;
	self.eevdf = 0;
	_speed = 1;
	_without = -1;
	for (int i = 0; i < RUNQ_LANES; i++) _mores[i] = -1;
	for (int i = 0; i < RUNQ_SOURCES; i++) _times[i] = -2;
	[self count];
	[self draw];
}

- (void)say
{
	self.accessibilityLabel = _off ? _notRunning.text : @"The cores, and the threads in the run queues";
}

- (void)setOff:(BOOL)off
{
	if (off == _off) return;
	_off = off;
	_scene.alpha       = off ? 0.4 : 1;
	_notRunning.hidden = !off;
	[self say];
	[self clear];
}

- (void)setEevdf:(int)eevdf
{
	if (eevdf == _eevdf) return;
	_eevdf = eevdf;
	_unit.text = eevdf ? @"ms to its deadline" : @"priority";
	for (int i = 0; i < RUNQ_LANES; i++) _priorities[i].text = @(runq_lane_name(eevdf, i));
}

/* ---- what moves ------------------------------------------------------ */

/* As on the screen CPU. */
static UIColor *colour_of(enum runq_kind kind)
{
	return kind == RUNQ_KERNEL ? second_colour() : kind == RUNQ_CALL ? third_colour() : accent_colour();
}

/* Around a ball, with a soft shine. */
static CAShapeLayer *new_ring(void)
{
	UIBezierPath *circle = [UIBezierPath bezierPathWithOvalInRect:CGRectMake(-2, -2, BALL + 4, BALL + 4)];
	CAShapeLayer *ring = line_layer(fourth_colour(), 3), *shine = line_layer(fourth_colour(), 9);
	ring.path     = circle.CGPath;
	shine.path    = circle.CGPath;
	shine.opacity = 0.28;
	ring.opacity  = 0;
	[ring addSublayer:shine];
	return ring;
}

- (BallView *)ballAt:(NSUInteger)i
{
	while (_balls.count <= i) {
		BallView *b = [[BallView alloc] initWithFrame:CGRectMake(0, 0, BALL, BALL)];
		b.layer.cornerRadius  = BALL / 2;
		b.layer.shadowColor   = UIColor.blackColor.CGColor;
		b.layer.shadowOpacity = 0.5;
		b.layer.shadowRadius  = 2;
		b.layer.shadowOffset  = CGSizeMake(0, 1);
		b.layer.shadowPath    = [UIBezierPath bezierPathWithOvalInRect:b.bounds].CGPath;
		b->_number = text_at(b, CGRectMake(3, 7, BALL - 6, 20), 15, UIFontWeightBold, UIColor.whiteColor,
		                     NSTextAlignmentCenter);
		b->_number.adjustsFontSizeToFitWidth = YES;
		b->_number.minimumScaleFactor = 0.5;
		b->_trail = line_layer(UIColor.whiteColor, 4);
		b->_ring  = new_ring();
		[b.layer addSublayer:b->_ring];
		b.hidden  = YES;
		[_trails addSublayer:b->_trail];
		[_scene addSubview:b];
		[_balls addObject:b];
		if (_pixels > 0) sharpen(b, _pixels);
	}
	return _balls[i];
}

/* One that sleeps is dim: its colour goes out on the dark ground, and its number with it. */
static UIColor *dimmed(UIColor *colour, CGFloat light)
{
	CGFloat red, green, blue, alpha;
	const CGFloat share = 0.36 + 0.64 * light;
	[colour getRed:&red green:&green blue:&blue alpha:&alpha];
	return grey(255 * red * share + 0x1b * (1 - share), 255 * green * share + 0x1b * (1 - share),
	            255 * blue * share + 0x1d * (1 - share));
}

- (void)drawBall:(NSUInteger)i
{
	const struct runq_ball *is = &_is->ball[i];
	if (!is->tid) {
		if (i >= _balls.count || !_balls[i]->_tid) return;
		BallView *gone = _balls[i];
		gone->_tid = 0;
		gone.hidden = YES;
		gone->_trail.opacity = 0;
		return;
	}
	BallView *b = [self ballAt:i];
	const BOOL other = b->_tid != is->tid, changes = other || b->_kind != is->kind || b->_light != is->light;
	if (!changes && !b->_moves && !is->moves && b->_x == is->x && b->_y == is->y && b->_woken == is->ring)
		return;						/* it rests */
	b->_moves = is->moves;
	b->_woken = is->ring;
	b->_ring.opacity = is->ring;
	if (changes) {
		static const CGFloat dim[3] = { 196, 196, 198 }, white[3] = { 255, 255, 255 };
		UIColor *colour = colour_of(is->kind);
		b->_kind  = is->kind;
		b->_light = is->light;
		b.backgroundColor     = dimmed(colour, is->light);
		b->_number.textColor  = between(dim, white, is->light);
		b->_trail.strokeColor = colour.CGColor;
	}
	if (other) {
		b->_tid   = is->tid;
		b->_start = -1;
		b->_number.text = [NSString stringWithFormat:@"%d", is->tid];
		b.hidden = NO;
	}
	if (is->moves && b->_start != is->start) {
		CGPathRef way = new_path(&is->way);
		b->_start = is->start;
		b->_trail.path = way;
		CGPathRelease(way);
	}
	b->_x = is->x;
	b->_y = is->y;
	b.center    = CGPointMake(is->x, is->y);
	b.transform = CGAffineTransformMakeScale(is->size, is->size);
	b.alpha     = is->shown;
	b.layer.shadowOpacity = is->moves || is->place.kind != RUNQ_ASLEEP ? 0.5 : 0;
	b.layer.zPosition = is->moves ? 5 : is->ring > 0 ? 4 : 2;
	b->_trail.strokeEnd = is->done;
	b->_trail.opacity   = is->trail;
}

/* The box of one that interrupts: dim when nothing came from it, and bright while its interrupt is seen. */
- (void)drawBox:(int)i
{
	static const CGFloat dark[3] = { 0x1f, 0x1f, 0x22 }, lit[3] = { 0x2b, 0x2b, 0x2f };
	static const CGFloat dim[3] = { 0x2d, 0x2d, 0x30 }, edge[3] = { 0x48, 0x48, 0x4c };
	static const CGFloat faint[3] = { 0x77, 0x77, 0x7b }, quiet[3] = { 0x9c, 0x9c, 0x9c }, bright[3] = { 0xef, 0xef, 0xef };
	const BOOL came = _is->source[i].came > 0;
	const CGFloat now = _shines[i];
	_boxes[i].backgroundColor   = between(came ? lit : dark, lit, 0);
	_boxes[i].layer.borderColor = yellow(came ? edge : dim, now).CGColor;
	_boxes[i].layer.borderWidth = 1 + 0.8 * now;
	_kinds[i].textColor = between(came ? quiet : faint, bright, now);
	_came[i].textColor  = between(came ? bright : faint, bright, now);
}

static void lead(CAShapeLayer *wire, int box, int core)
{
	struct runq_path p;
	runq_wire(box, core, &p);
	CGPathRef way = new_path(&p);
	wire.path = way;
	CGPathRelease(way);
}

/* An interrupt comes to this core: its way from the box, and the handler where the thread was, or, when the
 * thread is still there, beside it.  The handler goes before the core gets another thread, and the light stays
 * until that is there.  Or this core calls another one: then it has the other light. */
- (void)drawHandler:(int)i
{
	const CGFloat lit = _is->core[i].lit, much = _is->core[i].handles, calls = _is->core[i].calls;
	const int from = _is->core[i].source, box = _is->core[i].box;
	if (lit == _lit[i] && much == _handles[i] && calls == _calls[i]) return;
	if ((much > 0.5) != (_handles[i] > 0.5)) {	/* whose name stands in it */
		_runs[i] = -1;
		_idleNames[i].hidden = much > 0.5;
		_names[i].font = [UIFont monospacedDigitSystemFontOfSize:10.5 weight:much > 0.5 ? UIFontWeightSemibold
		                                                                                : UIFontWeightRegular];
	}
	/* It stays where it came, also when the thread goes. */
	if (_handles[i] <= 0)
		_handlers[i].center = CGPointMake(runq_core_x(i) + (_is->core[i].tid ? 8 : 0), RUNQ_CORE_TOP + 38);
	_lit[i]     = lit;
	_handles[i] = much;
	_calls[i]   = calls;
	if (_wiredTo[i] != from) lead(_wires[i], from, i);
	if (_calledTo[i] != box) lead(_callWires[i], box, i);
	_wiredTo[i]  = from;
	_calledTo[i] = box;
	_wires[i].opacity     = lit;
	_callWires[i].opacity = calls;
	_cores[i].layer.borderColor = (calls > 0 ? toward(fifth_colour(), EDGE, calls) : yellow(EDGE, lit)).CGColor;
	_cores[i].layer.borderWidth = 1.5 + 0.5 * MAX(lit, calls);
	_handlers[i].alpha     = much;
	_handlers[i].transform = CGAffineTransformMakeScale(0.4 + 0.6 * much, 0.4 + 0.6 * much);
}

- (void)draw
{
	/* A layer that is not a view's own moves by itself to every new value, which is too late here. */
	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	for (NSUInteger i = 0; i < RUNQ_BALLS; i++) [self drawBall:i];
	CGFloat shines[RUNQ_SOURCES] = { 0 };
	for (int i = 0; i < RUNQ_CORES; i++) {
		const int tid = _is->core[i].tid, from = _is->core[i].source;
		const CGFloat much = _is->core[i].handles;
		const enum runq_kind kind = _is->core[i].kind;
		shines[from] = MAX(shines[from], _is->core[i].lit);
		[self drawHandler:i];
		if (tid != _runs[i]) {
			_runs[i] = tid;
			_names[i].text = much > 0.5 ? @(_is->source[from].name) : tid ? _called[@(tid)] : nil;
		}
		if (kind != _barKinds[i] || !_bars[i].backgroundColor) {
			_barKinds[i] = kind;
			_bars[i].backgroundColor = colour_of(kind);
		}
		_bars[i].frame = CGRectMake(0, 0, GROOVE * _is->core[i].used, 4);
		_idle[i].alpha = _is->core[i].idle * (1 - 0.7 * much);
	}
	for (int i = 0; i < RUNQ_SOURCES; i++) {
		if (shines[i] == _shines[i]) continue;
		_shines[i] = shines[i];
		[self drawBox:i];
	}
	for (int i = 0; i < RUNQ_LANES; i++) {
		static const CGFloat dark[3] = { 0x1f, 0x1f, 0x22 }, lit[3] = { 0x2b, 0x2b, 0x2f };
		static const CGFloat dim[3] = { 0x2d, 0x2d, 0x30 }, edge[3] = { 0x48, 0x48, 0x4c };
		static const CGFloat quiet[3] = { 0x77, 0x77, 0x7b }, bright[3] = { 0xef, 0xef, 0xef };
		const CGFloat light = _is->lane[i].light;
		if (light == _light[i]) continue;
		_light[i] = light;
		_lanes[i].backgroundColor   = between(dark, lit, light);
		_lanes[i].layer.borderColor = between(dim, edge, light).CGColor;
		_priorities[i].textColor    = between(quiet, bright, light);
	}
	[CATransaction commit];
}

/* The flash and the number stand in the middle of the box together. */
- (void)countBox:(int)i
{
	const int came = _times[i] = _is->source[i].came;
	NSString *name = @(_is->source[i].name);
	_kinds[i].text = _numbers[i] < 0 ? name : [NSString stringWithFormat:@"%d %@", _numbers[i], name];
	_came[i].text  = came < 0 ? @"–" : [NSString stringWithFormat:@"%d", came];
	_came[i].center    = CGPointMake(came > 0 ? 28.4 : 25, _came[i].center.y);
	_flashes[i].center = CGPointMake(23.8 - MIN(_came[i].intrinsicContentSize.width, 40) / 2, 19.8);
	_flashes[i].hidden = came <= 0;
	[self drawBox:i];
}

/* What changes only with another step, or another look: the numbers.  There can be 60 steps in a second. */
- (void)count
{
	_at = runq_at(_is);
	for (int i = 0; i < RUNQ_LANES; i++) {
		const int more = _is->lane[i].more;
		if (more == _mores[i]) continue;
		_mores[i] = more;
		_more[i].text = more ? [NSString stringWithFormat:@"+%d", more] : nil;
	}
	if (_is->unseen != _without) {
		_without = _is->unseen;
		_unseen.text = _without ? [NSString stringWithFormat:@"+%d", _without] : nil;
	}
	for (int i = 0; i < RUNQ_SOURCES; i++) if (_is->source[i].came != _times[i]) [self countBox:i];
}

/* ---- the clock --------------------------------------------------------- */

- (void)tick:(CADisplayLink *)link
{
	const CFTimeInterval now = link.timestamp, began = CACurrentMediaTime();
	const double ms = _last > 0 ? (now - _last) * 1000 : 0;
	runq_go(_is, ms);
	const BOOL another = runq_at(_is) != _at;
	_last = now;
	if (another) [self count];
	[self draw];
	_worked += (CACurrentMediaTime() - began) * 1000;
	_pictures++;
	if (another && self.moved) self.moved();
	if (self.drew) self.drew();
	if (runq_rests(_is)) [self stop];	/* until the next look the phone has nothing to do here */
}

- (void)run
{
	if (_link || _stands || runq_rests(_is)) return;
	_last = 0;
	_link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
	_link.preferredFrameRateRange = CAFrameRateRangeMake(30, 60, 60);
	[_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}

/* It holds on to this view, so it must not be left behind. */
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

- (const struct runq *)shown { return _is; }
- (double)cost { return _pictures ? _worked / _pictures : 0; }

- (void)now:(const struct runq_record *)r threads:(const struct runq_thread *)all count:(int)n
{
	runq_now(_is, r, all, n);
	_keeps = nil;
	self.eevdf = r->eevdf;
	[self count];
	[self draw];
	[self run];
}

- (void)play:(const struct runq_second *)r of:(id)of from:(int)from to:(int)to
{
	runq_play(_is, r, from, to);
	_is->speed = _speed;
	_keeps     = of;
	self.eevdf = r->eevdf;
	_worked    = 0;
	_pictures  = 0;
	[self count];
	[self draw];
	[self run];
}

- (void)part:(int)from to:(int)to
{
	runq_part(_is, from, to);
	[self count];
	[self draw];
}

- (void)goTo:(int)step
{
	runq_goto(_is, step);
	[self count];
	[self draw];
}

- (void)setSpeed:(double)speed { _speed = _is->speed = speed; }

- (void)setCalled:(NSDictionary<NSNumber *, NSString *> *)called
{
	_called = [called copy];
	for (int i = 0; i < RUNQ_CORES; i++) _runs[i] = -1;	/* another name for the same number */
}

- (void)idle:(int)tid on:(int)core { _rings[core].text = [NSString stringWithFormat:@"%d", tid]; }

- (void)interrupts:(double)times number:(int)irq from:(const char *)name in:(int)box
{
	if (box >= RUNQ_SOURCES) return;
	_numbers[box] = irq;
	runq_came(_is, box, name, times);
	[self countBox:box];
}

- (void)clear
{
	[self stop];
	runq_clear(_is);
	_keeps = nil;
	self.called = nil;
	[self count];
	[self draw];
}

@end
