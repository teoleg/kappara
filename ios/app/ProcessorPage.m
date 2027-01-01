/*
 * ios/app/ProcessorPage.m -- the screen CPU of the dashboard: the load of the cores, and the threads
 */
#import "Pages.h"
#import "Charts.h"
#import "Parts.h"

#include <math.h>

/* The table of threads: after the name what it does now, its priority, and the time it used.  That of the
 * interrupts: how many came on each core, and the time the kernel worked on them.  That of the threads that
 * an interrupt woke: how long ago. */
#define THREAD_COLUMNS @[@60, @58, @66]
#define INTR_COLUMNS   @[@38, @28, @28, @28, @52]
#define WOKE_COLUMNS   @[@90]

@implementation ProcessorPage {
	UILabel   *_load;
	LoadView  *_chart;
	PartsView *_who;
	UILabel   *_programs, *_inCalls, *_kernel, *_inIntr, *_idle;
	NSArray<UILabel *>  *_coreLoads, *_coreRuns, *_coreIntrs;
	NSArray<LoadView *> *_coreCharts;
	UILabel   *_switches, *_calls, *_interrupts;
	UIStackView *_counts;
	UILabel   *_intrs;
	NSArray<UIView *>      *_irqParts;	/* one for each interrupt that has a handler, the rest hidden: */
	NSArray<UIStackView *> *_irqRows;	/* its number, how many came, and the time */
	NSArray<UILabel *>     *_handlers;
	NSArray<UIStackView *> *_woke;		/* the threads that it woke */
	NSArray<UIView *>      *_wokeParts;	/* hidden when there are none */

	UILabel   *_count;
	NSArray<UILabel *>     *_groups;	/* a line above each kind of thread */
	NSArray<UIView *>      *_groupParts;	/* that line with its threads: hidden when there are none */
	NSArray<UIStackView *> *_rows;		/* and its threads */
	UILabel   *_intrGroup;			/* before them all: the interrupts */
	UIStackView *_intrTimes;
	UIView    *_intrPart;
}

- (NSString *)name    { return @"CPU"; }
- (NSString *)symbol  { return @"cpu"; }
- (NSString *)heading { return @"Processor"; }
- (NSArray<NSString *> *)views { return @[@"Load", @"Threads"]; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	return view ? self.threadCards : self.loadCards;
}

/* It begins under the name of the interrupt, not under its number. */
static UIView *indented(UIView *part)
{
	UIView *room = [UIView new];
	[room.widthAnchor constraintEqualToConstant:27 * text_scale()].active = YES;
	return stack(UILayoutConstraintAxisHorizontal, 0, @[room, part]);
}

