/*
 * ios/app/Dashboard.m -- how kappara is: model, processor, memory, disk, threads, power
 */
#import "Dashboard.h"
#import "Charts.h"

/* One line, smaller letters if it must be.  A label with several lines wants another width after each
 * change of its width, and two of them beside each other may never agree. */
static UILabel *label(CGFloat size, UIFontWeight weight, UIColor *colour)
{
	UILabel *l = [UILabel new];
	l.font = [UIFont monospacedDigitSystemFontOfSize:size weight:weight];
	l.textColor = colour;
	l.adjustsFontSizeToFitWidth = YES;
	l.minimumScaleFactor = 0.6;
	return l;
}

static UIStackView *stack(UILayoutConstraintAxis axis, CGFloat spacing, NSArray<UIView *> *views)
{
	UIStackView *s = [[UIStackView alloc] initWithArrangedSubviews:views];
	s.axis    = axis;
	s.spacing = spacing;
	return s;
}

static UIStackView *across(NSArray<UIView *> *v) { return stack(UILayoutConstraintAxisHorizontal, 12, v); }
static UIStackView *down(CGFloat spacing, NSArray<UIView *> *v) { return stack(UILayoutConstraintAxisVertical, spacing, v); }

/* A title on the left and a value on the right. */
static UIStackView *line(UILabel *left, UILabel *right)
{
	right.textAlignment = NSTextAlignmentRight;
	[right setContentHuggingPriority:UILayoutPriorityRequired
	                         forAxis:UILayoutConstraintAxisHorizontal];
	[right setContentCompressionResistancePriority:UILayoutPriorityRequired
	                                       forAxis:UILayoutConstraintAxisHorizontal];
	UIStackView *s = across(@[left, right]);
	s.alignment = UIStackViewAlignmentFirstBaseline;
	return s;
}

static UIView *card(NSArray<UIView *> *views)
{
	UIStackView *s = down(12, views);
	s.layoutMarginsRelativeArrangement = YES;
	s.directionalLayoutMargins = NSDirectionalEdgeInsetsMake(16, 16, 16, 16);
	s.backgroundColor = card_colour();
	s.layer.cornerRadius = 14;
	return s;
}

static UILabel *title(NSString *text)
{
	UILabel *l = label(15, UIFontWeightSemibold, text_colour());
	l.text = text;
	l.accessibilityTraits = UIAccessibilityTraitHeader;
	return l;
}

static NSString *size(long kb)
{
	if (kb < 1024) return [NSString stringWithFormat:@"%ld KB", kb];
	return [NSString stringWithFormat:kb < 10240 ? @"%.1f MB" : @"%.0f MB", kb / 1024.0];
}

@implementation Dashboard {
	Machine       *_machine;
	ModelDownload *_model;			/* nil: it is here */
	NSTimer       *_timer;
	BOOL           _asked;			/* and no answer yet */

	UILabel       *_on;
	UILabel       *_modelState, *_reads, *_writes, *_modelText;
	UIView        *_speeds;
	UIButton      *_fetch;
	UILabel       *_load, *_ram, *_home;
	LoadView      *_chart;
	NSArray<MeterView *> *_cores;
	NSArray<UILabel *>   *_coreLoads;
	MeterView     *_ramMeter, *_homeMeter;
	UILabel       *_count;
	UIStackView   *_rows;
	UIButton      *_restart, *_power;

	struct status  _before;			/* to see what changed since */
	NSTimeInterval _beforeAt;
	BOOL           _haveBefore;
	int            _answers;
}

- (instancetype)initWithMachine:(Machine *)machine model:(ModelDownload *)model
{
	self = [super initWithNibName:nil bundle:nil];
	if (!self) return nil;
	_machine = machine;
	_model   = model;
	return self;
}

- (UIButton *)button:(NSString *)text does:(SEL)what colour:(UIColor *)colour
{
	UIButtonConfiguration *look = UIButtonConfiguration.grayButtonConfiguration;
	look.title = text;
	look.baseForegroundColor = colour;
	look.baseBackgroundColor = line_colour();
	look.contentInsets = NSDirectionalEdgeInsetsMake(13, 12, 13, 12);
	UIButton *b = [UIButton buttonWithConfiguration:look primaryAction:nil];
	[b addTarget:self action:what forControlEvents:UIControlEventTouchUpInside];
	return b;
}

