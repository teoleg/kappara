/*
 * ios/app/ProcessorPage.m -- the screen CPU of the dashboard: the load of the cores, and the threads
 */
#import "Pages.h"
#import "Charts.h"
#import "Parts.h"

#include <math.h>

/* The table of threads: after the name what it does now, its priority, and the time it used. */
#define THREAD_COLUMNS @[@60, @58, @66]

@implementation ProcessorPage {
	UILabel   *_load;
	LoadView  *_chart;
	PartsView *_who;
	UILabel   *_programs, *_inCalls, *_kernel, *_idle;
	NSArray<UILabel *>  *_coreLoads, *_coreRuns;
	NSArray<LoadView *> *_coreCharts;
	UILabel   *_switches, *_calls, *_interrupts;
	UIStackView *_counts;

	UILabel   *_count;
	NSArray<UILabel *>     *_groups;	/* a line above each kind of thread */
	NSArray<UIView *>      *_groupParts;	/* that line with its threads: hidden when there are none */
	NSArray<UIStackView *> *_rows;		/* and its threads */
}

- (NSString *)name    { return @"CPU"; }
- (NSString *)symbol  { return @"cpu"; }
- (NSString *)heading { return @"Processor"; }
- (NSArray<NSString *> *)views { return @[@"Load", @"Threads"]; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	return view ? self.threadCards : self.loadCards;
}

- (NSArray<UIView *> *)loadCards
{
	_load  = label(26, UIFontWeightSemibold, text_colour());
	_chart = [[LoadView alloc] initWithFrame:CGRectZero];
	[_chart.heightAnchor constraintEqualToConstant:140].active = YES;
	_chart.isAccessibilityElement = YES;
	/* The cores' time in four parts: programs, the kernel at work for them, the kernel's own
	 * threads, and nothing. */
	UILabel *asks = label(13, UIFontWeightRegular, text_colour());
	asks.text = @"Who uses the cores now";
	_who = [[PartsView alloc] initWithFrame:CGRectZero];
	[_who.heightAnchor constraintEqualToConstant:10].active = YES;
	_programs = label(13, UIFontWeightRegular, quiet_colour());
	_inCalls  = label(13, UIFontWeightRegular, quiet_colour());
	_kernel   = label(13, UIFontWeightRegular, quiet_colour());
	_idle     = label(13, UIFontWeightRegular, quiet_colour());
	UIStackView *names = down(9, @[tiles(@[_programs, _inCalls]), tiles(@[_kernel, _idle])]);
	UIView *all = card(@[line(title(@"Processor"), _load), _chart, down(10, @[asks, _who, names])]);

	NSMutableArray<UILabel *> *loads = [NSMutableArray array], *runs = [NSMutableArray array];
	NSMutableArray<LoadView *> *charts = [NSMutableArray array];
	NSMutableArray<UIView *> *cells = [NSMutableArray array];
	for (int i = 0; i < STATUS_CORES; i++) {
		UILabel *l = label(15, UIFontWeightRegular, quiet_colour());
		UILabel *r = label(13, UIFontWeightRegular, quiet_colour());
		LoadView *v = [[LoadView alloc] initWithFrame:CGRectZero];
		v.plain = YES;
		[v.heightAnchor constraintEqualToConstant:44].active = YES;
		[loads addObject:l];
		[runs addObject:r];
		[charts addObject:v];
		[cells addObject:down(6, @[line(title([NSString stringWithFormat:@"Core %d", i]), l), v, r])];
	}
	_coreLoads  = loads;
	_coreRuns   = runs;
	_coreCharts = charts;
	NSMutableArray<UIView *> *pairs = [NSMutableArray array];
	for (NSUInteger i = 0; i + 1 < cells.count; i += 2) {
		UIStackView *pair = tiles(@[cells[i], cells[i + 1]]);
		pair.spacing = 16;
		[pairs addObject:pair];
	}
	UIView *cores = card(@[title(@"Cores"), down(14, pairs)]);

	_switches   = label(22, UIFontWeightSemibold, text_colour());
	_calls      = label(22, UIFontWeightSemibold, text_colour());
	_interrupts = label(22, UIFontWeightSemibold, text_colour());
	_counts = down(8, @[]);
	UIView *inside = card(@[title(@"The kernel, in the last second"),
	                        tiles(@[tile(@"Thread switches", _switches), tile(@"System calls", _calls),
	                                tile(@"Interrupts", _interrupts)]),
	                        _counts]);
	[self showNothing];
	return @[all, cores, inside];
}

