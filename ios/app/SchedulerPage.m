/*
 * ios/app/SchedulerPage.m -- the screen Scheduler of the dashboard: which thread is in which run queue and
 * on which core, now and in a snapshot (ADR-0032)
 *
 * With each look of the dashboard this screen asks kappara who runs and who waits, and the threads in
 * the drawing go there.  A tap on Snapshot takes all steps that the scheduler makes in one second, and
 * a tap on Play shows them in slow motion.  Without a tap kappara writes nothing down.
 */
#import "Pages.h"
#import "Charts.h"
#import "Parts.h"
#import "SchedulerView.h"

#include <math.h>

@implementation SchedulerPage {
	SchedulerView *_drawing;
	UIView        *_card, *_bar;		/* the bar at its bottom: how far a recording or a replay is */
	UIStackView   *_player;			/* the round key and two lines: together they are Play */
	UIButton      *_round, *_snapshot;
	UILabel       *_what, *_how;

	struct runq_thread _thread[RUNQ_THREADS];	/* of the last look, without the idle threads, */
	int            _threads;
	NSDictionary<NSNumber *, NSString *> *_called;	/* and their names */
	struct runq_record _record;		/* the snapshot, */
	struct runq_thread _there[RUNQ_THREADS];	/* the threads that were there then, */
	int            _count;
	NSDictionary<NSNumber *, NSString *> *_calledThen;	/* their names, */
	NSString      *_taken;			/* and when that was; nil: there is none */
	BOOL           _asked;			/* how it is now, and no answer yet */
	BOOL           _records, _plays;
	BOOL           _seen;			/* something, since this screen was opened */
}

- (NSString *)name { return @"Scheduler"; }
- (BOOL)fits       { return YES; }	/* its two keys are under the drawing, and nobody shall look for them */

/* Two arrows go round a thread.  They are drawn on 24 by 24 points. */
- (UIImage *)picture
{
	const CGFloat wide = 23;
	UIGraphicsImageRenderer *paper = [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(wide, wide)];
	UIImage *drawn = [paper imageWithActions:^(UIGraphicsImageRendererContext *on) {
		CGContextRef c = on.CGContext;
		CGContextScaleCTM(c, wide / 24, wide / 24);
		for (int half = 0; half < 2; half++) {
			UIBezierPath *arrow = [UIBezierPath bezierPathWithArcCenter:CGPointMake(12.168, 12.135) radius:8.2
			                                                 startAngle:-2.9033 endAngle:-0.5861 clockwise:YES];
			[arrow moveToPoint:CGPointMake(19.6, 3.4)];
			[arrow addLineToPoint:CGPointMake(19.6, 8)];
			[arrow addLineToPoint:CGPointMake(15, 8)];
			arrow.lineWidth     = 2;
			arrow.lineCapStyle  = kCGLineCapRound;
			arrow.lineJoinStyle = kCGLineJoinRound;
			[arrow stroke];
			CGContextTranslateCTM(c, 24, 24);	/* the other one is the same, turned round */
			CGContextScaleCTM(c, -1, -1);
		}
		[[UIBezierPath bezierPathWithOvalInRect:CGRectMake(9.5, 9.5, 5, 5)] fill];
	}];
	return [drawn imageWithRenderingMode:UIImageRenderingModeAlwaysTemplate];	/* it takes the key's colour */
}

static UILabel *means(UIColor *colour, BOOL hollow, NSString *name)
{
	UILabel *l = label(13, UIFontWeightRegular, quiet_colour());
	l.attributedText = legend(colour, hollow, name, nil);
	return l;
}

static UIColor *blue(void) { return [UIColor colorWithRed:0.29 green:0.608 blue:0.961 alpha:1]; }
static UIColor *red(void)  { return [UIColor colorWithRed:1 green:0.416 blue:0.369 alpha:1]; }