static void name_button(UIButton *b, NSString *text)
{
	UIButtonConfiguration *look = b.configuration;
	if ([look.title isEqualToString:text]) return;
	look.title = text;
	b.configuration = look;
}

/* ---- the parts ----------------------------------------------------- */

- (UIView *)head
{
	UILabel *name = label(28, UIFontWeightBold, text_colour());
	name.text = @"kappara";
	_on = label(15, UIFontWeightRegular, quiet_colour());
	UIButton *done = [UIButton buttonWithType:UIButtonTypeSystem];
	[done setTitle:@"Done" forState:UIControlStateNormal];
	done.titleLabel.font = [UIFont systemFontOfSize:17 weight:UIFontWeightSemibold];
	[done addTarget:self action:@selector(done) forControlEvents:UIControlEventTouchUpInside];
	[done setContentHuggingPriority:UILayoutPriorityRequired
	                        forAxis:UILayoutConstraintAxisHorizontal];
	UIStackView *s = across(@[down(2, @[name, _on]), done]);
	s.alignment = UIStackViewAlignmentCenter;
	return s;
}

static UIView *tile(NSString *what, UILabel *value)
{
	UILabel *l = label(13, UIFontWeightRegular, quiet_colour());
	l.text = what;
	return down(2, @[l, value]);
}

- (UIView *)modelCard
{
	_modelState = label(15, UIFontWeightRegular, quiet_colour());
	_reads  = label(26, UIFontWeightSemibold, text_colour());
	_writes = label(26, UIFontWeightSemibold, text_colour());
	UIStackView *speeds = across(@[tile(@"Reads, tokens a second", _reads),
	                               tile(@"Writes, tokens a second", _writes)]);
	speeds.distribution = UIStackViewDistributionFillEqually;
	_speeds = speeds;
	_modelText = label(13, UIFontWeightRegular, quiet_colour());
	_modelText.adjustsFontSizeToFitWidth = NO;
	_modelText.numberOfLines = 0;		/* it has the whole width of the card */
	_fetch = [self button:@"" does:@selector(fetchPressed) colour:text_colour()];
	return card(@[line(title(@"Language model"), _modelState), _speeds, _modelText, _fetch]);
}

- (UIView *)processorCard
{
	_load  = label(26, UIFontWeightSemibold, text_colour());
	_chart = [[LoadView alloc] initWithFrame:CGRectZero];
	[_chart.heightAnchor constraintEqualToConstant:118].active = YES;
	_chart.isAccessibilityElement = YES;
	NSMutableArray *cores = [NSMutableArray array], *loads = [NSMutableArray array];
	NSMutableArray<UIView *> *views = [NSMutableArray array];
	for (int i = 0; i < STATUS_CORES; i++) {
		MeterView *m = [[MeterView alloc] initWithFrame:CGRectZero];
		UILabel *l = label(12, UIFontWeightRegular, quiet_colour());
		[cores addObject:m];
		[loads addObject:l];
		[views addObject:down(6, @[m, l])];
	}
	_cores     = cores;
	_coreLoads = loads;
	UIStackView *all = across(views);
	all.distribution = UIStackViewDistributionFillEqually;
	return card(@[line(title(@"Processor"), _load), _chart, all]);
}

- (UIView *)spaceCard
{
	_ram       = label(15, UIFontWeightRegular, quiet_colour());
	_home      = label(15, UIFontWeightRegular, quiet_colour());
	_ramMeter  = [[MeterView alloc] initWithFrame:CGRectZero];
	_homeMeter = [[MeterView alloc] initWithFrame:CGRectZero];
	UIStackView *s = down(8, @[line(title(@"Memory"), _ram), _ramMeter,
	                           line(title(@"Your files, /home"), _home), _homeMeter]);
	[s setCustomSpacing:18 afterView:_ramMeter];
	return card(@[s]);
}

