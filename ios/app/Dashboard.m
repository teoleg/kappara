/*
 * ios/app/Dashboard.m -- how kappara is: model and its answers, processor, this iPhone's chip, memory,
 * network, services, threads, power
 */
#import "Dashboard.h"
#import "Charts.h"
#import "MemoryTest.h"

#include <sys/sysctl.h>
#include <sys/utsname.h>

/* One line, smaller letters if it must be.  A label with several lines wants another width after each
 * change of its width, and two of them beside each other may never agree. */
static UILabel *label(CGFloat size, UIFontWeight weight, UIColor *colour)
{
	UILabel *l = [UILabel new];
	l.font = [UIFont monospacedDigitSystemFontOfSize:size * text_scale() weight:weight];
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

/* Rows of two texts, as many as there are now. */
static void fill(UIStackView *rows, NSArray<NSArray<NSString *> *> *texts)
{
	while (rows.arrangedSubviews.count < texts.count)
		[rows addArrangedSubview:line(label(15, UIFontWeightRegular, text_colour()),
		                              label(15, UIFontWeightRegular, quiet_colour()))];
	for (NSUInteger i = 0; i < rows.arrangedSubviews.count; i++) {
		UIStackView *row = (UIStackView *)rows.arrangedSubviews[i];
		row.hidden = i >= texts.count;
		if (row.hidden) continue;
		((UILabel *)row.arrangedSubviews[0]).text = texts[i][0];
		((UILabel *)row.arrangedSubviews[1]).text = texts[i][1];
	}
}

/* What the network card shows of one interface. */
@interface NetPart : NSObject
@property (nonatomic) NSString    *of;		/* eth0 */
@property (nonatomic) UIStackView *view, *rows;
@property (nonatomic) UILabel     *called, *address, *received, *sent;
@property (nonatomic) LoadView    *chart;
@end

@implementation NetPart
@end

void keep_awake(Machine *machine)
{
	UIApplication.sharedApplication.idleTimerDisabled = machine.guests || MemoryTest.shared.works;
}

@implementation Dashboard {
	Machine       *_machine;
	ModelDownload *_model;			/* nil: it is here */
	NSTimer       *_timer;
	BOOL           _asked;			/* and no answer yet */

	UIScrollView  *_scroll;
	UILabel       *_on;
	UILabel       *_modelState, *_reads, *_writes, *_modelText;
	UIView        *_speeds;
	UIButton      *_fetch;
	UILabel       *_questions, *_byModel, *_byManual, *_hits, *_misses, *_answerText;
	UIStackView   *_answerRows;
	long           _counted;		/* questions, when that was last written for a test */
	UIStackView   *_chip;
	UILabel       *_chipText;
	NSString      *_chipLoops;		/* what that text says the model is computed with */
	UILabel       *_roomText;
	UIStackView   *_roomRows;
	UIButton      *_roomTest;
	UILabel       *_load, *_ram, *_home;
	LoadView      *_chart;
	NSArray<MeterView *> *_cores;
	NSArray<UILabel *>   *_coreLoads;
	MeterView     *_ramMeter, *_homeMeter;
	UIStackView   *_memory, *_slabs, *_nets, *_network, *_services, *_peers;
	NSMutableArray<NetPart *> *_parts;	/* one for each interface that was seen */
	UILabel       *_slabSum, *_netState, *_guestText;
	UISwitch      *_guests;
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
	_counted = -1;
	MemoryTest.shared.ended = ^{ keep_awake(machine); };	/* the phone may sleep again */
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
	done.titleLabel.font = [UIFont systemFontOfSize:17 * text_scale() weight:UIFontWeightSemibold];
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

/* The same with a dot before it, in the colour that this value has in the picture above. */
static UIView *tile_of(NSString *what, UIColor *colour, UILabel *value)
{
	UILabel *l = label(13, UIFontWeightRegular, quiet_colour());
	NSMutableAttributedString *text = [[NSMutableAttributedString alloc]
		initWithString:[@"● " stringByAppendingString:what]
		    attributes:@{ NSFontAttributeName: l.font,
		                  NSForegroundColorAttributeName: quiet_colour() }];
	[text addAttribute:NSForegroundColorAttributeName value:colour range:NSMakeRange(0, 1)];
	l.attributedText = text;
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

	/* What became of the questions to tellme: how often the model answered, and how often the
	 * manual's text was shown.  kappara counts that (/proc/tellme). */
	_questions = label(15, UIFontWeightRegular, quiet_colour());
	_byModel   = label(26, UIFontWeightSemibold, text_colour());
	_byManual  = label(26, UIFontWeightSemibold, text_colour());
	_hits      = label(26, UIFontWeightSemibold, text_colour());
	_misses    = label(26, UIFontWeightSemibold, text_colour());
	UIStackView *shares = across(@[tile(@"Answered by the model", _byModel),
	                               tile(@"Straight from the manual", _byManual)]);
	UIStackView *ratio  = across(@[tile(@"Model asked: hit", _hits),
	                               tile(@"Model asked: miss", _misses)]);
	shares.distribution = ratio.distribution = UIStackViewDistributionFillEqually;
	_answerRows = down(8, @[]);
	_answerText = label(13, UIFontWeightRegular, quiet_colour());
	_answerText.adjustsFontSizeToFitWidth = NO;
	_answerText.numberOfLines = 0;		/* it has the whole width of the card */
	UIView *rule = [UIView new];
	rule.backgroundColor = line_colour();
	[rule.heightAnchor constraintEqualToConstant:1].active = YES;
	return card(@[line(title(@"Language model"), _modelState), _speeds, _modelText, _fetch, rule,
	              line(title(@"Answers of tellme"), _questions), shares, ratio, _answerRows,
	              _answerText]);
}

/* How big a model fits into this phone's memory.  It answered that before Gemma 4 was chosen
 * (ADR-0014), and can answer it again before a bigger one. */
- (UIView *)roomCard
{
	_roomText = label(13, UIFontWeightRegular, quiet_colour());
	_roomText.adjustsFontSizeToFitWidth = NO;
	_roomText.numberOfLines = 0;		/* it has the whole width of the card */
	_roomRows = down(8, @[]);
	_roomTest = [self button:@"" does:@selector(roomPressed) colour:text_colour()];
	return card(@[title(@"Memory test"), _roomText, _roomRows, _roomTest]);
}

/* The chip of this iPhone, and what of it is used.  kappara's programs run in the emulator and
 * see its processor; only the model is computed by the chip itself (ADR-0007). */
- (UIView *)chipCard
{
	_chip = down(8, @[]);
	_chipText = label(13, UIFontWeightRegular, quiet_colour());
	_chipText.adjustsFontSizeToFitWidth = NO;
	_chipText.numberOfLines = 0;		/* it has the whole width of the card */
	return card(@[title(@"This iPhone's chip"), _chip, _chipText]);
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
	_memory = down(8, @[]);
	[s insertArrangedSubview:_memory atIndex:2];
	[s setCustomSpacing:18 afterView:_memory];
	return card(@[s]);
}

- (UIView *)slabCard
{
	_slabSum = label(15, UIFontWeightRegular, quiet_colour());
	_slabs   = down(8, @[]);
	return card(@[line(title(@"Kernel objects (slab)"), _slabSum), _slabs]);
}

- (UIView *)networkCard
{
	_netState = label(15, UIFontWeightRegular, quiet_colour());
	_parts    = [NSMutableArray array];
	_nets     = down(18, @[]);
	_network  = down(8, @[]);
	return card(@[line(title(@"Network"), _netState), _nets, _network]);
}

/* One more part of that card: an interface with its picture of the last minute, like the
 * processor's, what it carries now, and under them what it carried since kappara started. */
- (void)addNetPart
{
	NetPart *p = [NetPart new];
	p.called   = label(15, UIFontWeightSemibold, text_colour());
	p.address  = label(15, UIFontWeightRegular, quiet_colour());
	p.received = label(22, UIFontWeightSemibold, text_colour());
	p.sent     = label(22, UIFontWeightSemibold, text_colour());
	p.chart    = [[LoadView alloc] initWithFrame:CGRectZero];
	[p.chart.heightAnchor constraintEqualToConstant:104].active = YES;
	p.chart.isAccessibilityElement = YES;
	UIStackView *now = across(@[tile_of(@"In now, a second", accent_colour(), p.received),
	                            tile_of(@"Out now, a second", second_colour(), p.sent)]);
	now.distribution = UIStackViewDistributionFillEqually;
	p.rows = down(8, @[]);
	p.view = down(8, @[line(p.called, p.address), p.chart, now, p.rows]);
	[_parts addObject:p];
	[_nets addArrangedSubview:p.view];
}

- (UIView *)servicesCard
{
	_services = down(8, @[]);
	_peers    = down(8, @[]);
	return card(@[title(@"Services"), _services, _peers]);
}

- (UIView *)guestsCard
{
	_guests = [UISwitch new];
	_guests.onTintColor = accent_colour();
	_guests.accessibilityLabel = @"Let other computers in";
	[_guests addTarget:self action:@selector(guestsChanged) forControlEvents:UIControlEventValueChanged];
	[_guests setContentHuggingPriority:UILayoutPriorityRequired
	                           forAxis:UILayoutConstraintAxisHorizontal];
	UIStackView *top = across(@[title(@"Let other computers in"), _guests]);
	top.alignment = UIStackViewAlignmentCenter;
	_guestText = label(13, UIFontWeightRegular, quiet_colour());
	_guestText.adjustsFontSizeToFitWidth = NO;
	_guestText.numberOfLines = 0;		/* it has the whole width of the card */
	return card(@[top, _guestText]);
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

	UIStackView *all = down(12, @[self.head, self.modelCard, self.processorCard, self.chipCard,
	                              self.spaceCard, self.networkCard, self.guestsCard, self.servicesCard,
	                              self.threadsCard, self.slabCard, self.roomCard, buttons]);
	[all setCustomSpacing:18 afterView:all.arrangedSubviews[0]];
	UIScrollView *scroll = [UIScrollView new];
	scroll.alwaysBounceVertical = YES;
	_scroll = scroll;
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
	[self showChip];
	[self showRoom];
	[self showGuests:NO];
}

- (void)scrollBy:(int)screens
{
	/* The top is above 0, by the space that the clock needs. */
	const UIEdgeInsets edge = _scroll.adjustedContentInset;
	const CGFloat room = _scroll.bounds.size.height - edge.top - edge.bottom;
	const CGFloat last = _scroll.contentSize.height - room;
	_scroll.contentOffset = CGPointMake(0, MIN(screens * (room - 40), last) - edge.top);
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
	[self showChip];
	[self showRoom];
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
	[self showNetwork:s during:_haveBefore && took > 0.2 ? took : 0];
	[self showServices:s];
	[self showThreads:s during:_haveBefore && took > 0.2 ? took : 0];
	[self showAnswers:s.answers];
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
	_netState.text = _slabSum.text = @"–";
	for (NetPart *p in _parts) {
		p.view.hidden = YES;
		[p.chart clear];
	}
	_questions.text = _byModel.text = _byManual.text = _hits.text = _misses.text = @"–";
	_answerText.text = @"kappara counts these while it is on.";
	for (UIStackView *rows in @[_memory, _slabs, _network, _services, _peers, _answerRows])
		fill(rows, @[]);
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
	fill(_memory, @[
		@[@"Free", [NSString stringWithFormat:@"%@, %ld pages", size(s.ram_free_kb), s.pages_free]],
		@[@"Kernel objects", [NSString stringWithFormat:@"%ld, %@", s.objects, size(s.objects_kb)]],
		@[@"Language model, extra", s.model_kb ? size(s.model_kb) : @"not there"],
	]);
	NSMutableArray *rows = [NSMutableArray array];
	long kb = 0;
	for (int i = 0; i < s.slabs; i++) {
		const struct status_slab *b = &s.slab[i];
		kb += b->kb;
		[rows addObject:@[@(b->name), [NSString stringWithFormat:@"%ld of %ld, %@", b->used, b->all, size(b->kb)]]];
	}
	_slabSum.text = size(kb);
	fill(_slabs, rows);
}

static NSString *bytes(double n)
{
	return n < 1024 ? [NSString stringWithFormat:@"%.0f B", n] : size((long)(n / 1024));
}

/* Each interface by itself, and what changed on it since the last look.  What kappara sends to
 * 127.0.0.1, as load does, is on lo0 and never on the network card: one sum of all hid that. */
- (void)showNetwork:(struct status)s during:(NSTimeInterval)took
{
	BOOL up = NO;
	while (_parts.count < (NSUInteger)s.nets) [self addNetPart];
	for (NSUInteger i = 0; i < _parts.count; i++) {
		NetPart *p = _parts[i];
		p.view.hidden = i >= (NSUInteger)s.nets;
		if (p.view.hidden) continue;
		const struct status_net *n = &s.net[i], *before = NULL;
		for (int k = 0; took && k < _before.nets; k++)
			if (!strcmp(_before.net[k].name, n->name)) before = &_before.net[k];
		const BOOL own = !strncmp(n->name, "lo", 2);	/* kappara to itself */
		if (!own && n->ip[0]) up = YES;
		if (![p.of isEqualToString:@(n->name)]) {	/* another one stands here now */
			p.of = @(n->name);
			[p.chart clear];
		}
		p.called.text  = p.of;
		p.address.text = !n->ip[0] ? @"no address"
		               : own ? [NSString stringWithFormat:@"%s, kappara to itself", n->ip] : @(n->ip);
		const double came = before ? MAX(n->in - before->in, 0) / took : 0;
		const double went = before ? MAX(n->out - before->out, 0) / took : 0;
		p.received.text = before ? bytes(came) : @"–";
		p.sent.text     = before ? bytes(went) : @"–";
		if (before) [p.chart addReceived:came sent:went];
		p.chart.accessibilityLabel = [NSString stringWithFormat:
			@"Traffic of %s in the last minute, now %@ in and %@ out a second",
			n->name, bytes(came), bytes(went)];
		/* kappara counts these since it started; nothing is stored here. */
		fill(p.rows, @[
			@[@"In, total", [NSString stringWithFormat:@"%@, %.0f packets", bytes(n->in),
			                                           n->packets_in]],
			@[@"Out, total", [NSString stringWithFormat:@"%@, %.0f packets", bytes(n->out),
			                                            n->packets_out]],
			@[@"Mask", n->mask[0] ? @(n->mask) : @"–"],
		]);
	}
	_netState.text = up ? @"Up" : @"No address yet";
	fill(_network, @[
		@[@"Router", s.gateway[0] ? @(s.gateway) : @"–"],
		@[@"Name server", s.dns[0] ? @(s.dns) : @"–"],
	]);
}

/* What waits for callers, and who is connected. */
- (void)showServices:(struct status)s
{
	NSMutableArray *services = [NSMutableArray array], *peers = [NSMutableArray array];
	for (int i = 0; i < s.ports; i++) {
		const char *program, *what = status_service(s.port[i], &program);
		int now = 0;
		for (int k = 0; k < s.peers; k++)
			now += s.peer[k].port == s.port[i] && !strcmp(s.peer[k].state, "ESTABLISHED");
		[services addObject:@[@(what), [NSString stringWithFormat:@"%s%sport %d, %@", program,
			program[0] ? ", " : "", s.port[i],
			now ? [NSString stringWithFormat:@"%d connected", now] : @"waits"]]];
	}
	if (!services.count) [services addObject:@[@"None", @""]];
	for (int i = 0; i < s.peers; i++)
		[peers addObject:@[[NSString stringWithFormat:@"%s, port %d", s.peer[i].peer, s.peer[i].port],
			[@(s.peer[i].state).lowercaseString stringByReplacingOccurrencesOfString:@"_"
			                                                              withString:@" "]]];
	fill(_services, services);
	fill(_peers, peers);
	_peers.hidden = !peers.count;
}

- (void)showGuests:(BOOL)failed
{
	_guests.on = _machine.guests != nil;
	_guestText.text = failed ? @"That did not work.  Is this iPhone in a Wi-Fi?"
		: !_machine.guests ? @"Off.  When it is on, anyone in the same Wi-Fi can use the shell and "
		                      "the files in /home, without a password, while this app is open."
		: [NSString stringWithFormat:@"On, for anyone in the same Wi-Fi, without a password, while this "
		   "app is open.  On a Mac, in Terminal:\n\nnc %@ 2323\ncurl -T FILE ftp://%@:2121/",
		   _machine.guests, _machine.guests];
}

- (void)guestsChanged
{
	const BOOL works = [_machine letGuestsIn:_guests.on];
	keep_awake(_machine);
	[self showGuests:!works];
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
	NSMutableArray *rows = [NSMutableArray array];
	for (int i = 0; i < n; i++)
		[rows addObject:@[[NSString stringWithFormat:@"%d  %s", list[i].t.tid, list[i].t.name],
			list[i].t.idle ? @"when nothing runs" : list[i].share >= 0.005
			? [NSString stringWithFormat:@"%.0f%%", 100 * list[i].share]
			: strcmp(list[i].t.state, "BLOCK") ? @"ready" : @"waits"]];
	fill(_rows, rows);
	for (int i = 0; i < n; i++)
		((UILabel *)((UIStackView *)_rows.arrangedSubviews[i]).arrangedSubviews[0]).textColor =
			list[i].t.kernel ? quiet_colour() : text_colour();
}

/* ---- the model ------------------------------------------------------ */

static void show_speed(UILabel *l, double speed)
{
	l.text = speed > 0 ? [NSString stringWithFormat:speed < 10 ? @"%.1f" : @"%.0f", speed] : @"–";
}

- (void)showModel
{
	const struct model_now now = _machine.model;
	show_speed(_reads, now.reads);
	show_speed(_writes, now.writes);
	const BOOL here = _machine.hasModel;
	_speeds.hidden = !here;
	_fetch.hidden  = here || !_model;
	_modelState.text = !here ? @"Not there" : !_machine.isOn ? @"Off" : now.does == ModelReads ? @"Reads"
	                 : now.does == ModelWrites ? @"Writes" : @"Ready";
	if (here) {
		_modelText.text = now.reads > 0
			? @"Gemma 4 E2B, by Google.  A token is a short word or a part of one."
			: @"Gemma 4 E2B, by Google.  Ask tellme something to see its speed.";
		return;
	}
	const long have = (long)(_model.have / 1000000), all = (long)(_model.size / 1000000);
	_modelText.text = @"Without it tellme only finds texts and does not answer in its own words.";
	switch (_model.state) {
	case ModelMissing:
		name_button(_fetch, @"Get it: 3 GB, over Wi-Fi");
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

static NSString *percent(long n, long of)
{
	return of > 0 ? [NSString stringWithFormat:@"%.0f%%", 100.0 * n / of] : @"–";
}

/* What became of the questions to tellme.  kappara counts them since it started, as its network
 * card counts bytes; nothing is stored here. */
- (void)showAnswers:(struct status_answers)a
{
	_questions.text = a.questions == 1 ? @"1 question"
	                : [NSString stringWithFormat:@"%ld questions", a.questions];
	_byModel.text  = percent(a.model, a.questions);
	_byManual.text = percent(a.manual, a.questions);
	_hits.text     = percent(a.whole + a.cut, a.asked);
	_misses.text   = percent(a.declined + a.no_idea + a.stopped, a.asked);
	NSMutableArray *rows = [NSMutableArray array];
	void (^row)(NSString *, long) = ^(NSString *what, long n) {
		if (n) [rows addObject:@[what, [NSString stringWithFormat:@"%ld", n]]];
	};
	row(@"Model asked", a.asked);
	row(@"Hit: its whole answer", a.whole);
	row(@"Hit: its answer, cut after a sentence", a.cut);
	row(@"Miss: it said the notes lack the answer", a.declined);
	row(@"Miss: it said it does not know", a.no_idea);
	row(@"Miss: its sentence did not pass the check", a.stopped);
	row(@"Manual, the model was not asked", a.not_asked);
	row(@"Taught answer", a.taught);
	row(@"Value from /proc", a.live);
	row(@"Not known to tellme", a.unknown);
	row(@"tellme -m, the model alone", a.alone);
	fill(_answerRows, rows);
	_answerRows.hidden = !rows.count;
	_answerText.text = !a.questions && !a.alone
		? @"No question since kappara started.  Ask tellme something."
		: @"Since kappara started.  A hit: the model was asked and its answer was shown.  A miss: "
		   "it was asked, and the manual's text was shown instead.";
	if (a.questions == _counted) return;
	_counted = a.questions;				/* for tools/test-app.sh */
	fprintf(stderr, "\nanswers: %ld questions, %ld by the model, %ld from the manual, %ld of %ld hits\n",
	        a.questions, a.model, a.manual, a.whole + a.cut, a.asked);
}

/* What iOS says about the chip; -1: it has no such name, as for a feature that no iPhone has. */
static long chip(const char *name)
{
	int64_t v = 0;
	size_t n = sizeof v;
	return sysctlbyname(name, &v, &n, NULL, 0) ? -1 : (long)v;
}

static NSString *has(const char *name) { return chip(name) > 0 ? @"yes" : @"no"; }

- (void)showChip
{
	NSString *loops = _machine.modelLoops ?: @"no model here";
	if ([loops isEqualToString:_chipLoops]) return;		/* the rest never changes */
	_chipLoops = loops;
	const long fast = chip("hw.perflevel0.physicalcpu"), slow = chip("hw.perflevel1.physicalcpu");
	struct utsname u;
	uname(&u);
	fill(_chip, @[
		@[@"Device", @(u.machine)],
		@[@"Cores", fast > 0 && slow > 0
			? [NSString stringWithFormat:@"%ld: %ld fast, %ld slow", fast + slow, fast, slow]
			: [NSString stringWithFormat:@"%lu", (unsigned long)NSProcessInfo.processInfo.processorCount]],
		@[@"NEON (vectors of 128 bits)", chip("hw.optional.AdvSIMD") > 0 ? @"yes" : has("hw.optional.neon")],
		@[@"Dot product of bytes (SDOT)", has("hw.optional.arm.FEAT_DotProd")],
		@[@"Matrix of bytes (I8MM)", has("hw.optional.arm.FEAT_I8MM")],
		@[@"SVE (longer vectors)", has("hw.optional.arm.FEAT_SVE")],
		@[@"SME (matrices)", has("hw.optional.arm.FEAT_SME")],
	]);
	_chipText.text = [NSString stringWithFormat:@"%@  All other programs of kappara run in the "
		"emulator, which shows them a processor of its own: %@.",
		_machine.modelLoops
			? [NSString stringWithFormat:@"In use: this chip itself computes the language model, "
			   "with %@.", _machine.modelLoops]
			: @"There is no language model here yet.  This chip itself would compute it.",
		_machine.processor];
}

- (void)fetchPressed
{
	if (_model.state == ModelHere) [_machine restart];
	else if (_model.state == ModelComing) [_model stop];
	else if (_model.state != ModelChecking) [_model start];
	[self showModel];
}

- (void)showRoom
{
	MemoryTest *test = MemoryTest.shared;
	_roomText.text = test.works
		? @"Please keep the app open until it is done."
		: test.result ?: @"How big a model fits into this phone's memory?  A model is quick only if all "
		  "of it fits.  This tries it with files of 0.9 to 1.5 GB, which it deletes, and counts how "
		  "often a second the phone can read them.  A model is read once for each token.";
	_roomText.textColor = test.result && !test.works ? text_colour() : quiet_colour();
	fill(_roomRows, test.rows);
	_roomRows.hidden = !test.rows.count;
	name_button(_roomTest, test.works ? [NSString stringWithFormat:@"Testing, %d%%", test.percent]
	                     : test.result ? @"Test again" : @"Test it: about a minute");
	keep_awake(_machine);
}

- (void)roomPressed
{
	[MemoryTest.shared start];
	[self showRoom];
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