- (NSArray<UIView *> *)loadCards
{
	_load  = label(26, UIFontWeightSemibold, text_colour());
	_chart = [[LoadView alloc] initWithFrame:CGRectZero];
	[_chart.heightAnchor constraintEqualToConstant:140 * screen_scale()].active = YES;
	_chart.isAccessibilityElement = YES;
	/* The cores' time in five parts: programs, the kernel at work for them, the kernel's own
	 * threads, interrupts, and nothing. */
	UILabel *asks = label(13, UIFontWeightRegular, text_colour());
	asks.text = @"Who uses the cores now";
	_who = [[PartsView alloc] initWithFrame:CGRectZero];
	_who.showsLast = YES;		/* the interrupts: a thousandth of the time */
	[_who.heightAnchor constraintEqualToConstant:10 * screen_scale()].active = YES;
	_programs = label(13, UIFontWeightRegular, quiet_colour());
	_inCalls  = label(13, UIFontWeightRegular, quiet_colour());
	_kernel   = label(13, UIFontWeightRegular, quiet_colour());
	_inIntr   = label(13, UIFontWeightRegular, quiet_colour());
	_idle     = label(13, UIFontWeightRegular, quiet_colour());
	UIStackView *names = down(9, @[tiles(@[_programs, _inCalls]), tiles(@[_kernel, _inIntr]),
	                               tiles(@[_idle, [UIView new]])]);
	UIView *all = card(@[line(title(@"Processor"), _load), _chart, down(10, @[asks, _who, names])]);

	NSMutableArray<UILabel *> *loads = [NSMutableArray array], *runs = [NSMutableArray array];
	NSMutableArray<UILabel *> *intrs = [NSMutableArray array];
	NSMutableArray<LoadView *> *charts = [NSMutableArray array];
	NSMutableArray<UIView *> *cells = [NSMutableArray array];
	for (int i = 0; i < STATUS_CORES; i++) {
		UILabel *l = label(15, UIFontWeightRegular, quiet_colour());
		UILabel *r = label(13, UIFontWeightRegular, quiet_colour());
		UILabel *n = label(13, UIFontWeightRegular, text_colour());
		LoadView *v = [[LoadView alloc] initWithFrame:CGRectZero];
		v.plain = YES;
		[v.heightAnchor constraintEqualToConstant:44 * screen_scale()].active = YES;
		[loads addObject:l];
		[runs addObject:r];
		[intrs addObject:n];
		[charts addObject:v];
		[cells addObject:down(6, @[line(title([NSString stringWithFormat:@"Core %d", i]), l), v, line(r, n)])];
	}
	_coreLoads  = loads;
	_coreRuns   = runs;
	_coreIntrs  = intrs;
	_coreCharts = charts;
	NSMutableArray<UIView *> *pairs = [NSMutableArray array];
	for (NSUInteger i = 0; i + 1 < cells.count; i += 2) {
		UIStackView *pair = tiles(@[cells[i], cells[i + 1]]);
		pair.spacing = 16;
		[pairs addObject:pair];
	}
	UIView *cores = card(@[title(@"Cores"), down(14, pairs)]);

	/* Who interrupted them, and whom that woke (ADR-0051).  The numbers and the names are kappara's. */
	_intrs = label(15, UIFontWeightRegular, quiet_colour());
	NSMutableArray<UIView *>      *irqParts = [NSMutableArray array], *wokeParts = [NSMutableArray array];
	NSMutableArray<UIStackView *> *irqRows  = [NSMutableArray array], *woke      = [NSMutableArray array];
	NSMutableArray<UILabel *>     *handlers = [NSMutableArray array];
	for (int i = 0; i < STATUS_INTRS; i++) {
		UIView *above = rule();
		UIStackView *row = down(0, @[]), *threads = down(5, @[]);
		UILabel *handler = label(13, UIFontWeightRegular, quiet_colour());
		UIView *wokePart = hideable(indented(threads));
		UIStackView *irq = down(5, @[above, row, indented(handler), wokePart]);
		[irq setCustomSpacing:9 afterView:above];
		[irq setCustomSpacing:1 afterView:row];
		[irqRows addObject:row];
		[handlers addObject:handler];
		[woke addObject:threads];
		[wokeParts addObject:wokePart];
		[irqParts addObject:hideable(irq)];
	}
	_irqParts  = irqParts;
	_irqRows   = irqRows;
	_handlers  = handlers;
	_woke      = woke;
	_wokeParts = wokeParts;
	UIView *table = card(@[line(title(@"Interrupts, in the last second"), _intrs),
	                       table_head(INTR_COLUMNS, @[@"IRQ", @"Core 0", @"1", @"2", @"3", @"Time"]),
	                       down(9, irqParts)]);

	_switches   = label(22, UIFontWeightSemibold, text_colour());
	_calls      = label(22, UIFontWeightSemibold, text_colour());
	_interrupts = label(22, UIFontWeightSemibold, text_colour());
	_counts = down(8, @[]);
	UIView *inside = card(@[title(@"The kernel, in the last second"),
	                        tiles(@[tile(@"Thread switches", _switches), tile(@"System calls", _calls),
	                                tile(@"Interrupts", _interrupts)]),
	                        _counts]);
	[self showNothing];
	return @[all, cores, table, inside];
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
	/* An interrupt goes before every thread, whatever its priority. */
	_intrGroup = label(13, UIFontWeightSemibold, quiet_colour());
	_intrGroup.text = @"Interrupts, before every thread";
	_intrTimes = down(8, @[]);
	_intrPart  = hideable(down(8, @[rule(), _intrGroup, _intrTimes]));
	_intrPart.hidden = YES;
	[all addObject:_intrPart];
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

/* The share of the interrupts is often less than one percent: 0.3%. */
static NSString *fine(double share)
{
	return share >= 0.0005 && share < 0.01 ? [NSString stringWithFormat:@"%.1f%%", 100 * share] : percent(share);
}

/* So long the kernel worked on them in a second: 3.2 ms, 17 µs. */
static NSString *worked(double seconds)
{
	if (seconds <= 0) return @"0";
	if (seconds < 0.0001) return [NSString stringWithFormat:@"%.0f µs", 1e6 * seconds];
	return [NSString stringWithFormat:seconds < 0.1 ? @"%.1f ms" : @"%.0f ms", 1000 * seconds];
}

/* What is before the words: the flash of an interrupt. */
static NSAttributedString *flash(UIFont *font, UIColor *colour, NSString *words)
{
	NSTextAttachment *sign = [NSTextAttachment new];
	sign.image = [[UIImage systemImageNamed:@"bolt.fill"
	                      withConfiguration:[UIImageSymbolConfiguration configurationWithFont:font
	                                                                                    scale:UIImageSymbolScaleSmall]]
		imageWithTintColor:fourth_colour() renderingMode:UIImageRenderingModeAlwaysOriginal];
	NSMutableAttributedString *text = [[NSMutableAttributedString alloc]
		initWithAttributedString:[NSAttributedString attributedStringWithAttachment:sign]];
	[text appendAttributedString:[[NSAttributedString alloc] initWithString:words
		attributes:@{ NSFontAttributeName: font, NSForegroundColorAttributeName: colour }]];
	return text;
}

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
	/* Interrupts of less than half a percent are not taken off the whole numbers of the others, which are
	 * 100 together.  Their own number has a decimal then. */
	const double own = c ? c->in_intr < 0.005 ? c->busy : c->busy - c->in_intr : 0;
	_programs.attributedText = legend(accent_colour(), NO, @"Programs", c ? between(0, c->programs) : nil);
	_inCalls.attributedText  = legend(third_colour(), NO, @"System calls", c ? between(c->programs, calls) : nil);
	_kernel.attributedText   = legend(second_colour(), NO, @"Kernel threads", c ? between(calls, own) : nil);
	_inIntr.attributedText   = legend(fourth_colour(), NO, @"Interrupts", c ? c->in_intr < 0.01
	                                  ? fine(c->in_intr) : between(own, c->busy) : nil);
	_idle.attributedText     = legend(line_colour(), NO, @"Idle", c ? between(c->busy, 1) : nil);
	[_who show:c ? @[@(c->programs), @(c->in_calls), @(c->kernel), @(c->in_intr)] : @[]
	   colours:@[accent_colour(), third_colour(), second_colour(), fourth_colour()]];
}