static UIImage *symbol(NSString *name, CGFloat points)
{
	return [UIImage systemImageNamed:name
	               withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:points]];
}

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	__weak SchedulerPage *me = self;
	_drawing = [[SchedulerView alloc] initWithFrame:CGRectZero];
	_drawing.moved = ^{ [me moved]; };
	_drawing.drew  = ^{ [me drew]; };
	/* The colours of the screen CPU.  On a small iPhone the four need the whole line. */
	UILabel *idle = means(quiet_colour(), YES, @"Idle");
	UIStackView *colours = stack(UILayoutConstraintAxisHorizontal, 18, @[
		means(accent_colour(), NO, @"Program"), means(third_colour(), NO, @"System call"),
		means(second_colour(), NO, @"Kernel"), idle, [UIView new],
	]);
	[colours setCustomSpacing:0 afterView:idle];
	UILabel *rule = words(14.5, text_colour());
	rule.text = @"After 50 ms of work a program comes back one queue lower. Busy ones go back to 25 each second.";
	UIStackView *all = down(14, @[_drawing, colours, rule]);
	[all setCustomSpacing:8 afterView:colours];

	_round = [UIButton buttonWithType:UIButtonTypeSystem];
	_round.backgroundColor    = [UIColor colorWithRed:0.188 green:0.188 blue:0.2 alpha:1];
	_round.tintColor          = text_colour();
	_round.layer.cornerRadius = 17;
	[_round addTarget:self action:@selector(playPressed) forControlEvents:UIControlEventTouchUpInside];
	_what   = label(15, UIFontWeightRegular, text_colour());
	_how    = label(13, UIFontWeightRegular, quiet_colour());
	_player = across(@[_round, down(1, @[_what, _how])]);
	_player.alignment = UIStackViewAlignmentCenter;

	UIButtonConfiguration *look = UIButtonConfiguration.filledButtonConfiguration;
	look.cornerStyle   = UIButtonConfigurationCornerStyleCapsule;
	look.contentInsets = NSDirectionalEdgeInsetsMake(0, 14, 0, 14);
	look.imagePadding  = 6;
	look.image         = symbol(@"record.circle", 14);
	look.attributedTitle = [[NSAttributedString alloc] initWithString:@"Snapshot" attributes:@{
		NSFontAttributeName: [UIFont systemFontOfSize:14.5 * text_scale() weight:UIFontWeightSemibold] }];
	_snapshot = [UIButton buttonWithConfiguration:look primaryAction:nil];
	[_snapshot addTarget:self action:@selector(snapshotPressed) forControlEvents:UIControlEventTouchUpInside];
	[_snapshot setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
	[_snapshot setContentCompressionResistancePriority:UILayoutPriorityRequired
	                                           forAxis:UILayoutConstraintAxisHorizontal];
	[NSLayoutConstraint activateConstraints:@[
		[_round.widthAnchor constraintEqualToConstant:34], [_round.heightAnchor constraintEqualToConstant:34],
		[_snapshot.heightAnchor constraintEqualToConstant:32],
	]];
	UIStackView *keys = across(@[_player, _snapshot]);
	keys.alignment = UIStackViewAlignmentCenter;
	_card = card(@[keys]);
	_card.clipsToBounds = YES;		/* its corners are round, and the bar's are not */
	_bar  = [UIView new];
	[_card addSubview:_bar];
	/* The keys are small for a finger, so the card around each belongs to it. */
	[_card addGestureRecognizer:[[UITapGestureRecognizer alloc] initWithTarget:self
	                                                                    action:@selector(cardPressed:)]];
	[self showKeys];
	return @[card(@[all]), _card];
}

/* ---- the keys -------------------------------------------------------- */

/* 1.0 s, 0.8 s, 0.03 s */
static NSString *seconds(double ms)
{
	return [NSString stringWithFormat:@"%.*f s", ms < 9.5 ? 3 : ms < 95 ? 2 : 1, ms / 1000];
}

