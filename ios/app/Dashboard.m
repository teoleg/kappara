/*
 * ios/app/Dashboard.m -- how kappara is, a screen for each subject
 *
 * This is the frame: the head, the keys at the bottom that choose a screen, the switch between
 * the views of a screen, and the question to kappara once a second.  What a screen shows is
 * in its own file (Pages.h).
 */
#import "Dashboard.h"
#import "Charts.h"
#import "MemoryTest.h"
#import "Pages.h"
#import "Parts.h"

void keep_awake(Machine *machine)
{
	UIApplication.sharedApplication.idleTimerDisabled = machine.guests || machine.replays || MemoryTest.shared.works;
}

/* These and the other lengths here are for an iPhone.  On an iPad all of them are bigger: screen_scale().
 *
 * The cards may be this wide, on a phone held sideways too. */
static const CGFloat WIDEST = 560;
/* Under the last card: the keys at the bottom lie over the cards, and it must come out above them. */
static const CGFloat UNDER = 92;

@implementation Dashboard {
	Machine        *_machine;
	NSArray<DashboardPage *> *_pages;
	NSTimer        *_timer;
	BOOL            _asked;			/* and no answer yet */

	int             _page;			/* the screen on the display */
	int             _viewOf[PAGES];		/* and of each screen the view that was chosen last */
	UILabel        *_heading, *_sub;
	UISegmentedControl *_views;
	NSArray<NSArray<UIScrollView *> *> *_scrolls;	/* of each screen, for each of its views */
	NSArray<UIControl *>   *_keys;
	NSArray<UIImageView *> *_keyPictures;
	NSArray<UILabel *>     *_keyNames;
	UIButton       *_scheduler, *_restart, *_power;

	struct status   _now, _before;		/* kappara's last answer, and the one before it */
	struct status_change _change;		/* what changed between them */
	BOOL            _haveNow, _haveChange, _haveBefore;
	NSTimeInterval  _beforeAt;
	int             _answers;
	int             _looks;			/* since a test last did something here */
	BOOL            _writes;		/* down what it shows, for a test */
}

- (instancetype)initWithMachine:(Machine *)machine model:(ModelDownload *)model
{
	self = [super initWithNibName:nil bundle:nil];
	if (!self) return nil;
	_machine = machine;
	_writes  = [NSUserDefaults.standardUserDefaults boolForKey:@"texts"];
	OverviewPage *overview = [[OverviewPage alloc] initWithMachine:machine];
	__weak Dashboard *me = self;
	overview.go = ^(int page, int view) { [me go:page view:view]; };
	_pages = @[overview,
	           [[ProcessorPage alloc] initWithMachine:machine],
	           [[SchedulerPage alloc] initWithMachine:machine],
	           [[MemoryPage alloc] initWithMachine:machine],
	           [[FilesPage alloc] initWithMachine:machine],
	           [[StreamsPage alloc] initWithMachine:machine],
	           [[NetworkPage alloc] initWithMachine:machine],
	           [[ModelPage alloc] initWithMachine:machine model:model]];
	return self;
}

/* ---- the parts ----------------------------------------------------- */

