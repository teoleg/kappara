/*
 * ios/app/SchedulerPage.m -- the screen Scheduler of the dashboard: which thread is in which run queue and
 * on which core, now and in a snapshot (ADR-0032)
 *
 * With each look of the dashboard this screen asks kappara who runs and who waits, and the threads in
 * the drawing go there.  The row above the cores says which interrupts came in the last second.  A tap on
 * Snapshot takes all that happens in one second, and a tap on Play shows it in slow motion, one step after the
 * other and none left out (ADR-0074).  Two lines over the keys say then which part of it, and how fast.
 * Without a tap kappara writes nothing down.
 *
 * The tabs at the top choose which of the two schedulers one sees (ADR-0034).  The screen opens with the
 * one that kappara uses, and goes there when that changes, whoever changed it: the key on the screen
 * Overview does, and the command dispadmin.  The other one does not run, so it is grey and nobody is in it.
 * Each of the two has a snapshot of its own here, so that one can compare them.
 */
#import "Pages.h"
#import "Dashboard.h"
#import "Charts.h"
#import "Parts.h"
#import "SchedulerView.h"

#include <math.h>

/* All of one second, and the names of the threads that were there then. */
@interface SchedulerSnapshot : NSObject {
@public
	struct runq_second *_second;			/* NULL: there is none, */
	NSString           *_wrong;			/* and why */
	int                 _from, _to;			/* the part of it that Play shows */
	NSDictionary<NSNumber *, NSString *> *_called;

	NSArray<NSNumber *> *_got;			/* the core time of each program's thread, in ms, */
	NSArray<NSString *> *_gotBy;			/* and their numbers */
}
@end
@implementation SchedulerSnapshot
- (void)dealloc { runq_free(_second); }
@end

/* Under the drawing: how long each program thread had a core in the snapshot.  Without one the place is
 * empty and stays as high, so that nothing moves.  The view gives its two parts their frames itself: rules
 * of the layout that held them together once made a text beside them narrower than it asked for. */
@interface SharesView : UIView {
@public
	UILabel     *_says;
	ColumnsView *_columns;
}
@end

@implementation SharesView

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	_says = label(13, UIFontWeightRegular, quiet_colour());
	_says.text = @"Core time";
	_columns = [ColumnsView new];
	_columns.isAccessibilityElement = YES;
	[self addSubview:_says];
	[self addSubview:_columns];
	return self;
}

- (CGSize)intrinsicContentSize { return CGSizeMake(UIViewNoIntrinsicMetric, 40 * screen_scale()); }

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGSize room = self.bounds.size, said = _says.intrinsicContentSize;
	_says.frame    = CGRectMake(0, (room.height - said.height) / 2, ceil(said.width), said.height);
	_columns.frame = CGRectMake(ceil(said.width) + 12, 0, MAX(room.width - ceil(said.width) - 12, 0), room.height);
}

- (void)show:(const SchedulerSnapshot *)s
{
	_says.hidden = _columns.hidden = !s || !s->_got.count;
	if (_says.hidden) return;
	[_columns show:s->_got names:s->_gotBy full:s->_second->lasts / 2];
	NSMutableString *all = [NSMutableString stringWithString:@"Core time each thread got"];
	for (NSUInteger i = 0; i < s->_got.count; i++)
		[all appendFormat:@", %@: %.0f ms", s->_gotBy[i], s->_got[i].doubleValue];
	_columns.accessibilityLabel = all;
}
@end

/* With -texts YES, for tools/check-screens.py: how long it was, and each time that a core got a thread, in ms. */
static void write_second(const struct runq_second *r)
{
	if (![NSUserDefaults.standardUserDefaults boolForKey:@"texts"]) return;
	NSMutableString *all = [NSMutableString stringWithFormat:@"%.6f\n", r->lasts];
	for (int i = 0; i < r->lines; i++) {
		const struct ftrace_step *e = &r->line[i];
		const BOOL gets = e->kind == FTRACE_EVENT + SCHED_SWITCH;
		if (!gets && !(e->kind == FTRACE_EVENT + SCHED_STATE && e->state == 'O')) continue;
		[all appendFormat:@"%.6f %d %d %s\n", (double)(e->ts - r->head->from) * 1000 / (double)r->head->hz, e->cpu,
		                  (int)e->from, (gets ? e->next : e->of).mode == FTRACE_KERNEL ? "kernel" : "program"];
	}
	write_text("\nanswer: second %zu\n%s", strlen(all.UTF8String), all.UTF8String);
}

