/*
 * ios/app/SchedulerView.m -- the run queues of kappara as a drawing in which its threads move
 *
 * All places are in the points of runq.h, a drawing of 364 by 500.  On a narrower phone the whole of it
 * gets smaller.
 */
#import <QuartzCore/QuartzCore.h>

#import "SchedulerView.h"
#import "Charts.h"

#include <math.h>
#include <stdlib.h>

static const CGFloat BALL = 34, GROOVE = 43;	/* the bar in the box of a core is so long when it is full */

static UIColor *grey(CGFloat red, CGFloat green, CGFloat blue)
{
	return [UIColor colorWithRed:red / 255 green:green / 255 blue:blue / 255 alpha:1];
}

/* From one colour to another: 0 to 1. */
static UIColor *between(const CGFloat a[3], const CGFloat b[3], CGFloat t)
{
	return grey(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t);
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

/* A thread, and the trail that it leaves on the tracks. */
@interface BallView : UIView {
@public
	UILabel      *_number;
	CAShapeLayer *_trail;
	int           _tid;
	enum runq_kind _kind;
	double        _start;			/* of the way that the trail has now */
	BOOL          _moves;
}
@end
@implementation BallView
@end

@implementation SchedulerView {
	UIView       *_scene;			/* 364 by 500 */
	CALayer      *_trails;
	UIView       *_lanes[RUNQ_LANES];
	UILabel      *_priorities[RUNQ_LANES], *_more[RUNQ_LANES];
	CGFloat       _light[RUNQ_LANES];
	UIView       *_bars[RUNQ_CORES], *_idle[RUNQ_CORES];
	UILabel      *_rings[RUNQ_CORES], *_names[RUNQ_CORES];
	int           _runs[RUNQ_CORES];
	enum runq_kind _barKinds[RUNQ_CORES];
	UILabel      *_asleep;
	NSMutableArray<BallView *> *_balls;	/* the first is for the first ball of the replay */

	struct runq  *_replay;
	struct runq_record _next;
	CADisplayLink *_link;
	CFTimeInterval _last;
	double        _rests;			/* so many seconds nothing has moved */
	int           _moment;
	NSMutableDictionary<NSNumber *, NSString *> *_called;
}

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	_replay = calloc(1, sizeof *_replay);
	_balls  = [NSMutableArray array];
	_called = [NSMutableDictionary dictionary];
	self.isAccessibilityElement = YES;
	self.accessibilityLabel = @"The cores, and the threads in the run queues";
	/* As high as it is wide on a phone, but no bigger than it was drawn. */
	NSLayoutConstraint *high = [self.heightAnchor constraintEqualToAnchor:self.widthAnchor
	                                                           multiplier:RUNQ_HIGH / RUNQ_WIDE];
	high.priority = UILayoutPriorityRequired - 1;
	[NSLayoutConstraint activateConstraints:@[
		high, [self.heightAnchor constraintLessThanOrEqualToConstant:RUNQ_HIGH],
	]];
	[self build];
	return self;
}

- (void)dealloc { free(_replay); }

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGSize room = self.bounds.size;
	const CGFloat scale = MIN(room.width / RUNQ_WIDE, room.height / RUNQ_HIGH);
	_scene.transform = CGAffineTransformMakeScale(scale, scale);
	_scene.center    = CGPointMake(room.width / 2, room.height / 2);
}

/* ---- what does not move ---------------------------------------------- */

