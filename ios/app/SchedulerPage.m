/*
 * ios/app/SchedulerPage.m -- the screen Scheduler of the dashboard: which thread is in which run queue and
 * on which core, now and in a snapshot (ADR-0032)
 *
 * With each look of the dashboard this screen asks kappara who runs and who waits, and the threads in
 * the drawing go there.  A tap on Snapshot takes all steps that the scheduler makes in one second, and
 * a tap on Play shows them in slow motion.  Without a tap kappara writes nothing down.
 *
 * The switch at the top gives all programs another scheduler while they run (ADR-0034).  It shows what
 * kappara says, whoever has changed it.  Each of the two schedulers has a snapshot of its own here, so
 * that one can go from one to the other and compare.
 */
#import "Pages.h"
#import "Charts.h"
#import "Parts.h"
#import "SchedulerView.h"

#include <math.h>

/* The steps of one second, and the threads that were there then. */
@interface SchedulerSnapshot : NSObject {
@public
	struct runq_record _record;
	struct runq_thread _there[RUNQ_THREADS];
	int                _count;
	NSDictionary<NSNumber *, NSString *> *_called;	/* their names */
	NSString          *_taken;			/* when that was */
	NSArray<NSNumber *> *_got;			/* the core time of each program's thread, in ms, */
	NSArray<NSString *> *_gotBy;			/* and their numbers */
}
@end
@implementation SchedulerSnapshot
@end

/* What stands under the drawing is one of three things, all in the same place, so that nothing moves when
 * another one comes: how System V chooses, how EEVDF does, or the core time that each thread got in a
 * snapshot.  The place is as high as the longer sentence.  This view reckons that itself, from the width
 * that it has.  When rules of the layout held the three together, a sentence of three lines had room for
 * two. */
@interface UnderView : UIView {
@public
	UILabel     *_rules[2], *_says;
	ColumnsView *_columns;
	CGFloat      _wide;
}
@end

@implementation UnderView

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	for (int i = 0; i < 2; i++) [self addSubview:_rules[i] = words(14.5, text_colour())];
	_rules[0].text = @"After 50 ms of work a program comes back one queue lower. "
	                 @"Busy ones go back to 25 each second.";
	_rules[1].text = @"Each thread gets the same core time. "
	                 @"One that had more climbs back while the others run.";
	_says = words(12.5, quiet_colour());
	_says.text = @"Core time\neach got";
	_columns = [ColumnsView new];
	_columns.isAccessibilityElement = YES;
	[self addSubview:_says];
	[self addSubview:_columns];
	_wide = 300;		/* as on a narrow phone, until the first layout */
	return self;
}

static CGSize needs(UILabel *l, CGFloat wide) { return [l sizeThatFits:CGSizeMake(wide, CGFLOAT_MAX)]; }

- (CGSize)intrinsicContentSize
{
	const CGFloat one = needs(_rules[0], _wide).height, other = needs(_rules[1], _wide).height;
	return CGSizeMake(UIViewNoIntrinsicMetric, ceil(MAX(one, other)));
}

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGSize room = self.bounds.size;
	if (fabs(room.width - _wide) > 0.01) {
		_wide = room.width;
		[self invalidateIntrinsicContentSize];
	}
	for (int i = 0; i < 2; i++)
		_rules[i].frame = CGRectMake(0, 0, room.width,
		                             MIN(needs(_rules[i], room.width).height, room.height));
	const CGFloat said = ceil(needs(_says, room.width).width);
	_says.frame    = CGRectMake(0, 0, said, room.height);
	_columns.frame = CGRectMake(said + 12, 0, MAX(room.width - said - 12, 0), room.height);
}

- (void)show:(int)eevdf snapshot:(const SchedulerSnapshot *)s
{
	const BOOL shares = s && s->_got.count;
	for (int i = 0; i < 2; i++) _rules[i].hidden = shares || i != eevdf;
	_says.hidden = _columns.hidden = !shares;
	if (!shares) return;
	[_columns show:s->_got names:s->_gotBy full:s->_record.lasts / 2];
	NSMutableString *all = [NSMutableString stringWithString:@"Core time each thread got"];
	for (NSUInteger i = 0; i < s->_got.count; i++)
		[all appendFormat:@", %@: %.0f ms", s->_gotBy[i], s->_got[i].doubleValue];
	_columns.accessibilityLabel = all;
}
@end

@implementation SchedulerPage {
	UISegmentedControl *_which;		/* System V or EEVDF */
	SchedulerView *_drawing;
	UnderView     *_under;
	UIView        *_card, *_bar;		/* the bar at its bottom: how far a recording or a replay is */
	UIStackView   *_player;			/* the round key and two lines: together they are Play */
	UIButton      *_round, *_snapshot;
	UILabel       *_what, *_how;

	struct runq_thread _thread[RUNQ_THREADS];	/* of the last look, without the idle threads, */
	int            _threads;
	NSDictionary<NSNumber *, NSString *> *_called;	/* and their names */
	SchedulerSnapshot *_snapshots[2];	/* of each scheduler, or nil */
	int            _eevdf;			/* the programs have: 1 EEVDF, 0 System V */
	BOOL           _chosen;			/* the switch was used, and no answer yet */
	BOOL           _asked;			/* how it is now, and no answer yet */
	BOOL           _records, _plays;
	BOOL           _seen;			/* something, since this screen was opened */
}

