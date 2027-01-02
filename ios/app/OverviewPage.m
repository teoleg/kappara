/*
 * ios/app/OverviewPage.m -- the first screen of the dashboard: a little of everything
 *
 * Each card is the short form of another screen, and a tap on it leads there.
 */
#import "Pages.h"
#import "Charts.h"
#import "Parts.h"

@implementation OverviewPage {
	UILabel   *_modelState, *_reads, *_writes, *_modelText;
	UIView    *_speeds;
	UILabel   *_load;
	LoadView  *_chart;
	NSArray<MeterView *> *_cores;
	NSArray<UILabel *>   *_coreLoads;
	UILabel   *_ram, *_diskCount;
	MeterView *_ramMeter;
	NSArray<DiskLine *>  *_disks;		/* for each that there may be; what is not there is hidden */
	UILabel   *_netState, *_received, *_sent;
	UILabel   *_threads, *_threadText, *_services, *_serviceText;
}

- (NSString *)name    { return @"Overview"; }
- (NSString *)symbol  { return @"square.grid.2x2.fill"; }
- (NSString *)heading { return @"kappara"; }

- (UIView *)leads:(UIView *)from to:(int)page view:(int)view
{
	from.tag = page * 10 + view;
	[from addGestureRecognizer:[[UITapGestureRecognizer alloc] initWithTarget:self
	                                                                   action:@selector(tapped:)]];
	return from;
}

- (void)tapped:(UITapGestureRecognizer *)tap
{
	const NSInteger to = tap.view.tag;
	if (self.go) self.go((int)(to / 10), (int)(to % 10));
}

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	_modelState = label(15, UIFontWeightRegular, quiet_colour());
	_reads      = label(26, UIFontWeightSemibold, text_colour());
	_writes     = label(26, UIFontWeightSemibold, text_colour());
	_speeds     = hideable(tiles(@[tile(@"Reads, tokens a second", _reads),
	                               tile(@"Writes, tokens a second", _writes)]));
	_modelText  = note(@"Without it tellme cannot answer.  The manual is there all the same: man.");
	UIView *model = [self leads:card(@[line_to(title(@"Language model"), _modelState), _speeds, _modelText])
	                         to:PAGE_MODEL view:0];

	_load  = label(26, UIFontWeightSemibold, text_colour());
	_chart = [[LoadView alloc] initWithFrame:CGRectZero];
	_chart.plain = YES;
	[_chart.heightAnchor constraintEqualToConstant:46 * screen_scale()].active = YES;
	_chart.isAccessibilityElement = YES;
	NSMutableArray<MeterView *> *cores = [NSMutableArray array];
	NSMutableArray<UILabel *> *loads = [NSMutableArray array];
	NSMutableArray<UIView *> *bars = [NSMutableArray array];
	for (int i = 0; i < STATUS_CORES; i++) {
		MeterView *m = [[MeterView alloc] initWithFrame:CGRectZero];
		UILabel *l = label(12, UIFontWeightRegular, quiet_colour());
		[cores addObject:m];
		[loads addObject:l];
		[bars addObject:down(6, @[m, l])];
	}
	_cores     = cores;
	_coreLoads = loads;
	UIView *processor = [self leads:card(@[line_to(title(@"Processor"), _load), _chart, tiles(bars)])
	                             to:PAGE_PROCESSOR view:0];

	_ram      = label(15, UIFontWeightRegular, quiet_colour());
	_ramMeter = [[MeterView alloc] initWithFrame:CGRectZero];
	UIView *memory = [self leads:card(@[down(8, @[line_to(title(@"Memory"), _ram), _ramMeter])])
	                          to:PAGE_MEMORY view:0];

	_diskCount = label(15, UIFontWeightRegular, quiet_colour());
	NSMutableArray<DiskLine *> *disks = [NSMutableArray array];
	NSMutableArray<UIView *> *lines = [NSMutableArray arrayWithObject:line_to(title(@"Files"), _diskCount)];
	for (int i = 0; i < STATUS_DISKS; i++) {
		DiskLine *d = [[DiskLine alloc] initWithName:label(15, UIFontWeightRegular, text_colour())];
		[disks addObject:d];
		[lines addObject:d.view];
	}
	_disks = disks;
	UIView *files = [self leads:card(lines) to:PAGE_FILES view:0];

	_netState = label(15, UIFontWeightRegular, quiet_colour());
	_received = label(22, UIFontWeightSemibold, text_colour());
	_sent     = label(22, UIFontWeightSemibold, text_colour());
	UIView *network = [self leads:card(@[line_to(title(@"Network"), _netState),
	                                     tiles(@[tile_of(@"In now, a second", accent_colour(), _received),
	                                             tile_of(@"Out now, a second", second_colour(), _sent)]),
	                                     note(@"All interfaces together")])
	                           to:PAGE_NETWORK view:0];

	/* Two small ones beside each other.  Their second lines are single lines: see words(). */
	_threads     = label(26, UIFontWeightSemibold, text_colour());
	_threadText  = label(13, UIFontWeightRegular, quiet_colour());
	_services    = label(26, UIFontWeightSemibold, text_colour());
	_serviceText = label(13, UIFontWeightRegular, quiet_colour());
	UIView *threads  = [self leads:small_card(@[line_to(title(@"Threads"), _threads), _threadText])
	                            to:PAGE_PROCESSOR view:1];
	UIView *services = [self leads:small_card(@[line_to(title(@"Services"), _services), _serviceText])
	                            to:PAGE_NETWORK view:1];
	UIView *privacy = card(@[title(@"Your privacy"),
	                         note([NSString stringWithFormat:
	                               @"kappara collects nothing about you.  What you type, your files and the "
	                                "answers of the model stay on this %@, unless you send them away "
	                                "yourself.", UIDevice.currentDevice.model]),
	                         button(@"Open the privacy page", self, @selector(privacyPressed))]);
	[self showNothing];
	return @[model, processor, memory, files, network, tiles(@[threads, services]), privacy];
}