- (void)build
{
	_scene = [[UIView alloc] initWithFrame:CGRectMake(0, 0, RUNQ_WIDE, RUNQ_HIGH)];
	[self addSubview:_scene];

	struct runq_path p;
	CGMutablePathRef rails = CGPathCreateMutable();
	for (int i = 0; runq_rail(i, &p); i++) {
		CGPathRef one = new_path(&p);
		CGPathAddPath(rails, NULL, one);
		CGPathRelease(one);
	}
	CAShapeLayer *tracks = line_layer(grey(0x3c, 0x3c, 0x40), 3);
	tracks.path = rails;
	CGPathRelease(rails);
	[_scene.layer addSublayer:tracks];

	/* Which way it goes: up on the left, over the cores to the right, down there, in from the left. */
	static const struct { CGFloat x, y, turn; } arrow[] = {
		{ 44, 163, 0 }, { 350, 163, M_PI }, { 203, 18, M_PI_2 }, { 68, 138, M_PI_2 },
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

	text_at(_scene, CGRectMake(RUNQ_LANE_LEFT, 155, 270, 18), 14, UIFontWeightSemibold, text_colour(),
	        NSTextAlignmentLeft).text = @"Run queues, by priority";
	for (int i = 0; i < RUNQ_LANES; i++) {
		const CGFloat y = runq_lane_y(i);
		UIView *lane = [[UIView alloc] initWithFrame:CGRectMake(RUNQ_LANE_LEFT, y - 16, 270, 32)];
		lane.layer.cornerRadius = 16;
		lane.layer.borderWidth  = 1;
		[_scene addSubview:lane];
		_lanes[i] = lane;
		_priorities[i] = text_at(_scene, CGRectMake(0, y - 9, 26, 18), 13, UIFontWeightSemibold,
		                         text_colour(), NSTextAlignmentRight);
		_priorities[i].text = [NSString stringWithFormat:@"%d", runq_lane_priority(i)];
		_more[i] = text_at(lane, CGRectMake(226, 7, 34, 18), 12, UIFontWeightRegular, quiet_colour(),
		                   NSTextAlignmentRight);
		_light[i] = -1;
	}

	CAShapeLayer *dashes = line_layer(grey(0x3f, 0x3f, 0x43), 1);
	dashes.path = [UIBezierPath bezierPathWithRoundedRect:
		CGRectMake(RUNQ_LANE_LEFT + 0.5, RUNQ_ASLEEP_Y - 15.5, 269, 31) cornerRadius:10].CGPath;
	dashes.lineCap = kCALineCapButt;
	dashes.lineDashPattern = @[@3, @3];
	[_scene.layer addSublayer:dashes];
	_asleep = text_at(_scene, CGRectMake(RUNQ_LANE_LEFT, RUNQ_ASLEEP_Y - 16, 270, 32), 13,
	                  UIFontWeightRegular, quiet_colour(), NSTextAlignmentCenter);

	for (int i = 0; i < RUNQ_CORES; i++) {
		UIView *core = [[UIView alloc] initWithFrame:CGRectMake(runq_core_x(i) - 32, RUNQ_CORE_TOP, 64, 84)];
		core.backgroundColor    = grey(0x24, 0x24, 0x27);
		core.layer.cornerRadius = 14;
		core.layer.borderWidth  = 1.5;
		core.layer.borderColor  = grey(0x3a, 0x3a, 0x3e).CGColor;
		[_scene addSubview:core];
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
		text_at(_idle[i], name, 10.5, UIFontWeightRegular, quiet_colour(), NSTextAlignmentCenter).text = @"idle";
		_names[i] = text_at(core, name, 10.5, UIFontWeightRegular, text_colour(), NSTextAlignmentCenter);
		UIView *groove = [[UIView alloc] initWithFrame:CGRectMake(10.5, 71.5, GROOVE, 4)];
		groove.backgroundColor    = grey(0x3a, 0x3a, 0x3e);
		groove.layer.cornerRadius = 2;
		groove.clipsToBounds      = YES;
		[core addSubview:groove];
		_bars[i] = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 0, 4)];
		_bars[i].layer.cornerRadius = 2;
		[groove addSubview:_bars[i]];
	}
	[self draw];
}

/* ---- what moves ------------------------------------------------------ */

/* As on the screen CPU. */
static UIColor *colour_of(enum runq_kind kind)
{
	return kind == RUNQ_KERNEL ? second_colour() : kind == RUNQ_CALL ? third_colour() : accent_colour();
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
		b.hidden  = YES;
		[_trails addSublayer:b->_trail];
		[_scene addSubview:b];
		[_balls addObject:b];
	}
	return _balls[i];
}