- (NSString *)name { return @"Scheduler"; }
- (UIView *)beside
{
	if (!_which) {
		_which = switch_of(@[@"System V", @"EEVDF"], self, @selector(whichPressed));
		_which.selectedSegmentIndex = _eevdf;
	}
	return _which;
}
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
	_under = [UnderView new];
	UIStackView *all = down(14, @[_drawing, colours, _under]);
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
	[self has:_eevdf];
	return @[card(@[all]), _card];
}

/* ---- which scheduler ------------------------------------------------- */

/* kappara says so. */
- (void)has:(int)eevdf
{
	_eevdf = eevdf;
	_which.selectedSegmentIndex = eevdf;
	[_under show:eevdf snapshot:_snapshots[eevdf]];
	[self showKeys];
}

/* All programs go over at once, while they run.  A replay ends.  The threads go to their new places when
 * they have arrived where they go now. */
- (void)whichPressed
{
	__weak SchedulerPage *me = self;
	_chosen = YES;
	if (_plays) [self backToNow];
	[self.machine use:_which.selectedSegmentIndex == 1 then:^(NSString *text) { [me went:text]; }];
}

- (void)went:(NSString *)text
{
	static struct runq_record r;
	_chosen = NO;
	[self has:text && runq_read_now(&r, text.UTF8String) ? r.eevdf : _eevdf];
	const struct runq *is = _drawing.shown;
	const double wait = is->moments ? 0 : runq_left(is);
	__weak SchedulerPage *me = self;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(wait * NSEC_PER_SEC)), dispatch_get_main_queue(),
	               ^{ [me look]; });
}

- (void)choose:(BOOL)eevdf
{
	_which.selectedSegmentIndex = eevdf;
	[self whichPressed];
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
	const SchedulerSnapshot *s = _snapshots[_eevdf];
	const BOOL can = _plays || (s && !_records);
	_which.enabled = self.machine.isOn && !_records;	/* a snapshot is of one scheduler */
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
		const struct runq *is = _drawing.shown;
		_how.text  = [NSString stringWithFormat:@"%@, %@ times slower", seconds(is->record.lasts),
		                                        about(is->times)];
	} else if (s) {
		_what.text = [@"Snapshot of " stringByAppendingString:s->_taken];
		_how.text  = [seconds(s->_record.lasts) stringByAppendingString:@", plays in slow motion"];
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
	if (_records || _chosen || !self.onDisplay || !self.machine.isOn) return;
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
	SchedulerSnapshot *s = [SchedulerSnapshot new];
	const struct runq_record *r = &s->_record;
	_records = NO;
	if (text && runq_read(&s->_record, text.UTF8String)) {
		s->_taken  = when;
		s->_count  = _threads;
		s->_called = _called;
		memcpy(s->_there, _thread, sizeof s->_there);
		struct runq_time each[RUNQ_THREADS];
		const int n = runq_times(r, each);
		NSMutableArray<NSNumber *> *got = [NSMutableArray array];
		NSMutableArray<NSString *> *by  = [NSMutableArray array];
		for (int i = 0; i < n; i++) {
			[got addObject:@(each[i].ms)];
			[by addObject:[NSString stringWithFormat:@"%d", each[i].tid]];
		}
		s->_got   = got;
		s->_gotBy = by;
		_snapshots[r->eevdf] = s;
		_eevdf = r->eevdf;
		/* for tools/test-app.sh, and for tools/check-screens.py */
		const char *with = r->eevdf ? "EEVDF" : "System V";
		fprintf(stderr, "\nscheduler: %d steps in %.3f s with %s\n", r->steps, r->lasts / 1000, with);
		write_text("\nscheduler: %d steps in %.3f s with %s\n", r->steps, r->lasts / 1000, with);
	}
	[_bar.layer removeAllAnimations];
	[self showBar:0 colour:red()];
	[self has:_eevdf];
}

- (void)playPressed
{
	const SchedulerSnapshot *s = _snapshots[_eevdf];
	if (_plays) {
		_drawing.stands = !_drawing.stands;
	} else if (s && !_records && !_chosen && self.onDisplay) {
		_drawing.called = s->_called;
		[_drawing play:&s->_record threads:s->_there count:s->_count];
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
 * a second later.  A replay that was ended before its time does not count. */
- (void)look
{
	const struct runq *is = _drawing.shown;
	if (!self.onDisplay || _asked || _chosen || _plays || (!is->moments && runq_left(is) > 0)) return;
	_asked = YES;
	__weak SchedulerPage *me = self;
	[self.machine now:^(NSString *text) { [me got:text]; }];
}

- (void)got:(NSString *)text
{
	static struct runq_record r;
	_asked = NO;
	if (!self.onDisplay || _chosen || _plays || !text || !runq_read_now(&r, text.UTF8String)) return;
	[_drawing now:&r threads:_thread count:_threads];
	if (r.eevdf != _eevdf) [self has:r.eevdf];	/* somebody used dispadmin, or kappara began anew */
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
		        r->moments, r->times * r->record.lasts / 1000, r->times, _drawing.cost);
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
	_snapshots[0] = _snapshots[1] = nil;
	self.lead = nil;
	self.sub  = @"kappara is off";
	[self empty];
	[self has:0];				/* it starts with System V */
	_drawing.eevdf = 0;
}

@end