/* A number and a name.  A short number gets room before it, a figure space as wide as a digit, so that the names
 * under each other begin at one place. */
static NSString *numbered(NSUInteger digits, int number, const char *name)
{
	NSString *n = [NSString stringWithFormat:@"%d", number];
	while (n.length < digits) n = [@"\u2007" stringByAppendingString:n];
	return [NSString stringWithFormat:@"%@  %s", n, name];
}

/* How long ago an interrupt woke a thread. */
static NSString *when(double ago)
{
	if (ago < 1)    return @"now";
	if (ago < 60)   return [NSString stringWithFormat:@"%d s ago", (int)ago];
	if (ago < 3600) return [NSString stringWithFormat:@"%d min ago", (int)(ago / 60)];
	return [NSString stringWithFormat:@"%d h ago", (int)(ago / 3600)];
}

/* The threads that an interrupt woke, as kappara lists them: the newest first. */
static void show_woke(UIStackView *rows, const struct status_intr *irq)
{
	NSMutableArray<NSArray<NSString *> *> *texts = [NSMutableArray array];
	NSUInteger digits = 2;
	for (int i = 0; i < irq->wokes; i++) {
		const NSUInteger wide = @(irq->woke[i].tid).stringValue.length;
		if (wide > digits) digits = wide;
	}
	for (int i = 0; i < irq->wokes; i++)
		[texts addObject:@[numbered(digits, irq->woke[i].tid, irq->woke[i].name), when(irq->woke[i].ago)]];
	fill_table(rows, WOKE_COLUMNS, texts);
	for (NSUInteger i = 0; i < texts.count; i++) {
		UIColor *colour = irq->woke[i].ago < 1 ? text_colour() : quiet_colour();
		UILabel *who = cell(rows, i, 0);
		NSMutableAttributedString *text = [[NSMutableAttributedString alloc]
			initWithString:texts[i][0]
			    attributes:@{ NSFontAttributeName: who.font, NSForegroundColorAttributeName: colour }];
		[text addAttribute:NSForegroundColorAttributeName value:quiet_colour() range:NSMakeRange(0, digits)];
		who.attributedText = text;
		cell(rows, i, 1).textColor = colour;
	}
}