- (NSArray<UIView *> *)threadCards
{
	_count = label(15, UIFontWeightRegular, quiet_colour());
	NSMutableArray<UILabel *> *groups = [NSMutableArray array];
	NSMutableArray<UIStackView *> *rows = [NSMutableArray array];
	NSMutableArray<UIView *> *parts = [NSMutableArray array];
	NSMutableArray<UIView *> *all = [NSMutableArray array];
	[all addObject:line(title(@"Threads"), _count)];
	/* A thread is on one core at a time.  The numbers of the other view are of all together. */
	[all addObject:note(@"100% is one core here, and all four cores under Load.")];
	[all addObject:table_head(THREAD_COLUMNS, @[@"Thread", @"Now", @"Priority", @"Time"])];
	for (int i = 0; i < 3; i++) {
		UILabel *l = label(13, UIFontWeightSemibold, quiet_colour());
		UIStackView *r = down(8, @[]);
		[groups addObject:l];
		[rows addObject:r];
		UIView *part = hideable(down(8, @[rule(), l, r]));
		part.hidden = YES;		/* until kappara says which threads there are */
		[parts addObject:part];
		[all addObject:part];
	}
	_groups     = groups;
	_groupParts = parts;
	_rows       = rows;
	return @[card(all)];
}

- (void)keep:(const struct status *)s changed:(const struct status_change *)c
{
	if (!c) return;
	[_chart add:c->busy];
	for (int i = 0; i < s->cores && i < STATUS_CORES; i++) [_coreCharts[i] add:c->share[i]];
}

static NSString *percent(double share) { return [NSString stringWithFormat:@"%.0f%%", 100 * share]; }

/* The part between two borders, each rounded for itself: so all parts together are 100%, and those
 * of the work are the number at the top. */
static NSString *between(double from, double to) { return percent((rint(100 * to) - rint(100 * from)) / 100); }

/* 24.91 s, then with fewer decimals, then in minutes and hours: a thread can run for days. */
static NSString *used(double seconds)
{
	if (seconds < 100) return [NSString stringWithFormat:@"%.2f s", seconds];
	if (seconds < 6000) return [NSString stringWithFormat:@"%.0f s", seconds];
	if (seconds < 360000) return [NSString stringWithFormat:@"%.0f min", seconds / 60];
	return [NSString stringWithFormat:@"%.0f h", seconds / 3600];
}

- (void)showParts:(const struct status_change *)c
{
	const double calls = c ? c->programs + c->in_calls : 0;
	_programs.attributedText = legend(accent_colour(), NO, @"Programs", c ? between(0, c->programs) : nil);
	_inCalls.attributedText  = legend(third_colour(), NO, @"System calls", c ? between(c->programs, calls) : nil);
	_kernel.attributedText   = legend(second_colour(), NO, @"Kernel threads", c ? between(calls, c->busy) : nil);
	_idle.attributedText     = legend(line_colour(), NO, @"Idle", c ? between(c->busy, 1) : nil);
	[_who show:c ? @[@(c->programs), @(c->in_calls), @(c->kernel)] : @[]
	   colours:@[accent_colour(), third_colour(), second_colour()]];
}

- (void)show:(const struct status *)s changed:(const struct status_change *)c
{
	self.sub = c ? [NSString stringWithFormat:@"%d cores.  %@ busy", s->cores, percent(c->busy)]
	             : [NSString stringWithFormat:@"%d cores", s->cores];
	_load.text = c ? percent(c->busy) : @"–";
	if (c) {
		_chart.accessibilityLabel = [NSString stringWithFormat:@"Load of the processor in the last minute, "
		                             "now %.0f percent", 100 * c->busy];
	}
	[self showParts:c];
	int ready = 0;
	for (int i = 0; i < STATUS_CORES; i++) {
		const BOOL there = i < s->cores;
		_coreLoads[i].text = there && c ? percent(c->share[i]) : @"–";
		_coreRuns[i].text  = there ? [NSString stringWithFormat:@"now: %s", s->runs[i]] : @" ";
		ready += there ? s->waiting[i] : 0;
	}
	_switches.text   = c ? count(c->switches) : @"–";
	_calls.text      = c ? count(c->calls) : @"–";
	_interrupts.text = c ? count(c->interrupts) : @"–";
	fill(_counts, @[
		@[@"Ready threads, in the run queues", [NSString stringWithFormat:@"%d", ready]],
		@[@"Load average, 1, 5 and 15 min", [NSString stringWithFormat:@"%.2f  %.2f  %.2f",
		                                      s->loadavg[0], s->loadavg[1], s->loadavg[2]]],
	]);
	[self showThreads:s changed:c];
}