- (UIView *)head
{
	_heading = label(28, UIFontWeightBold, text_colour());
	_sub     = label(15, UIFontWeightRegular, quiet_colour());
	UIButton *done = [UIButton buttonWithType:UIButtonTypeSystem];
	[done setTitle:@"Done" forState:UIControlStateNormal];
	done.titleLabel.font = [UIFont systemFontOfSize:17 * text_scale() weight:UIFontWeightSemibold];
	[done addTarget:self action:@selector(done) forControlEvents:UIControlEventTouchUpInside];
	[done setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
	[done setContentCompressionResistancePriority:UILayoutPriorityRequired
	                                      forAxis:UILayoutConstraintAxisHorizontal];
	/* A screen may have a switch beside its name.  When there is little room, the name gets smaller. */
	[_heading setContentHuggingPriority:1 forAxis:UILayoutConstraintAxisHorizontal];
	[_heading setContentCompressionResistancePriority:UILayoutPriorityDefaultLow
	                                          forAxis:UILayoutConstraintAxisHorizontal];
	UIStackView *first = across(@[_heading]);
	first.alignment = UIStackViewAlignmentCenter;
	for (DashboardPage *page in _pages)
		if (page.beside) [first addArrangedSubview:page.beside];
	[first addArrangedSubview:done];
	return down(2, @[first, _sub]);
}

/* One view of a screen: its cards under each other, which can be pushed up and down. */
- (UIScrollView *)scrollWith:(NSArray<UIView *> *)cards under:(UIView *)top fits:(BOOL)fits
{
	UIStackView *all = down(12, cards);
	UIScrollView *scroll = [UIScrollView new];
	scroll.alwaysBounceVertical = YES;
	scroll.hidden = YES;
	all.translatesAutoresizingMaskIntoConstraints    = NO;
	scroll.translatesAutoresizingMaskIntoConstraints = NO;
	[scroll addSubview:all];
	[self.view addSubview:scroll];
	UILayoutGuide *safe = self.view.safeAreaLayoutGuide, *inside = scroll.contentLayoutGuide;
	NSLayoutConstraint *wide = [all.widthAnchor constraintEqualToAnchor:safe.widthAnchor constant:-32];
	/* A phone held sideways: not all of it.  But nothing else may make it narrower. */
	wide.priority = UILayoutPriorityRequired - 1;
	[NSLayoutConstraint activateConstraints:@[
		[scroll.topAnchor constraintEqualToAnchor:top.bottomAnchor constant:12],
		[scroll.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
		[scroll.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
		[scroll.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
		[inside.widthAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.widthAnchor],
		[all.topAnchor constraintEqualToAnchor:inside.topAnchor],
		[all.bottomAnchor constraintEqualToAnchor:inside.bottomAnchor constant:-UNDER * screen_scale()],
		[all.centerXAnchor constraintEqualToAnchor:inside.centerXAnchor],
		[all.widthAnchor constraintLessThanOrEqualToConstant:WIDEST * screen_scale()],
		wide,
	]];
	/* All of it above the keys, if something in it gives way.  A text does not: it asks with 750. */
	NSLayoutConstraint *whole = [inside.heightAnchor
		constraintLessThanOrEqualToAnchor:scroll.frameLayoutGuide.heightAnchor];
	whole.priority = 740;
	whole.active   = fits;
	return scroll;
}

/* The keys at the bottom, one for each screen.  They lie over the cards, like the bar of iOS. */
- (UIView *)keys
{
	const CGFloat big = screen_scale();
	NSMutableArray<UIControl *> *keys = [NSMutableArray array];
	NSMutableArray<UIImageView *> *pictures = [NSMutableArray array];
	NSMutableArray<UILabel *> *names = [NSMutableArray array];
	for (NSUInteger i = 0; i < _pages.count; i++) {
		UIImageView *picture = [[UIImageView alloc] initWithImage:_pages[i].picture];
		picture.preferredSymbolConfiguration =
			[UIImageSymbolConfiguration configurationWithPointSize:19 * big weight:UIImageSymbolWeightMedium];
		picture.contentMode = UIViewContentModeCenter;
		[picture.heightAnchor constraintEqualToConstant:26 * big].active = YES;
		/* These letters do not grow with the terminal's: eight names must fit in a row. */
		UILabel *name = [UILabel new];
		name.text = _pages[i].name;
		name.font = [UIFont systemFontOfSize:10 * big weight:UIFontWeightSemibold];
		name.textAlignment = NSTextAlignmentCenter;
		name.adjustsFontSizeToFitWidth = YES;
		name.minimumScaleFactor = 0.6;
		UIStackView *both = down(2, @[picture, name]);
		both.userInteractionEnabled = NO;
		both.translatesAutoresizingMaskIntoConstraints = NO;
		UIControl *key = [UIControl new];
		key.tag = (NSInteger)i;
		key.layer.cornerRadius = 20 * big;	/* a key is 40 points wide on the smallest iPhone */
		key.isAccessibilityElement = YES;
		key.accessibilityLabel = _pages[i].name;
		[key addSubview:both];
		[key addTarget:self action:@selector(keyPressed:) forControlEvents:UIControlEventTouchUpInside];
		[NSLayoutConstraint activateConstraints:@[
			[both.centerYAnchor constraintEqualToAnchor:key.centerYAnchor],
			[both.leadingAnchor constraintEqualToAnchor:key.leadingAnchor constant:1],
			[both.trailingAnchor constraintEqualToAnchor:key.trailingAnchor constant:-1],
		]];
		[keys addObject:key];
		[pictures addObject:picture];
		[names addObject:name];
	}
	_keys        = keys;
	_keyPictures = pictures;
	_keyNames    = names;
	UIStackView *bar = tiles(keys);
	bar.spacing = 0;
	bar.layoutMarginsRelativeArrangement = YES;
	bar.directionalLayoutMargins = NSDirectionalEdgeInsetsMake(4 * big, 4 * big, 4 * big, 4 * big);
	bar.backgroundColor    = [UIColor colorWithRed:0.173 green:0.173 blue:0.18 alpha:0.97];
	bar.layer.cornerRadius = 31 * big;
	bar.layer.borderWidth  = 0.5;
	bar.layer.borderColor  = [UIColor colorWithWhite:1 alpha:0.1].CGColor;
	bar.layer.shadowColor   = UIColor.blackColor.CGColor;
	bar.layer.shadowOpacity = 0.5;
	bar.layer.shadowRadius  = 12;
	bar.layer.shadowOffset  = CGSizeMake(0, 4);
	return bar;
}

- (void)viewDidLoad
{
	[super viewDidLoad];
	self.view.backgroundColor = page_colour();
	self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;

	/* The head and the switch stay where they are; the cards move under them. */
	_views = switch_of(@[], self, @selector(viewChosen));
	UIStackView *top = down(12, @[self.head, _views]);
	top.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:top];

	_scheduler = button(@"Scheduler", self, @selector(schedulerPressed));
	_restart   = button(@"Restart", self, @selector(restartPressed));
	_power     = button(@"Switch off", self, @selector(powerPressed));
	NSMutableArray<NSArray<UIScrollView *> *> *scrolls = [NSMutableArray array];
	for (NSUInteger i = 0; i < _pages.count; i++) {
		NSMutableArray<UIScrollView *> *of = [NSMutableArray array];
		for (NSUInteger view = 0; view < _pages[i].views.count; view++) {
			NSArray<UIView *> *cards = [_pages[i] cards:view];
			if (i == PAGE_OVERVIEW)
				cards = [cards arrayByAddingObjectsFromArray:@[_scheduler, tiles(@[_restart, _power])]];
			[of addObject:[self scrollWith:cards under:top fits:_pages[i].fits]];
		}
		[scrolls addObject:of];
	}
	_scrolls = scrolls;

	UIView *bar = self.keys;
	bar.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:bar];
	UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
	NSLayoutConstraint *wide = [top.widthAnchor constraintEqualToAnchor:safe.widthAnchor constant:-32];
	NSLayoutConstraint *long_bar = [bar.widthAnchor constraintEqualToAnchor:safe.widthAnchor constant:-42];
	/* A little into the room that iOS keeps free at the bottom, but never down to the edge. */
	NSLayoutConstraint *low = [bar.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:12];
	wide.priority = long_bar.priority = UILayoutPriorityRequired - 1;
	low.priority  = UILayoutPriorityDefaultHigh;
	[NSLayoutConstraint activateConstraints:@[
		[top.topAnchor constraintEqualToAnchor:safe.topAnchor constant:8],
		[top.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
		[top.widthAnchor constraintLessThanOrEqualToConstant:WIDEST * screen_scale()],
		wide,
		[bar.heightAnchor constraintEqualToConstant:62 * screen_scale()],
		[bar.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
		[bar.widthAnchor constraintLessThanOrEqualToConstant:520 * screen_scale()],
		long_bar,
		low,
		[bar.bottomAnchor constraintLessThanOrEqualToAnchor:self.view.bottomAnchor constant:-10],
	]];
	[self showScreen];
}

/* ---- which screen ---------------------------------------------------- */

- (UIScrollView *)scroll { return _scrolls[(NSUInteger)_page][(NSUInteger)_viewOf[_page]]; }

- (void)showHead
{
	DashboardPage *page = _pages[(NSUInteger)_page];
	_heading.text = page.heading;
	_sub.text   = page.sub;
	_sub.hidden = !page.sub.length;		/* the Scheduler has none, and its drawing the place */
}

/* The screen and the view that are chosen now, with what kappara said last. */
- (void)showScreen
{
	DashboardPage *page = _pages[(NSUInteger)_page];
	_looks = 0;
	for (NSUInteger i = 0; i < _scrolls.count; i++)
		for (NSUInteger view = 0; view < _scrolls[i].count; view++)
			_scrolls[i][view].hidden = (int)i != _page || (int)view != _viewOf[i];
	for (NSUInteger i = 0; i < _keys.count; i++) {
		const BOOL chosen = (int)i == _page;
		UIColor *colour = chosen ? accent_colour() : [UIColor colorWithWhite:0.94 alpha:1];
		_keys[i].backgroundColor = chosen ? [UIColor colorWithWhite:0 alpha:0.5] : UIColor.clearColor;
		_keys[i].accessibilityTraits = UIAccessibilityTraitButton | (chosen ? UIAccessibilityTraitSelected : 0);
		_keyPictures[i].tintColor = colour;
		_keyNames[i].textColor    = colour;
	}
	[_views removeAllSegments];
	for (NSUInteger view = 0; view < page.views.count; view++)
		[_views insertSegmentWithTitle:page.views[view] atIndex:view animated:NO];
	_views.selectedSegmentIndex = _viewOf[_page];
	_views.hidden = page.views.count < 2;
	for (DashboardPage *p in _pages) p.beside.hidden = p != page;
	[self showOn:_timer != nil];
	[page tick];
	if (!_machine.isOn) [page showNothing];
	else if (_haveNow) [page show:&_now changed:_haveChange ? &_change : NULL];
	[self showHead];
}

/* The screens hear which of them is on the display.  None is when the dashboard is closed. */
- (void)showOn:(BOOL)open
{
	for (NSUInteger i = 0; i < _pages.count; i++) _pages[i].onDisplay = open && (int)i == _page;
}

- (void)go:(int)page view:(int)view
{
	if (page < 0 || page >= PAGES || view < 0 || (NSUInteger)view >= _pages[(NSUInteger)page].views.count) return;
	_page = page;
	_viewOf[page] = view;
	[self showScreen];
}

- (void)keyPressed:(UIControl *)key { [self go:(int)key.tag view:_viewOf[key.tag]]; }
- (void)viewChosen { [self go:_page view:(int)_views.selectedSegmentIndex]; }

+ (int)screens { return 15; }

- (NSString *)goToScreen:(int)n
{
	[self loadViewIfNeeded];
	for (int page = 0; page < PAGES; page++) {
		DashboardPage *p = _pages[(NSUInteger)page];
		const int views = (int)p.views.count;
		if (n >= views) {
			n -= views;
			continue;
		}
		[self go:page view:n];
		return views < 2 ? p.name : [NSString stringWithFormat:@"%@, %@", p.name, p.views[(NSUInteger)n]];
	}
	return nil;
}

- (void)scrollBy:(int)screens
{
	[self.view layoutIfNeeded];
	UIScrollView *scroll = self.scroll;
	/* The top is above 0, by what iOS adds at the edges. */
	const UIEdgeInsets edge = scroll.adjustedContentInset;
	const CGFloat room = scroll.bounds.size.height - edge.top - edge.bottom;
	const CGFloat last = MAX(scroll.contentSize.height - room, 0);
	scroll.contentOffset = CGPointMake(0, MIN(screens * (room - UNDER * screen_scale() - 40), last) - edge.top);
}

- (void)roomPressed     { [(ModelPage *)_pages[PAGE_MODEL] roomPressed]; }
- (void)recordPressed   { [_pages[(NSUInteger)_page] recordPressed]; }
- (void)playPressed     { [_pages[(NSUInteger)_page] playPressed]; }
- (void)otherTab        { _looks = 0; [(SchedulerPage *)_pages[PAGE_SCHEDULER] otherTab]; }
- (BOOL)ready           { return _looks >= 4 && !_pages[(NSUInteger)_page].begins; }

/* ---- once a second -------------------------------------------------- */

- (void)viewWillAppear:(BOOL)animated
{
	[super viewWillAppear:animated];
	__weak Dashboard *me = self;
	_haveBefore = NO;
	_timer = [NSTimer scheduledTimerWithTimeInterval:1 repeats:YES
	                                           block:^(NSTimer *t) { (void)t; [me look]; }];
	[self showOn:YES];
	[self look];
}

- (void)viewDidDisappear:(BOOL)animated
{
	[super viewDidDisappear:animated];
	[_timer invalidate];
	_timer = nil;
	[self showOn:NO];
}

- (void)look
{
	DashboardPage *page = _pages[(NSUInteger)_page];
	name_button(_power, _machine.isOn ? @"Switch off" : @"Switch on");
	_restart.enabled = _machine.isOn;
	[page tick];
	if (!_machine.isOn) {
		for (DashboardPage *p in _pages) [p showNothing];
		_haveBefore = _haveNow = _haveChange = NO;
	}
	[self showScheduler];
	[self showHead];
	if (!_machine.isOn || _asked) return;
	_asked = YES;
	__weak Dashboard *me = self;
	[_machine status:^(BOOL ok, struct status s) { [me got:&s ok:ok]; }];
}

/* Its key on Overview has the name of the one that the programs use, as kappara said last. */
- (void)showScheduler
{
	name_button(_scheduler, !_haveNow ? @"Scheduler: –" : _now.eevdf ? @"Scheduler: EEVDF" : @"Scheduler: System V");
	_scheduler.enabled = _haveNow;
}

/* A sentence with too little room ends with "…" on the display. */
static BOOL is_cut(UIView *v)
{
	if (![v isMemberOfClass:UILabel.class] || ((UILabel *)v).numberOfLines == 1) return NO;
	const CGSize room = v.bounds.size;
	return [v sizeThatFits:CGSizeMake(room.width, CGFLOAT_MAX)].height > room.height + 1;
}

/* For tools/check-screens.py: every text on the display with its place, in one piece, because kappara's
 * answers come there from another thread. */
static void add_texts(NSMutableString *to, UIView *of, UIView *in)
{
	if (of.hidden || of.alpha < 0.01) return;
	NSString *text = [of isKindOfClass:UILabel.class] ? ((UILabel *)of).text
	               : of.isAccessibilityElement ? of.accessibilityLabel : nil;
	const CGRect at = [of convertRect:of.bounds toView:in];
	if (text.length)
		[to appendFormat:@"%.0f %.0f %@%@\n", CGRectGetMidY(at), CGRectGetMinX(at),
		                 [text stringByReplacingOccurrencesOfString:@"\n" withString:@" "],
		                 is_cut(of) ? @"…" : @""];
	for (UIView *v in of.subviews) add_texts(to, v, in);
}

/* `took` is the time between the two looks at kappara, and `began` when the answer was there: so long
 * does a look keep the app busy. */
- (void)writeTexts:(NSTimeInterval)took since:(NSTimeInterval)began
{
	NSMutableString *all = [NSMutableString string];
	[self.view layoutIfNeeded];
	const double ms = 1000 * (NSProcessInfo.processInfo.systemUptime - began);
	add_texts(all, self.view, self.view);
	write_text("\nshown: %d %d %.4f %.1f %zu\n%s", _page, _viewOf[_page], took, ms,
	           strlen(all.UTF8String), all.UTF8String);
}

- (void)got:(const struct status *)s ok:(BOOL)ok
{
	_asked = NO;
	if (!ok) {
		_haveBefore = NO;
		return;
	}
	const NSTimeInterval now = NSProcessInfo.processInfo.systemUptime, took = now - _beforeAt;
	/* After a restart its clocks begin again. */
	if (_haveBefore && s->busy[0] < _before.busy[0]) _haveBefore = NO;
	/* Too soon after the one before to say what changed: the next one says it. */
	if (_haveBefore && took <= 0.2) return;
	_haveChange = _haveBefore;
	if (_haveChange) status_changed(&_change, &_before, s, took);
	_now      = *s;
	_haveNow  = YES;
	const struct status_change *c = _haveChange ? &_change : NULL;
	/* All screens hear of it, for their pictures of the last minute; one shows it. */
	for (DashboardPage *p in _pages) [p keep:&_now changed:c];
	[_pages[(NSUInteger)_page] show:&_now changed:c];
	[self showScheduler];
	[self showHead];
	if (_writes) [self writeTexts:c ? took : 0 since:now];
	_looks++;
	_before     = _now;
	_beforeAt   = now;
	_haveBefore = YES;
	if (++_answers == 3)			/* for tools/test-app.sh */
		fprintf(stderr, "\ndashboard: %d cores, %d threads, %ld of %ld KB, /home %ld of %ld KB\n",
		        s->cores, s->threads, s->ram_kb - s->ram_free_kb, s->ram_kb,
		        s->home_kb - s->home_free_kb, s->home_kb);
}

/* ---- the keys on Overview -------------------------------------------- */

- (void)done { [self dismissViewControllerAnimated:YES completion:nil]; }

/* `ends`: the programs that run now. */
- (void)sure:(NSString *)question ends:(BOOL)ends button:(NSString *)button from:(UIView *)from
        then:(void (^)(void))then
{
	UIAlertController *a = [UIAlertController
		alertControllerWithTitle:question
		                 message:ends ? @"Programs that run now end.  Your files stay."
		                              : @"Programs keep running."
		          preferredStyle:UIAlertControllerStyleActionSheet];
	[a addAction:[UIAlertAction actionWithTitle:button
	                                      style:ends ? UIAlertActionStyleDestructive : UIAlertActionStyleDefault
	                                    handler:^(UIAlertAction *x) { (void)x; then(); }]];
	[a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
	a.popoverPresentationController.sourceView = from;
	[self presentViewController:a animated:YES completion:nil];
}

/* All programs get the other scheduler at once, while they run (ADR-0034). */
- (void)schedulerPressed
{
	const BOOL eevdf = !_now.eevdf;
	__weak Dashboard *me = self;
	[self sure:eevdf ? @"Switch to EEVDF?" : @"Switch to System V?" ends:NO button:@"Switch" from:_scheduler
	      then:^{ [me choose:eevdf]; }];
}

- (void)choose:(BOOL)eevdf
{
	__weak Dashboard *me = self;
	_looks = 0;
	[_machine use:eevdf then:^(NSString *text) { (void)text; [me look]; }];
}

- (void)restartPressed
{
	Machine *machine = _machine;
	[self sure:@"Restart kappara?" ends:YES button:@"Restart" from:_restart then:^{ [machine restart]; }];
}

- (void)powerPressed
{
	Machine *machine = _machine;
	if (!machine.isOn) [machine restart];
	else [self sure:@"Switch kappara off?" ends:YES button:@"Switch off" from:_power
	           then:^{ [machine switchOff]; }];
}

@end