/* A number that is easy to read: 30, 150, 3,500. */
static NSString *about(double times)
{
	const double step = fmax(10, pow(10, floor(log10(fmax(times, 1))) - 1));
	return [NSNumberFormatter localizedStringFromNumber:@(fmax(round(times / step), 1) * step)
	                                        numberStyle:NSNumberFormatterDecimalStyle];
}

- (void)showKeys
{
	const BOOL can = _plays || (_taken && !_records);
	[_round setImage:symbol(_plays && !_drawing.stands ? @"pause.fill" : @"play.fill", 14)
	        forState:UIControlStateNormal];
	_round.alpha = can ? 1 : 0.35;
	_round.accessibilityLabel  = _plays && !_drawing.stands ? @"Pause" : @"Play";
	_round.accessibilityTraits = UIAccessibilityTraitButton | (can ? 0 : UIAccessibilityTraitNotEnabled);
	if (_records) {
		_what.text = @"Recording";
		_how.text  = @"1 second of kappara";
	} else if (_plays) {
		_what.text = @"Slow motion";
		_how.text  = [NSString stringWithFormat:@"%@, %@ times slower", seconds(_record.lasts),
		                                        about(_drawing.shown->times)];
	} else if (_taken) {
		_what.text = [@"Snapshot of " stringByAppendingString:_taken];
		_how.text  = [seconds(_record.lasts) stringByAppendingString:@", plays in slow motion"];
	} else {
		_what.text = @"No snapshot yet";
		_how.text  = @"Records 1 second";
	}
	UIButtonConfiguration *look = _snapshot.configuration;
	look.baseForegroundColor = _records ? red() : blue();
	look.baseBackgroundColor = _records ? [UIColor colorWithRed:0.227 green:0.125 blue:0.125 alpha:1]
	                                    : [UIColor colorWithRed:0.173 green:0.173 blue:0.188 alpha:1];
	_snapshot.configuration = look;
}

- (void)showBar:(double)part colour:(UIColor *)colour
{
	const CGSize room = _card.bounds.size;
	_bar.backgroundColor = colour;
	_bar.frame = CGRectMake(0, room.height - 4, room.width * part, 4);
}

- (void)cardPressed:(UITapGestureRecognizer *)tap
{
	if ([tap locationInView:_snapshot].x > -8) [self snapshotPressed];
	else [self playPressed];
}

/* The first look throws away what was written down before it.  A second later the next one has all
 * that happened since. */
- (void)snapshotPressed
{
	if (_records || !self.onDisplay || !self.machine.isOn) return;
	if (_plays) [self backToNow];
	_records = YES;
	NSDateFormatter *clock = [NSDateFormatter new];
	[clock setLocalizedDateFormatFromTemplate:@"Jmmss"];
	NSString *when = [clock stringFromDate:NSDate.date];
	[self showKeys];
	[self showBar:0 colour:red()];
	[UIView animateWithDuration:1 delay:0 options:UIViewAnimationOptionCurveLinear
	                 animations:^{ [self showBar:1 colour:red()]; } completion:nil];
	__weak SchedulerPage *me = self;
	[self.machine steps:^(NSString *before) {
		(void)before;
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
			[me.machine steps:^(NSString *text) { [me took:text at:when]; }];
		});
	}];
}

- (void)took:(NSString *)text at:(NSString *)when
{
	static struct runq_record r;		/* it is big for a stack */
	_records = NO;
	if (text && runq_read(&r, text.UTF8String)) {
		_record = r;
		_taken  = when;
		_count  = _threads;
		_calledThen = _called;
		memcpy(_there, _thread, sizeof _there);
		fprintf(stderr, "\nscheduler: %d steps in %.3f s\n", r.steps, r.lasts / 1000);	/* for tools/test-app.sh */
	}
	[_bar.layer removeAllAnimations];
	[self showBar:0 colour:red()];
	[self showKeys];
}

- (void)playPressed
{
	if (_plays) {
		_drawing.stands = !_drawing.stands;
	} else if (_taken && !_records && self.onDisplay) {
		_drawing.called = _calledThen;
		[_drawing play:&_record threads:_there count:_count];
		_plays = _drawing.shown->moments > 0;
	}
	[self showKeys];
}