/* First programs, then the kernel's threads, then the idle threads, one for each core. */
static int rank(const struct status_thread *t)
{
	return t->idle ? 2 : t->kernel ? 1 : 0;
}

/* The same threads as ps shows; of each kind the busiest first.  The idle threads keep the order of
 * their cores. */
- (void)showThreads:(const struct status *)s changed:(const struct status_change *)c
{
	struct { struct status_thread t; double share; } list[STATUS_THREADS], x;
	int n = 0, of[3] = { 0, 0, 0 };
	for (int i = 0; i < s->threads && i < STATUS_THREADS; i++) {
		x.t = s->thread[i];
		x.share = c ? c->thread[i] : 0;
		of[rank(&x.t)]++;
		int at = n++;
		for (; at && (rank(&list[at - 1].t) > rank(&x.t)
		           || (rank(&list[at - 1].t) == rank(&x.t) && !x.t.idle && list[at - 1].share < x.share)); at--)
			list[at] = list[at - 1];
		list[at] = x;
	}
	_count.text = [NSString stringWithFormat:@"%d, of these %d of the kernel, %d idle", n, of[1], of[2]];
	NSArray<NSString *> *names = @[@"Programs", @"Of the kernel", @"Idle threads"];
	for (int kind = 0, from = 0; kind < 3; from += of[kind++]) {
		_groups[kind].text = [NSString stringWithFormat:@"%@, %d", names[kind], of[kind]];
		_groupParts[kind].hidden = !of[kind];
		NSMutableArray<NSArray<NSString *> *> *rows = [NSMutableArray array];
		for (int i = from; i < from + of[kind]; i++) {
			const struct status_thread *t = &list[i].t;
			/* Now: its part of a core in the last second, or if there was none, the word that
			 * ps has for its state. */
			[rows addObject:@[[NSString stringWithFormat:@"%d  %s", t->tid, t->name],
				list[i].share >= 0.005 ? percent(list[i].share) : @(t->state).lowercaseString,
				t->idle ? @"–" : [NSString stringWithFormat:@"%d", t->priority], used(t->seconds)]];
		}
		fill_table(_rows[kind], THREAD_COLUMNS, rows);
		for (int i = 0; i < of[kind]; i++) {
			const struct status_thread *t = &list[from + i].t;
			UILabel *who = cell(_rows[kind], (NSUInteger)i, 0);
			/* Its number is quiet; the name of a program is not. */
			NSMutableAttributedString *text = [[NSMutableAttributedString alloc]
				initWithString:[NSString stringWithFormat:@"%d  %s", t->tid, t->name]
				    attributes:@{ NSFontAttributeName: who.font,
				                  NSForegroundColorAttributeName: t->kernel ? quiet_colour() : text_colour() }];
			[text addAttribute:NSForegroundColorAttributeName value:quiet_colour()
			             range:NSMakeRange(0, [NSString stringWithFormat:@"%d", t->tid].length)];
			who.attributedText = text;
			cell(_rows[kind], (NSUInteger)i, 1).textColor =
				list[from + i].share >= 0.005 ? text_colour() : quiet_colour();
		}
	}
}

- (void)showNothing
{
	self.sub = @"kappara is off";
	_load.text = _switches.text = _calls.text = _interrupts.text = @"–";
	[self showParts:NULL];
	[_chart clear];
	for (int i = 0; i < STATUS_CORES; i++) {
		_coreLoads[i].text = @"–";
		_coreRuns[i].text  = @" ";
		[_coreCharts[i] clear];
	}
	fill(_counts, @[]);
	_count.text = @"";
	for (UIView *part in _groupParts) part.hidden = YES;
}

@end