@implementation SchedulerPage {
	UISegmentedControl *_which;		/* the tabs: System V, EEVDF */
	SchedulerView *_drawing;
	UIView        *_colours;		/* what they mean, under it */
	SharesView    *_shares;
	PlayKeys      *_keys;

	struct runq_thread _thread[RUNQ_THREADS];	/* of the last look, without the idle threads, */
	int            _threads;
	NSDictionary<NSNumber *, NSString *> *_called;	/* and their names */
	SchedulerSnapshot *_snapshots[2];	/* of each scheduler, or nil */
	int            _eevdf;			/* the programs have: 1 EEVDF, 0 System V */
	BOOL           _asked;			/* how it is now, and no answer yet */
	BOOL           _records, _plays;
	BOOL           _held, _stood;		/* somebody holds a handle of Part; and it stood still before that, */
	int            _was;			/* after so many steps */
	BOOL           _seen;			/* something, since this screen was opened */
}

- (NSString *)name { return @"Scheduler"; }
- (UIView *)beside
{
	if (!_which) {
		_which = switch_of(@[@"System V", @"EEVDF"], self, @selector(tabPressed));
		_which.selectedSegmentIndex = _eevdf;
	}
	return _which;
}
- (BOOL)fits       { return YES; }	/* its two keys are under the drawing, and nobody shall look for them */

/* Two arrows go round a thread.  They are drawn on 24 by 24 points. */
- (UIImage *)picture
{
	const CGFloat wide = 23 * screen_scale();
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
	_colours = colours;
	_shares  = [SharesView new];
	UIStackView *all = down(14, @[_drawing, colours, _shares]);
	[all setCustomSpacing:8 afterView:colours];

	_keys = [[PlayKeys alloc] initWithName:@"Snapshot"];
	_keys.plays   = ^{ [me playPressed]; };
	_keys.records = ^{ [me recordPressed]; };
	[_keys lines:0 from:0 to:0];
	_keys.part.holds  = ^(int handle) { [me holds:handle]; };
	_keys.part.lets   = ^(int handle) { [me lets:handle]; };
	_keys.speed.to    = RUNQ_SPEED_AT;
	_keys.speed.holds = ^(int handle) { (void)handle; [me faster]; };
	[self has:_eevdf];
	return @[card(@[all]), _keys.view];
}

/* ---- which scheduler ------------------------------------------------- */

/* kappara says so, and the screen goes to it. */
- (void)has:(int)eevdf
{
	_eevdf = eevdf;
	_which.selectedSegmentIndex = eevdf;
	[self showTab];
}

/* The tab is that of the scheduler that does not run. */
- (BOOL)off { return _which.selectedSegmentIndex != _eevdf; }

/* A tab only chooses what one sees.  A replay ends. */
- (void)tabPressed
{
	if (_plays) [self backToNow];
	[self showTab];
	if (self.off)				/* for tools/test-app.sh */
		fprintf(stderr, "\nscheduler: %s does not run\n", _eevdf ? "System V" : "EEVDF");
	[self look];
}

- (void)showTab
{
	const int tab  = (int)_which.selectedSegmentIndex;
	const BOOL off = self.off;
	_drawing.off    = off;
	_drawing.called = _called;		/* it forgot them when it was made empty for the grey tab */
	/* Else the lanes get their names with the threads, from the next look or from a replay. */
	if (off || !_seen) _drawing.eevdf = tab;
	_colours.alpha = off ? DIM : 1;
	[_shares show:off ? nil : _snapshots[tab]];
	[self showKeys];
}

- (void)otherTab
{
	_which.selectedSegmentIndex = !_which.selectedSegmentIndex;
	[self tabPressed];
}

/* ---- the keys -------------------------------------------------------- */

/* 1.0 s, 0.8 s, 0.03 s */
static NSString *seconds(double ms)
{
	return [NSString stringWithFormat:@"%.*f s", ms < 9.5 ? 3 : ms < 95 ? 2 : 1, ms / 1000];
}

