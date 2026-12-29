/*
 * ios/app/SchedulerPage.m -- the screen Scheduler of the dashboard: the threads as they go through the
 * run queues to the cores and back, in slow motion (ADR-0032)
 *
 * kappara writes the steps of its scheduler down when somebody looks at /proc/dispq, for a part of a
 * second, and the next look gets them.  So this screen looks when a replay is nearly over.  What
 * is seen has happened, up to a minute ago.
 */
#import "Pages.h"
#import "Charts.h"
#import "Parts.h"
#import "SchedulerView.h"

#include <math.h>

/* So many seconds old a record may be: when this screen is opened, so that it can show how the
 * program began that was typed before, and later. */
static const double OLDEST = 60, OLDEST_LATER = 5;

@implementation SchedulerPage {
	SchedulerView *_drawing;
	UIButton      *_pause;
	UILabel       *_times;
	BOOL           _asked;			/* and no answer yet */
	BOOL           _played;			/* something, since this screen was opened */
}

- (NSString *)name   { return @"Scheduler"; }
- (NSString *)symbol { return @"stairs"; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	_drawing = [[SchedulerView alloc] initWithFrame:CGRectZero];
	__weak SchedulerPage *me = self;
	_drawing.moved = ^{ [me moved]; };
	UILabel *rule = words(15, text_colour());
	rule.text = @"The highest queue goes first.  After 50 ms of work a thread goes back, one queue lower.";

	_pause = [UIButton buttonWithType:UIButtonTypeSystem];
	_pause.backgroundColor    = [UIColor colorWithRed:0.188 green:0.188 blue:0.2 alpha:1];
	_pause.tintColor          = text_colour();
	_pause.layer.cornerRadius = 17;
	[_pause addTarget:self action:@selector(pausePressed) forControlEvents:UIControlEventTouchUpInside];
	[NSLayoutConstraint activateConstraints:@[
		[_pause.widthAnchor constraintEqualToConstant:34], [_pause.heightAnchor constraintEqualToConstant:34],
	]];
	UILabel *slow = label(15, UIFontWeightRegular, text_colour());
	slow.text = @"Slow motion";
	_times = label(13, UIFontWeightRegular, quiet_colour());
	UIStackView *motion = across(@[_pause, down(1, @[slow, _times])]);
	motion.alignment = UIStackViewAlignmentCenter;
	UIView *second = card(@[motion]);
	/* The whole card is the key: the round one alone is small for a finger. */
	[second addGestureRecognizer:[[UITapGestureRecognizer alloc] initWithTarget:self
	                                                                     action:@selector(pausePressed)]];
	[self showNothing];
	return @[card(@[down(24, @[_drawing, rule])]), second];
}

- (void)showPause
{
	const BOOL stands = _drawing.stands;
	[_pause setImage:[UIImage systemImageNamed:stands ? @"play.fill" : @"pause.fill"
	                         withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:14]]
	        forState:UIControlStateNormal];
	_pause.accessibilityLabel = stands ? @"Play" : @"Pause";
}

- (void)pausePressed
{
	_drawing.stands = !_drawing.stands;
	[self showPause];
}

/* The clock of the drawing runs only while somebody can see it, and kappara is asked only then. */
- (void)setOnDisplay:(BOOL)on
{
	if (on == self.onDisplay) return;
	super.onDisplay = on;
	[self empty];
}

- (void)empty
{
	_played = NO;
	_drawing.stands = NO;
	[_drawing clear];			/* its clock stops too */
	[self showPause];
}

- (void)show:(const struct status *)s changed:(const struct status_change *)c
{
	[_drawing threads:s];
	if (!_played) {
		self.sub    = @"One moment";
		_times.text = @"kappara writes its steps down";
	}
	if (!self.onDisplay || _asked || _drawing.stands || _drawing.hasNext || _drawing.left > 2) return;
	_asked = YES;
	__weak SchedulerPage *me = self;
	[self.machine steps:^(NSString *text) { [me got:text]; }];
}

- (void)got:(NSString *)text
{
	struct runq_record r;
	_asked = NO;
	/* If there is none, or an old one: this look has begun a new one, for the look a second later. */
	if (!self.onDisplay || !text || !runq_read(&r, text.UTF8String)) return;
	if (r.age > (_played ? OLDEST_LATER : OLDEST)) return;
	_played = YES;
	[_drawing play:&r];
}

/* So many times faster, as a number that is easy to read: 150, 3,500, 42,000. */
static NSString *about(double times)
{
	const double step = fmax(10, pow(10, floor(log10(times)) - 1));
	return [NSNumberFormatter localizedStringFromNumber:@(round(times / step) * step)
	                                        numberStyle:NSNumberFormatterDecimalStyle];
}

- (void)moved
{
	const struct runq *r = _drawing.replay;
	NSString *waits = !r->waiting ? @"nobody waits" : r->waiting == 1 ? @"1 waits"
	                : [NSString stringWithFormat:@"%d wait", r->waiting];
	self.sub = r->running || r->waiting
		? [NSString stringWithFormat:r->running == 1 ? @"%d thread runs, %@" : @"%d threads run, %@",
		                             r->running, waits]
		: @"Nothing to do, all 4 cores are idle";
	_times.text = r->times > 0 ? [NSString stringWithFormat:@"In real life this is about %@ times faster",
	                                                        about(r->times)]
	                           : @"It plays when a thread runs";
	if (self.told) self.told();
	if (r->moment == 1 && r->times > 0)	/* for tools/test-app.sh */
		fprintf(stderr, "\nscheduler: %d steps, %d moments in %.0f s, %.0f times slower\n",
		        r->record.steps, r->moments, _drawing.left, r->times);
}

- (void)showNothing
{
	[self empty];
	self.sub    = @"kappara is off";
	_times.text = @"There is nothing to play";
}

@end