- (UIView *)threadsCard
{
	_count = label(15, UIFontWeightRegular, quiet_colour());
	_rows  = down(8, @[]);
	return card(@[line(title(@"Threads"), _count), _rows]);
}

- (void)viewDidLoad
{
	[super viewDidLoad];
	self.view.backgroundColor = page_colour();
	self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
	_restart = [self button:@"Restart" does:@selector(restartPressed) colour:text_colour()];
	_power   = [self button:@"Switch off" does:@selector(powerPressed) colour:text_colour()];
	UIStackView *buttons = across(@[_restart, _power]);
	buttons.distribution = UIStackViewDistributionFillEqually;

	UIStackView *all = down(12, @[self.head, self.modelCard, self.processorCard,
	                              self.spaceCard, self.threadsCard, buttons]);
	[all setCustomSpacing:18 afterView:all.arrangedSubviews[0]];
	UIScrollView *scroll = [UIScrollView new];
	scroll.alwaysBounceVertical = YES;
	all.translatesAutoresizingMaskIntoConstraints    = NO;
	scroll.translatesAutoresizingMaskIntoConstraints = NO;
	[scroll addSubview:all];
	[self.view addSubview:scroll];
	UILayoutGuide *safe = self.view.safeAreaLayoutGuide, *inside = scroll.contentLayoutGuide;
	NSLayoutConstraint *wide = [all.widthAnchor constraintEqualToAnchor:safe.widthAnchor
	                                                           constant:-32];
	/* A phone held sideways: not all of it.  But nothing else may make it narrower. */
	wide.priority = UILayoutPriorityRequired - 1;
	[NSLayoutConstraint activateConstraints:@[
		[scroll.topAnchor constraintEqualToAnchor:self.view.topAnchor],
		[scroll.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
		[scroll.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
		[scroll.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
		[inside.widthAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.widthAnchor],
		[all.topAnchor constraintEqualToAnchor:inside.topAnchor constant:20],
		[all.bottomAnchor constraintEqualToAnchor:inside.bottomAnchor constant:-24],
		[all.centerXAnchor constraintEqualToAnchor:inside.centerXAnchor],
		[all.widthAnchor constraintLessThanOrEqualToConstant:560],
		wide,
	]];
	[self showNothing];
	[self showModel];
}

/* ---- once a second -------------------------------------------------- */

- (void)viewWillAppear:(BOOL)animated
{
	[super viewWillAppear:animated];
	__weak Dashboard *me = self;
	_haveBefore = NO;
	_timer = [NSTimer scheduledTimerWithTimeInterval:1 repeats:YES
	                                           block:^(NSTimer *t) { (void)t; [me look]; }];
	[self look];
}

- (void)viewDidDisappear:(BOOL)animated
{
	[super viewDidDisappear:animated];
	[_timer invalidate];
	_timer = nil;
}

- (void)look
{
	[self showModel];
	name_button(_power, _machine.isOn ? @"Switch off" : @"Switch on");
	_restart.enabled = _machine.isOn;
	const long on = (long)_machine.onFor;
	NSString *state = !_machine.isOn ? @"Switched off"
	         : on < 60   ? [NSString stringWithFormat:@"On for %ld s", on]
	         : on < 3600 ? [NSString stringWithFormat:@"On for %ld min", on / 60]
	         : [NSString stringWithFormat:@"On for %ld h %ld min", on / 3600, on / 60 % 60];
	NSDictionary *app = NSBundle.mainBundle.infoDictionary;
	_on.text = [NSString stringWithFormat:@"%@.  Version %@ (%@)", state,
	            app[@"CFBundleShortVersionString"], app[@"CFBundleVersion"]];
	if (!_machine.isOn) [self showNothing];
	if (!_machine.isOn || _asked) return;
	_asked = YES;
	__weak Dashboard *me = self;
	[_machine status:^(BOOL ok, struct status s) { [me got:s ok:ok]; }];
}

- (void)got:(struct status)s ok:(BOOL)ok
{
	_asked = NO;
	if (!ok) {
		_haveBefore = NO;
		return;
	}
	const NSTimeInterval now = NSProcessInfo.processInfo.systemUptime, took = now - _beforeAt;
	/* After a restart its clocks begin again. */
	if (_haveBefore && s.busy[0] < _before.busy[0]) _haveBefore = NO;
	if (_haveBefore && took > 0.2) [self showLoad:s during:took];
	[self showSpace:s];
	[self showThreads:s during:_haveBefore && took > 0.2 ? took : 0];
	_before     = s;
	_beforeAt   = now;
	_haveBefore = YES;
	if (++_answers == 3)			/* for tools/test-app.sh */
		fprintf(stderr, "\ndashboard: %d cores, %d threads, %ld of %ld KB, /home %ld of %ld KB\n",
		        s.cores, s.threads, s.ram_kb - s.ram_free_kb, s.ram_kb,
		        s.home_kb - s.home_free_kb, s.home_kb);
}

- (void)showNothing
{
	_load.text = _ram.text = _home.text = @"–";
	_count.text = @"";
	_ramMeter.share = _homeMeter.share = 0;
	for (int i = 0; i < STATUS_CORES; i++) {
		_cores[i].share = 0;
		_coreLoads[i].text = [NSString stringWithFormat:@"Core %d", i];
	}
	for (UIView *v in _rows.arrangedSubviews) v.hidden = YES;
	[_chart clear];
	_haveBefore = NO;
}

- (void)showLoad:(struct status)s during:(NSTimeInterval)took
{
	double all = 0;
	for (int i = 0; i < s.cores; i++) {
		const double share = MIN(MAX((s.busy[i] - _before.busy[i]) / took, 0), 1);
		all += share / s.cores;
		_cores[i].share = share;
		_coreLoads[i].text = [NSString stringWithFormat:@"Core %d: %.0f%%", i, 100 * share];
	}
	_load.text = [NSString stringWithFormat:@"%.0f%%", 100 * all];
	[_chart add:all];
	_chart.accessibilityLabel = [NSString stringWithFormat:@"Load of the processor, now %.0f percent",
	                                                       100 * all];
}

- (void)showSpace:(struct status)s
{
	const long ram = s.ram_kb - s.ram_free_kb, home = s.home_kb - s.home_free_kb;
	_ram.text  = [NSString stringWithFormat:@"%@ of %@", size(ram), size(s.ram_kb)];
	_home.text = !s.home_kb ? @"not there"
	           : [NSString stringWithFormat:@"%@ of %@%@", size(home), size(s.home_kb),
	              home > s.home_kb * 0.9 ? @", almost full" : @""];
	_ramMeter.share  = (double)ram / s.ram_kb;
	_homeMeter.share = s.home_kb ? (double)home / s.home_kb : 0;
}

/* First programs, then the kernel's threads, then those that stand for a core with nothing to do. */
static int rank(const struct status_thread *t)
{
	return t->idle ? 2 : t->kernel ? 1 : 0;
}

/* The same threads as ps shows; of each kind the busiest first. */
- (void)showThreads:(struct status)s during:(NSTimeInterval)took
{
	struct { struct status_thread t; double share; } list[STATUS_THREADS], x;
	int n = 0, kernel = 0;
	for (int i = 0; i < s.threads; i++) {
		x.t = s.thread[i];
		kernel += x.t.kernel;
		double before = took ? 0 : x.t.seconds;
		for (int k = 0; took && k < _before.threads; k++)
			if (_before.thread[k].tid == x.t.tid) before = _before.thread[k].seconds;
		x.share = took ? MAX(x.t.seconds - before, 0) / took : 0;
		int at = n++;
		for (; at && (rank(&list[at - 1].t) > rank(&x.t)
		           || (rank(&list[at - 1].t) == rank(&x.t) && list[at - 1].share < x.share)); at--)
			list[at] = list[at - 1];
		list[at] = x;
	}
	_count.text = [NSString stringWithFormat:@"%d, of these %d of the kernel", n, kernel];
	while ((int)_rows.arrangedSubviews.count < n)
		[_rows addArrangedSubview:line(label(15, UIFontWeightRegular, text_colour()),
		                               label(15, UIFontWeightRegular, quiet_colour()))];
	for (int i = 0; i < (int)_rows.arrangedSubviews.count; i++) {
		UIStackView *row = (UIStackView *)_rows.arrangedSubviews[i];
		row.hidden = i >= n;
		if (i >= n) continue;
		UILabel *name = (UILabel *)row.arrangedSubviews[0];
		UILabel *does = (UILabel *)row.arrangedSubviews[1];
		name.text = [NSString stringWithFormat:@"%d  %s", list[i].t.tid, list[i].t.name];
		name.textColor = list[i].t.kernel ? quiet_colour() : text_colour();
		does.text = list[i].t.idle ? @"when nothing runs" : list[i].share >= 0.005
		          ? [NSString stringWithFormat:@"%.0f%%", 100 * list[i].share]
		          : strcmp(list[i].t.state, "BLOCK") ? @"ready" : @"waits";
	}
}

/* ---- the model ------------------------------------------------------ */

static void show_speed(UILabel *l, double speed)
{
	l.text = speed > 0 ? [NSString stringWithFormat:speed < 10 ? @"%.1f" : @"%.0f", speed] : @"–";
}

- (void)showModel
{
	double reads, writes;
	const BOOL works = [_machine modelReads:&reads writes:&writes];
	show_speed(_reads, reads);
	show_speed(_writes, writes);
	const BOOL here = _machine.hasModel;
	_speeds.hidden = !here;
	_fetch.hidden  = here || !_model;
	_modelState.text = !here ? @"Not there" : !_machine.isOn ? @"Off" : works ? @"Works" : @"Ready";
	if (here) {
		_modelText.text = reads > 0
			? @"SmolLM2, 1.7 billion weights.  A token is a short word or a part of one."
			: @"SmolLM2, 1.7 billion weights.  Ask tellme something to see its speed.";
		return;
	}
	const long have = (long)(_model.have / 1000000), all = (long)(_model.size / 1000000);
	_modelText.text = @"Without it tellme only finds texts and does not answer in its own words.";
	switch (_model.state) {
	case ModelMissing:
		name_button(_fetch, @"Get it: 0.9 GB, over Wi-Fi");
		break;
	case ModelComing:
		name_button(_fetch, [NSString stringWithFormat:@"%ld of %ld MB.  Tap to stop", have, all]);
		break;
	case ModelChecking:
		name_button(_fetch, @"Checking...");
		break;
	case ModelHere:
		_modelText.text = @"It is here.  kappara sees it after a restart.";
		name_button(_fetch, @"Restart now");
		break;
	case ModelFailed:
		_modelText.text = _model.problem;
		name_button(_fetch, @"Try again");
		break;
	}
}

- (void)fetchPressed
{
	if (_model.state == ModelHere) [_machine restart];
	else if (_model.state == ModelComing) [_model stop];
	else if (_model.state != ModelChecking) [_model start];
	[self showModel];
}

/* ---- power ----------------------------------------------------------- */

- (void)done { [self dismissViewControllerAnimated:YES completion:nil]; }

- (void)sure:(NSString *)question button:(NSString *)button from:(UIView *)from then:(void (^)(void))then
{
	UIAlertController *a = [UIAlertController
		alertControllerWithTitle:question
		                 message:@"Programs that run now end.  Your files stay."
		          preferredStyle:UIAlertControllerStyleActionSheet];
	[a addAction:[UIAlertAction actionWithTitle:button style:UIAlertActionStyleDestructive
	                                    handler:^(UIAlertAction *x) { (void)x; then(); }]];
	[a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
	a.popoverPresentationController.sourceView = from;
	[self presentViewController:a animated:YES completion:nil];
}

- (void)restartPressed
{
	Machine *machine = _machine;
	[self sure:@"Restart kappara?" button:@"Restart" from:_restart then:^{ [machine restart]; }];
}

- (void)powerPressed
{
	Machine *machine = _machine;
	if (!machine.isOn) [machine restart];
	else [self sure:@"Switch kappara off?" button:@"Switch off" from:_power
	           then:^{ [machine switchOff]; }];
}

@end