/* Apple wants the link in the app too, not only in the App Store. */
- (void)privacyPressed
{
	NSURL *page = [NSURL URLWithString:@"https://github.com/teoleg/kappara/blob/main/docs/PRIVACY.md"];
	[UIApplication.sharedApplication openURL:page options:@{} completionHandler:nil];
}

- (void)keep:(const struct status *)s changed:(const struct status_change *)c
{
	if (c) [_chart add:c->busy];
}

- (void)show:(const struct status *)s changed:(const struct status_change *)c
{
	for (int i = 0; i < STATUS_CORES; i++) {
		const BOOL known = c && i < s->cores;
		_cores[i].share = known ? c->share[i] : 0;
		_coreLoads[i].text = known ? [NSString stringWithFormat:@"Core %d: %.0f%%", i, 100 * c->share[i]]
		                           : [NSString stringWithFormat:@"Core %d", i];
	}
	_load.text = c ? [NSString stringWithFormat:@"%.0f%%", 100 * c->busy] : @"–";
	if (c)
		_chart.accessibilityLabel = [NSString stringWithFormat:@"Load of the processor in the last minute, "
		                             "now %.0f percent", 100 * c->busy];

	const long ram = s->ram_kb - s->ram_free_kb;
	_ram.text = [NSString stringWithFormat:@"%@ of %@", size(ram), size(s->ram_kb)];
	_ramMeter.share = s->ram_kb ? (double)ram / s->ram_kb : 0;
	_diskCount.text = disks_there(s);
	for (int i = 0; i < STATUS_DISKS; i++) {
		DiskLine *d = _disks[i];
		d.view.hidden = i >= s->disks;
		if (!d.view.hidden) [d show:&s->disk[i]];
	}

	/* All interfaces together.  What kappara sends to itself is among it, so that a test
	 * like `load net` is seen here; the Network screen has each interface by itself. */
	const char *address = NULL;
	double came = 0, went = 0;
	for (int i = 0; i < s->nets; i++) {
		if (strncmp(s->net[i].name, "lo", 2) && s->net[i].ip[0] && !address) address = s->net[i].ip;
		came += c ? c->in[i] : 0;
		went += c ? c->out[i] : 0;
	}
	_netState.text = address ? [NSString stringWithFormat:@"Up, %s", address] : @"No address yet";
	_received.text = c ? bytes(came) : @"–";
	_sent.text     = c ? bytes(went) : @"–";

	/* The idle threads are the kernel's too, but no work: they are counted by themselves, here and
	 * on the screen of the threads. */
	int kernel = 0, idle = 0, connected = 0;
	for (int i = 0; i < s->threads; i++) {
		idle   += s->thread[i].idle;
		kernel += s->thread[i].kernel && !s->thread[i].idle;
	}
	_threads.text    = [NSString stringWithFormat:@"%d", s->threads];
	_threadText.text = [NSString stringWithFormat:@"%d of the kernel, %d idle", kernel, idle];
	for (int i = 0; i < s->ports; i++) connected += s->connected[i];
	_services.text    = [NSString stringWithFormat:@"%d", s->ports];
	_serviceText.text = !connected ? @"no connection now" : connected == 1 ? @"1 connection now"
	                  : [NSString stringWithFormat:@"%d connections now", connected];
}

- (void)showNothing
{
	_load.text = _ram.text = _diskCount.text = _netState.text = _received.text = _sent.text = @"–";
	_threads.text = _services.text = @"–";
	_threadText.text = _serviceText.text = @" ";
	_ramMeter.share = 0;
	for (DiskLine *d in _disks) d.view.hidden = YES;
	for (int i = 0; i < STATUS_CORES; i++) {
		_cores[i].share = 0;
		_coreLoads[i].text = [NSString stringWithFormat:@"Core %d", i];
	}
	[_chart clear];
}

static void show_speed(UILabel *l, double speed)
{
	l.text = speed > 0 ? [NSString stringWithFormat:speed < 10 ? @"%.1f" : @"%.0f", speed] : @"–";
}

/* The model is computed outside kappara, so the app knows this without asking it. */
- (void)tick
{
	Machine *machine = self.machine;
	const struct model_now now = machine.model;
	const BOOL here = machine.hasModel;
	show_speed(_reads, now.reads);
	show_speed(_writes, now.writes);
	_speeds.hidden    = !here;
	_modelText.hidden = here;
	_modelState.text  = !here ? @"Not there" : !machine.isOn ? @"Off" : now.does == ModelReads ? @"Reads"
	                  : now.does == ModelWrites ? @"Writes" : @"Ready";

	const long on = (long)machine.onFor;
	NSString *state = !machine.isOn ? @"Switched off"
	         : on < 60   ? [NSString stringWithFormat:@"On for %ld s", on]
	         : on < 3600 ? [NSString stringWithFormat:@"On for %ld min", on / 60]
	         : [NSString stringWithFormat:@"On for %ld h %ld min", on / 3600, on / 60 % 60];
	NSDictionary<NSString *, id> *app = NSBundle.mainBundle.infoDictionary;
	self.sub = [NSString stringWithFormat:@"%@.  Version %@ (%@)", state,
	            app[@"CFBundleShortVersionString"], app[@"CFBundleVersion"]];
}

@end
