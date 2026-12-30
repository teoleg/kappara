/*
 * ios/app/SchedulerView.m -- the run queues of kappara as a drawing in which its threads move
 *
 * All places are in the points of runq.h, a drawing of 364 by 506.  On a narrower phone the whole of it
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
	float         _light, _x, _y;
	double        _start;			/* of the way that the trail has now */
	BOOL          _moves;
}
@end
@implementation BallView
@end

@implementation SchedulerView {
	UIView       *_scene;			/* 364 by 506 */
	CALayer      *_trails;
	UIView       *_lanes[RUNQ_LANES];
	UILabel      *_unit;			/* what the names of the lanes are */
	UILabel      *_priorities[RUNQ_LANES], *_more[RUNQ_LANES];
	CGFloat       _light[RUNQ_LANES];
	UIView       *_bars[RUNQ_CORES], *_idle[RUNQ_CORES];
	UILabel      *_rings[RUNQ_CORES], *_names[RUNQ_CORES];
	int           _runs[RUNQ_CORES];
	enum runq_kind _barKinds[RUNQ_CORES];
	UILabel      *_unseen, *_notRunning;
	NSMutableArray<BallView *> *_balls;	/* the first is for the first ball of runq.c */

	struct runq  *_is;
	CADisplayLink *_link;
	CFTimeInterval _last;
	double        _worked;			/* ms, for so many pictures */
	int           _pictures, _moment;
}

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	_is     = calloc(1, sizeof *_is);
	_balls  = [NSMutableArray array];
	self.isAccessibilityElement = YES;
	/* As high as it is wide on a phone, but no bigger than it was drawn.  On a short display it gives
	 * way to what is under it (the 740 in Dashboard.m), until its letters would be too small. */
	NSLayoutConstraint *high = [self.heightAnchor constraintEqualToAnchor:self.widthAnchor
	                                                           multiplier:RUNQ_HIGH / RUNQ_WIDE];
	high.priority = 730;
	[NSLayoutConstraint activateConstraints:@[
		high, [self.heightAnchor constraintLessThanOrEqualToConstant:RUNQ_HIGH],
		[self.heightAnchor constraintGreaterThanOrEqualToConstant:RUNQ_HIGH * 0.74],
	]];
	[self build];
	[self say];
	return self;
}

- (void)dealloc { free(_is); }

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGSize room = self.bounds.size;
	const CGFloat scale = MIN(room.width / RUNQ_WIDE, room.height / RUNQ_HIGH);
	_scene.transform = CGAffineTransformMakeScale(scale, scale);
	_scene.center    = CGPointMake(room.width / 2, room.height / 2);
	/* In the middle of the lanes. */
	_notRunning.transform = _scene.transform;
	_notRunning.center    = [_scene convertPoint:CGPointMake(RUNQ_LANE_LEFT + 135, runq_lane_y(3) + 14.2)
	                                      toView:self];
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

	const CGFloat left = RUNQ_LANE_LEFT, right = left + 270;
	UILabel *ready = text_at(_scene, CGRectMake(left, 154, 60, 18), 14, UIFontWeightSemibold, text_colour(),
	                         NSTextAlignmentLeft);
	ready.text = @"Ready";
	/* With Bold Text, a setting of the iPhone, all words are wider. */
	const CGFloat behind = left + ceil(ready.intrinsicContentSize.width) + 4;
	_unit = text_at(_scene, CGRectMake(behind, 154.5, right - behind, 18), 13, UIFontWeightRegular,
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
	/* Not in the scene, which gets dim then. */
	_notRunning = text_at(self, CGRectMake(0, 0, 270, 30), 23, UIFontWeightSemibold, text_colour(),
	                      NSTextAlignmentCenter);
	_notRunning.text   = @"Not running";
	_notRunning.hidden = YES;
	_eevdf = -1;
	self.eevdf = 0;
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
	if (!changes && !b->_moves && !is->moves && b->_x == is->x && b->_y == is->y) return;	/* it rests */
	b->_moves = is->moves;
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
		const int tid = _is->core[i].tid;
		const enum runq_kind kind = _is->core[i].kind;
		if (tid != _runs[i]) {
			_runs[i] = tid;
			_names[i].text = tid ? _called[@(tid)] : nil;
		}
		if (kind != _barKinds[i] || !_bars[i].backgroundColor) {
			_barKinds[i] = kind;
			_bars[i].backgroundColor = colour_of(kind);
		}
		_bars[i].frame = CGRectMake(0, 0, GROOVE * _is->core[i].used, 4);
		_idle[i].alpha = _is->core[i].idle;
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

/* What changes only with another moment, or another look: the numbers. */
- (void)count
{
	_moment = _is->moment;
	for (int i = 0; i < RUNQ_LANES; i++) {
		const int more = _is->lane[i].more;
		_more[i].text = more ? [NSString stringWithFormat:@"+%d", more] : nil;
	}
	_unseen.text = _is->unseen ? [NSString stringWithFormat:@"+%d", _is->unseen] : nil;
}

/* ---- the clock --------------------------------------------------------- */

- (void)tick:(CADisplayLink *)link
{
	const CFTimeInterval now = link.timestamp, began = CACurrentMediaTime();
	const double ms = _last > 0 ? (now - _last) * 1000 : 0;
	runq_go(_is, ms);
	const BOOL another = _is->moment != _moment;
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
	self.eevdf = r->eevdf;
	[self count];
	[self draw];
	[self run];
}

- (void)play:(const struct runq_record *)r threads:(const struct runq_thread *)all count:(int)n
{
	runq_play(_is, r, all, n);
	self.eevdf = r->eevdf;
	_moment   = _is->moment;
	_worked   = 0;
	_pictures = 0;
	[self run];
}

- (void)setCalled:(NSDictionary<NSNumber *, NSString *> *)called
{
	_called = [called copy];
	for (int i = 0; i < RUNQ_CORES; i++) _runs[i] = -1;	/* another name for the same number */
}

- (void)idle:(int)tid on:(int)core { _rings[core].text = [NSString stringWithFormat:@"%d", tid]; }

- (void)clear
{
	[self stop];
	runq_clear(_is);
	self.called = nil;
	[self count];
	[self draw];
}

@end