- (void)backToNow
{
	_plays = NO;
	_drawing.stands = NO;
	_drawing.called = _called;
	[self showBar:0 colour:red()];
	[self showKeys];
	[self look];
}

/* ---- the drawing ----------------------------------------------------- */

/* Its clock runs only while somebody can see it, and kappara is asked only then. */
- (void)setOnDisplay:(BOOL)on
{
	if (on == self.onDisplay) return;
	super.onDisplay = on;
	[self empty];
}

- (void)empty
{
	_plays = _seen = NO;
	_drawing.stands = NO;
	[_drawing clear];
	if (!_records) [self showBar:0 colour:red()];
	[self showKeys];
}

- (void)show:(const struct status *)s changed:(const struct status_change *)c
{
	NSMutableDictionary<NSNumber *, NSString *> *called = [NSMutableDictionary dictionary];
	int core = 0;
	_threads = 0;
	for (int i = 0; i < s->threads && i < STATUS_THREADS && _threads < RUNQ_THREADS; i++) {
		const struct status_thread *t = &s->thread[i];
		if (t->idle) {				/* one for each core, made one after the other */
			if (core < RUNQ_CORES) [_drawing idle:t->tid on:core++];
			continue;
		}
		called[@(t->tid)] = @(t->name);
		_thread[_threads++] = (struct runq_thread){ .tid = t->tid, .kernel = t->kernel };
	}
	_called = called;
	if (!_plays) _drawing.called = called;
	if (!_seen) {
		self.lead = nil;
		self.sub  = @"One moment";
	}
	[self look];
}

/* Who runs and who waits now?  While balls still go to where they were a moment ago, that is asked
 * a second later. */
- (void)look
{
	if (!self.onDisplay || _asked || _plays || runq_left(_drawing.shown) > 0) return;
	_asked = YES;
	__weak SchedulerPage *me = self;
	[self.machine now:^(NSString *text) { [me got:text]; }];
}

- (void)got:(NSString *)text
{
	static struct runq_record r;
	_asked = NO;
	if (!self.onDisplay || _plays || !text || !runq_read_now(&r, text.UTF8String)) return;
	[_drawing now:&r threads:_thread count:_threads];
	[self tell];
	if (!_seen)				/* for tools/test-app.sh */
		fprintf(stderr, "\nscheduler: now %d run, %d wait, %d sleep\n", _drawing.shown->running,
		        _drawing.shown->waiting, _drawing.shown->asleep);
	_seen = YES;
}

/* The line at the top, in the words of ps: a thread that waits in a run queue is ready. */
- (void)tell
{
	const struct runq *r = _drawing.shown;
	NSString *ready = !r->waiting ? @"none is ready" : [NSString stringWithFormat:@"%d ready", r->waiting];
	self.lead       = _plays ? @"Snapshot" : @"Now";
	self.leadColour = _plays ? blue() : text_colour();
	self.sub = r->running || r->waiting
		? [NSString stringWithFormat:r->running == 1 ? @"%d thread runs, %@" : @"%d threads run, %@",
		                             r->running, ready]
		: @"all 4 cores are idle";
	if (self.told) self.told();
}

- (void)moved
{
	if (!_plays) return;
	const struct runq *r = _drawing.shown;
	[self tell];
	if (r->moment == 2)			/* for tools/test-app.sh */
		fprintf(stderr, "\nscheduler: plays %d moments in %.0f s, %.0f times slower, %.2f ms for a picture\n",
		        r->moments, r->times * _record.lasts / 1000, r->times, _drawing.cost);
}

- (void)drew
{
	if (!_plays) return;
	const struct runq *r = _drawing.shown;
	[self showBar:runq_done(r) colour:accent_colour()];
	if (runq_left(r) <= 0) [self backToNow];
}

- (void)showNothing
{
	_taken   = nil;
	self.lead = nil;
	self.sub  = @"kappara is off";
	[self empty];
}

@end
