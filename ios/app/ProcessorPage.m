/*
 * ios/app/ProcessorPage.m -- the screen CPU of the dashboard: the load of the cores, and the threads
 */
#import "Pages.h"
#import "Charts.h"
#import "Parts.h"

/* The table of threads: after the name what it does now, its priority, and the time it used. */
#define THREAD_COLUMNS @[@60, @58, @66]

@implementation ProcessorPage {
	UILabel   *_load;
	LoadView  *_chart;
	PartsView *_who;
	UILabel   *_programs, *_kernel, *_idle;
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
	/* The cores' time in three parts.  What the kernel does for a program, a system call, is
	 * the program's: kappara counts time for each thread, and only its own threads are the
	 * kernel's here. */
	UILabel *asks = label(13, UIFontWeightRegular, text_colour());
	asks.text = @"Who uses the cores now";
	_who = [[PartsView alloc] initWithFrame:CGRectZero];
	[_who.heightAnchor constraintEqualToConstant:10].active = YES;
	_programs = label(13, UIFontWeightRegular, quiet_colour());
	_kernel   = label(13, UIFontWeightRegular, quiet_colour());
	_idle     = label(13, UIFontWeightRegular, quiet_colour());
	UIStackView *names = stack(UILayoutConstraintAxisHorizontal, 14, @[_programs, _kernel, _idle, [UIView new]]);
	UIView *all = card(@[line(title(@"Processor"), _load), _chart, down(8, @[asks, _who, names])]);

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

/* 24.91 s, then with fewer decimals, then in minutes and hours: a thread can run for days. */
static NSString *used(double seconds)
{
	if (seconds < 100) return [NSString stringWithFormat:@"%.2f s", seconds];
	if (seconds < 6000) return [NSString stringWithFormat:@"%.0f s", seconds];
	if (seconds < 360000) return [NSString stringWithFormat:@"%.0f min", seconds / 60];
	return [NSString stringWithFormat:@"%.0f h", seconds / 3600];
}

- (void)show:(const struct status *)s changed:(const struct status_change *)c
{
	self.sub = c ? [NSString stringWithFormat:@"%d cores.  %@ busy", s->cores, percent(c->busy)]
	             : [NSString stringWithFormat:@"%d cores", s->cores];
	_load.text = c ? percent(c->busy) : @"–";
	if (c) {
		_chart.accessibilityLabel = [NSString stringWithFormat:@"Load of the processor in the last minute, "
		                             "now %.0f percent", 100 * c->busy];
		[_who show:@[@(c->programs), @(c->kernel)] colours:@[accent_colour(), second_colour()]];
	}
	_programs.attributedText = legend(accent_colour(), NO, @"Programs", c ? percent(c->programs) : nil);
	_kernel.attributedText   = legend(second_colour(), NO, @"Kernel", c ? percent(c->kernel) : nil);
	_idle.attributedText     = legend(quiet_colour(), YES, @"Idle", c ? percent(MAX(1 - c->busy, 0)) : nil);
	int waiting = 0;
	for (int i = 0; i < STATUS_CORES; i++) {
		const BOOL there = i < s->cores;
		_coreLoads[i].text = there && c ? percent(c->share[i]) : @"–";
		_coreRuns[i].text  = there ? [NSString stringWithFormat:@"now: %s", s->runs[i]] : @" ";
		waiting += there ? s->waiting[i] : 0;
	}
	_switches.text   = c ? count(c->switches) : @"–";
	_calls.text      = c ? count(c->calls) : @"–";
	_interrupts.text = c ? count(c->interrupts) : @"–";
	fill(_counts, @[
		@[@"Threads that wait for a core", [NSString stringWithFormat:@"%d", waiting]],
		@[@"Load average, 1, 5 and 15 min", [NSString stringWithFormat:@"%.2f  %.2f  %.2f",
		                                      s->loadavg[0], s->loadavg[1], s->loadavg[2]]],
	]);
	[self showThreads:s changed:c];
}

/* First programs, then the kernel's threads, then those that stand for an idle core. */
static int rank(const struct status_thread *t)
{
	return t->idle ? 2 : t->kernel ? 1 : 0;
}

/* The same threads as ps shows; of each kind the busiest first. */
- (void)showThreads:(const struct status *)s changed:(const struct status_change *)c
{
	struct { struct status_thread t; double share; } list[STATUS_THREADS], x;
	int n = 0, kernel = 0, of[3] = { 0, 0, 0 };
	for (int i = 0; i < s->threads && i < STATUS_THREADS; i++) {
		x.t = s->thread[i];
		x.share = c ? c->thread[i] : 0;
		kernel += x.t.kernel;
		of[rank(&x.t)]++;
		int at = n++;
		for (; at && (rank(&list[at - 1].t) > rank(&x.t)
		           || (rank(&list[at - 1].t) == rank(&x.t) && list[at - 1].share < x.share)); at--)
			list[at] = list[at - 1];
		list[at] = x;
	}
	_count.text = [NSString stringWithFormat:@"%d, of these %d of the kernel", n, kernel];
	NSArray<NSString *> *names = @[@"Programs", @"Of the kernel", @"For an idle core"];
	for (int kind = 0, from = 0; kind < 3; from += of[kind++]) {
		_groups[kind].text = [NSString stringWithFormat:@"%@, %d", names[kind], of[kind]];
		_groupParts[kind].hidden = !of[kind];
		NSMutableArray<NSArray<NSString *> *> *rows = [NSMutableArray array];
		for (int i = from; i < from + of[kind]; i++) {
			const struct status_thread *t = &list[i].t;
			NSString *who = [NSString stringWithFormat:@"%d  %s", t->tid, t->name];
			if (t->idle) {
				[rows addObject:@[who, @"when a core is idle", @"", @""]];
				continue;
			}
			[rows addObject:@[who,
				list[i].share >= 0.005 ? percent(list[i].share)
					: !strcmp(t->state, "BLOCK") ? @"waits"
					: !strcmp(t->state, "STOP")  ? @"stopped" : @"ready",
				[NSString stringWithFormat:@"%d", t->priority], used(t->seconds)]];
		}
		if (kind == 2) {		/* these do nothing that a column could say */
			NSMutableArray<NSArray<NSString *> *> *two = [NSMutableArray array];
			for (NSArray<NSString *> *row in rows) [two addObject:@[row[0], row[1]]];
			fill(_rows[kind], two);
			for (NSUInteger i = 0; i < two.count; i++)
				((DashboardRow *)_rows[kind].arrangedSubviews[i]).left.textColor = quiet_colour();
			continue;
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
	_programs.attributedText = legend(accent_colour(), NO, @"Programs", nil);
	_kernel.attributedText   = legend(second_colour(), NO, @"Kernel", nil);
	_idle.attributedText     = legend(quiet_colour(), YES, @"Idle", nil);
	[_who show:@[] colours:@[]];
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