- (void)drawBall:(NSUInteger)i
{
	const struct runq_ball *is = &_replay->ball[i];
	if (!is->tid) {
		if (i >= _balls.count || !_balls[i]->_tid) return;
		BallView *gone = _balls[i];
		gone->_tid = 0;
		gone.hidden = YES;
		gone->_trail.opacity = 0;
		return;
	}
	BallView *b = [self ballAt:i];
	const BOOL other = b->_tid != is->tid, changes = other || b->_kind != is->kind;
	if (!changes && !b->_moves && !is->moves) return;	/* it rests where it was drawn */
	b->_moves = is->moves;
	if (changes) {
		UIColor *colour = colour_of(is->kind);
		b->_kind = is->kind;
		b.backgroundColor = colour;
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
	b.center    = CGPointMake(is->x, is->y);
	b.transform = CGAffineTransformMakeScale(is->size, is->size);
	b.alpha     = is->shown;
	b.layer.zPosition = is->moves ? 5 : 2;
	b->_trail.strokeEnd = is->done;
	b->_trail.opacity   = is->trail;
}

- (void)draw
{
	/* A layer that is not a view's own moves by itself to every new value, which is too late here. */
	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	for (NSUInteger i = 0; i < RUNQ_BALLS; i++) [self drawBall:i];
	for (int i = 0; i < RUNQ_CORES; i++) {
		const int tid = _replay->core[i].tid;
		const enum runq_kind kind = _replay->core[i].kind;
		if (tid != _runs[i]) {
			_runs[i] = tid;
			_names[i].text = tid ? _called[@(tid)] : nil;
		}
		if (kind != _barKinds[i] || !_bars[i].backgroundColor) {
			_barKinds[i] = kind;
			_bars[i].backgroundColor = colour_of(kind);
		}
		_bars[i].frame = CGRectMake(0, 0, GROOVE * _replay->core[i].used, 4);
		_idle[i].alpha = _replay->core[i].idle;
	}
	for (int i = 0; i < RUNQ_LANES; i++) {
		static const CGFloat dark[3] = { 0x1f, 0x1f, 0x22 }, lit[3] = { 0x2b, 0x2b, 0x2f };
		static const CGFloat dim[3] = { 0x2d, 0x2d, 0x30 }, edge[3] = { 0x48, 0x48, 0x4c };
		static const CGFloat quiet[3] = { 0x77, 0x77, 0x7b }, bright[3] = { 0xef, 0xef, 0xef };
		const CGFloat light = _replay->lane[i].light;
		if (light == _light[i]) continue;
		_light[i] = light;
		_lanes[i].backgroundColor   = between(dark, lit, light);
		_lanes[i].layer.borderColor = between(dim, edge, light).CGColor;
		_priorities[i].textColor    = between(quiet, bright, light);
	}
	[CATransaction commit];
}

/* Another moment: the numbers that change with it. */
- (void)momentBegins
{
	_moment = _replay->moment;
	for (int i = 0; i < RUNQ_LANES; i++) {
		const int more = _replay->lane[i].more;
		_more[i].text = more ? [NSString stringWithFormat:@"+%d", more] : nil;
	}
	const int asleep = _replay->asleep;
	_asleep.text = [NSString stringWithFormat:asleep == 1 ? @"%d thread asleep" : @"%d threads asleep", asleep];
	if (self.moved) self.moved();
}

/* ---- the clock --------------------------------------------------------- */

- (void)tick:(CADisplayLink *)link
{
	const CFTimeInterval now = link.timestamp;
	const double ms = _last > 0 ? (now - _last) * 1000 : 0;
	_last = now;
	if (self.left <= 0 && _hasNext) {
		_hasNext = NO;
		runq_start(_replay, &_next);
		_moment = 0;
	}
	runq_go(_replay, ms);
	if (_replay->moment != _moment) [self momentBegins];
	[self draw];
	/* When it is over and the last light is out, the phone has nothing to do here. */
	_rests = self.left > 0 ? 0 : _rests + ms / 1000;
	if (_rests > 1) [self stop];
}

- (void)run
{
	if (_link || _stands) return;
	_last  = 0;
	_rests = 0;
	_link  = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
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

- (double)left { return runq_left(_replay); }
- (const struct runq *)replay { return _replay; }

- (void)play:(const struct runq_record *)r
{
	_next    = *r;
	_hasNext = YES;
	[self run];
}

- (void)threads:(const struct status *)s
{
	int core = 0;			/* each has an idle thread, made one after the other */
	for (int i = 0; i < s->threads && i < STATUS_THREADS; i++) {
		const struct status_thread *t = &s->thread[i];
		_called[@(t->tid)] = @(t->name);
		if (t->idle && core < RUNQ_CORES) _rings[core++].text = [NSString stringWithFormat:@"%d", t->tid];
	}
}

- (void)clear
{
	[self stop];
	runq_clear(_replay);
	[_called removeAllObjects];
	_hasNext = NO;
	_moment  = 0;
	_asleep.text = nil;
	for (int i = 0; i < RUNQ_LANES; i++) _more[i].text = nil;
	[self draw];
}

@end