/* Each interrupt that has a handler, in the order of /proc/intr: how many came in the last second on each core,
 * and how long the kernel worked on them; the handler; and whom it woke. */
- (void)showIrqs:(const struct status *)s changed:(const struct status_change *)c
{
	for (NSUInteger n = 0; n < STATUS_INTRS; n++) {
		const BOOL there = n < (NSUInteger)s->irqs;
		_irqParts[n].hidden = !there;
		if (!there) continue;
		const int i = s->irq[n];
		const struct status_intr *irq = &s->intr[i];
		NSMutableArray<NSString *> *row = [NSMutableArray arrayWithObject:numbered(2, irq->irq, irq->name)];
		for (int k = 0; k < STATUS_CORES; k++) [row addObject:c ? count(c->came[i][k]) : @"–"];
		[row addObject:c ? worked(c->intr[i]) : @"–"];
		fill_table(_irqRows[n], INTR_COLUMNS, @[row]);
		cell(_irqRows[n], 0, 0).font = [UIFont monospacedDigitSystemFontOfSize:15 * text_scale()
		                                                                weight:UIFontWeightSemibold];
		for (NSUInteger k = 1; k <= STATUS_CORES; k++)
			cell(_irqRows[n], 0, k).textColor = [row[k] isEqual:@"0"] ? quiet_colour() : text_colour();
		_handlers[n].text = [NSString stringWithFormat:irq->wokes ? @"%s woke" : @"%s", irq->handler];
		show_woke(_woke[n], irq);
		_wokeParts[n].hidden = !irq->wokes;
	}
}

/* How many interrupts came on each core in the last second, and how long the kernel worked on them; in the other
 * view also how long since kappara started. */
- (void)showInterrupts:(const struct status *)s changed:(const struct status_change *)c
{
	double on[STATUS_CORES] = { 0 }, all = 0;
	NSMutableArray<NSArray<NSString *> *> *times = [NSMutableArray array];
	for (int i = 0; i < s->intrs; i++) {
		for (int k = 0; c && k < STATUS_CORES; k++) on[k] += c->came[i][k];
		[times addObject:@[@(s->intr[i].name), c ? fine(c->intr[i]) : @"–", @"–", used(s->intr[i].seconds)]];
	}
	fill_table(_intrTimes, THREAD_COLUMNS, times);
	for (NSUInteger i = 0; i < times.count; i++) {
		UILabel *who = cell(_intrTimes, i, 0);
		who.attributedText = flash(who.font, text_colour(), [@"  " stringByAppendingString:times[i][0]]);
		who.accessibilityLabel = times[i][0];
		cell(_intrTimes, i, 1).textColor = c && c->intr[i] >= 0.0005 ? text_colour() : quiet_colour();
	}
	[self showIrqs:s changed:c];
	_intrPart.hidden = !s->intrs;
	for (int k = 0; k < STATUS_CORES; k++) {
		all += on[k];
		const BOOL there = c && k < s->cores;
		_coreIntrs[k].attributedText = there ? flash(_coreIntrs[k].font, text_colour(),
		                                             [@" " stringByAppendingString:count(on[k])]) : nil;
		_coreIntrs[k].accessibilityLabel = there ? [count(on[k]) stringByAppendingString:@" interrupts"] : nil;
	}
	_intrs.text = c ? count(all) : @"–";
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
	[self showInterrupts:s changed:c];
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
	_intrPart.hidden = YES;
	_intrs.text = @"–";
	for (UIView *part in _irqParts) part.hidden = YES;
	for (UILabel *l in _coreIntrs) l.attributedText = nil;
}

@end