/* 1,236 */
static NSString *commas(int n)
{
	static NSNumberFormatter *how;		/* to make one takes longer than to use it */
	if (!how) {
		how = [NSNumberFormatter new];
		how.numberStyle = NSNumberFormatterDecimalStyle;
	}
	return [how stringFromNumber:@(n)];
}

- (void)showKeys
{
	_which.enabled = self.machine.isOn && !_records;	/* a snapshot is of one scheduler */
	[_keys record:!self.off now:_records];
	[self showPlay];
}

/* And the word beside that key: how long the snapshot is, or why there is none.  While it plays: after how many steps
 * it is, and how many there are. */
- (void)showPlay
{
	const SchedulerSnapshot *s = _records || self.off ? nil : _snapshots[_eevdf];
	NSString *word = !s ? nil : s->_wrong ?: seconds(s->_second->lasts);
	if (_plays && s)
		word = [NSString stringWithFormat:@"%@ of %@", commas(runq_at(_drawing.shown)), commas(s->_second->steps)];
	const BOOL goes = _plays && !(_held ? _stood : _drawing.stands);
	[_keys play:s && s->_to goes:goes word:word];
	if (goes == self.machine.replays) return;
	self.machine.replays = goes;
	keep_awake(self.machine);
}

- (void)recordPressed
{
	if (_records || self.off || !self.onDisplay || !self.machine.isOn) return;
	if (_plays) [self backToNow];
	_records = YES;
	[self showKeys];
	[_keys barFor:1];
	__weak SchedulerPage *me = self;
	[self.machine second:^(void *all, size_t n, NSString *wrong) {
		struct runq_second *r = all ? runq_read(all, n) : NULL;
		dispatch_async(dispatch_get_main_queue(), ^{
			SchedulerSnapshot *s = [SchedulerSnapshot new];
			s->_second = r;			/* and it frees that */
			s->_wrong  = wrong;
			[me took:s];
		});
	}];
}

- (void)took:(SchedulerSnapshot *)s
{
	const struct runq_second *r = s->_second;
	_records = NO;
	if (r && r->full) {
		runq_free(s->_second);
		s->_second = NULL;
		s->_wrong  = @"more than a million steps";
	} else if (!r && !s->_wrong) {
		s->_wrong = @"somebody else used ftrace";
	} else if (r) {
		NSMutableDictionary<NSNumber *, NSString *> *called = [NSMutableDictionary dictionary];
		for (int i = 0; i < FTRACE_NAMES; i++) {
			const int tid = (int)r->head->name[i].tid - 1;
			const char *name = tid > 0 ? runq_name(r, tid) : NULL;
			NSString *is = name ? @(name) : nil;
			if (is) called[@(tid)] = is;
		}
		struct runq_time each[RUNQ_THREADS];
		const int n = runq_times(r, each);
		NSMutableArray<NSNumber *> *got = [NSMutableArray array];
		NSMutableArray<NSString *> *by  = [NSMutableArray array];
		for (int i = 0; i < n; i++) {
			[got addObject:@(each[i].ms)];
			[by addObject:[NSString stringWithFormat:@"%d", each[i].tid]];
		}
		s->_called = called;
		s->_got    = got;
		s->_gotBy  = by;
		s->_to     = r->steps;
		_eevdf     = r->eevdf;
		/* for tools/test-app.sh, and for tools/check-screens.py */
		const char *with = r->eevdf ? "EEVDF" : "System V";
		fprintf(stderr, "\nscheduler: %d steps in %.3f s with %s\n", r->steps, r->lasts / 1000, with);
		write_second(r);
		write_text("\nscheduler: %d steps in %.3f s with %s\n", r->steps, r->lasts / 1000, with);
	}
	_snapshots[_eevdf] = s;
	[_keys bar:0];
	[self has:_eevdf];
}

- (void)playPressed
{
	SchedulerSnapshot *s = _snapshots[_eevdf];
	if (_plays) {
		_drawing.stands = !_drawing.stands;
	} else if (s && s->_to && !_records && !self.off && self.onDisplay) {
		_drawing.called = s->_called;
		[_drawing play:s->_second of:s from:s->_from to:s->_to];
		_plays = YES;
		_shares.hidden = YES;		/* the two lines take its place */
		[_keys lines:s->_second->steps from:s->_from to:s->_to];
	}
	[self showKeys];
}

/* ---- Part and Speed -------------------------------------------------- */

/* While somebody holds a handle, the drawing shows the moment where that is. */
- (void)holds:(int)handle
{
	SchedulerSnapshot *s = _snapshots[_eevdf];
	if (!_plays) return;
	if (!_held) {
		_held  = YES;
		_stood = _drawing.stands;
		_was   = runq_at(_drawing.shown);
		_drawing.stands = YES;
	}
	s->_from = (int)_keys.part.from;
	s->_to   = (int)_keys.part.to;
	[_drawing goTo:handle == 1 ? s->_from : s->_to];
	[self shows];
}

/* After the first it plays from there, and after the second it goes on where it was.  When that is not in the part any more,
 * the part begins again. */
- (void)lets:(int)handle
{
	const SchedulerSnapshot *s = _snapshots[_eevdf];
	if (!_plays || !_held) return;
	_held = NO;
	[_drawing goTo:handle == 1 ? s->_from : _was];
	[_drawing part:s->_from to:s->_to];
	_drawing.stands = handle != 1 && _stood;
	[self shows];
}

- (void)faster { _drawing.speed = runq_speed(_keys.speed.to); }

/* Where it is now: the white line, and the word. */
- (void)shows
{
	_keys.part.at = runq_at(_drawing.shown);
	[self showPlay];
}

- (void)backToNow
{
	[self noLines];
	_drawing.called = _called;
	[self showKeys];
	[self look];
}

- (void)noLines
{
	_plays = _held = NO;
	_drawing.stands = NO;
	_shares.hidden  = NO;
	[_keys lines:0 from:0 to:0];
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
	_seen = NO;
	[self noLines];
	[_drawing clear];
	if (!_records) [_keys bar:0];
	[self has:_eevdf];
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
	self.sub = nil;
	if (!_plays && s->eevdf != _eevdf) [self has:s->eevdf];
	/* The interrupts of the last second, on all cores together. */
	for (int i = 0; i < s->intrs; i++) {
		double all = c && !self.off ? 0 : -1;
		for (int k = 0; all >= 0 && k < s->cores; k++) all += c->came[i][k];
		[_drawing interrupts:all number:s->intr[i].irq from:s->intr[i].name in:i];
	}
	[self look];
}

/* Who runs and who waits now?  While balls still go to where they were a moment ago, that is asked
 * a second later.
 * A turn lasts 20 or 50 ms, and a second is a whole number of those.  So the question comes up to 50 ms
 * later, now more and now less: else each look could find a turn at the same moment (ADR-0040). */
- (void)look
{
	if (!self.onDisplay || self.off || _asked || _plays || runq_left(_drawing.shown) > 0) return;
	_asked = YES;
	__weak SchedulerPage *me = self;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, arc4random_uniform(50) * (int64_t)NSEC_PER_MSEC),
	               dispatch_get_main_queue(), ^{
		[me.machine now:^(NSString *text) { [me got:text]; }];
	});
}

- (void)got:(NSString *)text
{
	static struct runq_record r;
	_asked = NO;
	if (!self.onDisplay || self.off || _plays || !text || !runq_read_now(&r, text.UTF8String)) return;
	[_drawing now:&r threads:_thread count:_threads];
	if (r.eevdf != _eevdf) [self has:r.eevdf];	/* it changed since the list of the threads */
	if (!_seen)				/* for tools/test-app.sh */
		fprintf(stderr, "\nscheduler: now %d run, %d wait, %d sleep\n", _drawing.shown->running,
		        _drawing.shown->waiting, _drawing.shown->asleep);
	_seen = YES;
}

- (BOOL)begins
{
	const struct runq *r = _drawing.shown;
	return _records || (_plays && runq_at(r) < r->from + 2);
}

- (void)moved
{
	if (!_plays) return;
	const struct runq *r = _drawing.shown;
	[self shows];
	if (runq_at(r) == r->from + 2)		/* for tools/test-app.sh */
		fprintf(stderr, "\nscheduler: plays %d of %d steps, %.2f ms for a picture\n", r->to - r->from,
		        _snapshots[_eevdf]->_second->steps, _drawing.cost);
}

- (void)drew
{
	if (_plays && runq_over(_drawing.shown)) [self backToNow];
}

- (void)showNothing
{
	_snapshots[0] = _snapshots[1] = nil;
	self.sub = @"kappara is off";
	_eevdf = 0;				/* it starts with System V */
	[self empty];
}

@end
