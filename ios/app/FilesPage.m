/*
 * ios/app/FilesPage.m -- the screen Files of the dashboard: what a read goes through, each disk that is
 * mounted, and the disk drivers; and one read() or write() of a program, step by step
 *
 * No name of a program, a directory, a file system, a disk or a driver is written here.  They are what
 * /proc/layers, /proc/mounts, /proc/streams and /proc/bio said.
 */
#import "Pages.h"
#import "CallView.h"
#import "Charts.h"
#import "LayersView.h"
#import "Parts.h"

/* The card of one disk. */
@interface DiskCard : NSObject
@property (nonatomic) UIView      *view;
@property (nonatomic) DiskLine    *space;
@property (nonatomic) UILabel     *on, *read, *written;
@property (nonatomic) UIStackView *totals;
@end

@implementation DiskCard
@end

static const CGFloat ABOVE = 8;			/* so much room a row of the list of calls has around its texts */

@implementation FilesPage {
	LayersView  *_layers;
	UIView      *_layersCard;		/* hidden until kappara has said them */
	UILabel     *_kinds, *_about;
	NSArray<DiskCard *> *_disks;		/* for each that there may be; what is not there is hidden */
	UILabel     *_driverCount;
	UIStackView *_drivers;
	BOOL         _asked;			/* for the layers; the answer is not here yet */
	struct status_calls _record;		/* what programs did with files; it has no calls when there is none */
	int          _call, _step;		/* what one sees of it: the first call is 0, its first step 1 */
	NSString    *_why;			/* why the last record has nothing to show, or nil */
	BOOL         _waits;			/* for the record */
	CallView    *_picture;
	UILabel     *_what, *_which, *_hint, *_count;
	UIView      *_pictureCard, *_hintCard, *_listCard;	/* the second one when there is no record */
	PlayKeys    *_keys;
	UIStackView *_list;			/* a row for each call */
	UIView      *_ground;			/* behind the row of the chosen one */
}

- (NSString *)name   { return @"Files"; }
- (NSString *)symbol { return @"internaldrive"; }
- (NSArray<NSString *> *)views { return @[@"Layers", @"Calls"]; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	NSMutableArray<DiskCard *> *disks = [NSMutableArray array];
	NSMutableArray<UIView *> *cards = [NSMutableArray array];
	if (view) return [self callCards];
	_layers = [LayersView new];
	_kinds  = label(15, UIFontWeightRegular, quiet_colour());
	_about  = note(@"");
	_layersCard = card(@[line(title(@"Kinds of files"), _kinds), _layers, _about]);
	[cards addObject:_layersCard];
	for (int i = 0; i < STATUS_DISKS; i++) {
		DiskCard *p = [DiskCard new];
		p.space   = [[DiskLine alloc] initWithName:title(@"")];
		p.on      = label(13, UIFontWeightRegular, quiet_colour());
		p.read    = label(22, UIFontWeightSemibold, text_colour());
		p.written = label(22, UIFontWeightSemibold, text_colour());
		p.totals  = down(8, @[]);
		p.view    = card(@[down(8, @[p.space.view, p.on]),
		                   tiles(@[tile(@"Read now, a second", p.read),
		                           tile(@"Written now, a second", p.written)]),
		                   p.totals]);
		[disks addObject:p];
		[cards addObject:p.view];
	}
	_disks = disks;
	_driverCount = label(15, UIFontWeightRegular, quiet_colour());
	_drivers     = down(7, @[]);
	[cards addObject:card(@[line(title(@"Disk drivers, by number"), _driverCount), _drivers])];
	[self showNothing];
	return cards;
}

/* The second view: a call as a drawing, or what one can do to get one; the keys; and the list of all calls. */
- (NSArray<UIView *> *)callCards
{
	__weak FilesPage *me = self;
	_picture      = [CallView new];
	_what         = title(@"");
	_which        = label(15, UIFontWeightRegular, quiet_colour());
	_pictureCard  = card(@[line(_what, _which), _picture]);
	_hint         = note(@"");
	_hintCard     = card(@[_hint]);
	_keys         = [[PlayKeys alloc] initWithName:@"Record"];
	_keys.backs   = ^{ [me go:-1]; };
	_keys.plays   = ^{ [me playPressed]; };
	_keys.records = ^{ [me recordPressed]; };
	_count        = label(15, UIFontWeightRegular, quiet_colour());
	_list         = down(2 * ABOVE, @[]);
	_listCard     = card(@[line(title(@"Calls"), _count), _list]);
	_ground       = [UIView new];
	_ground.backgroundColor    = [UIColor colorWithRed:0.169 green:0.169 blue:0.184 alpha:1];
	_ground.layer.cornerRadius = 9;
	_ground.translatesAutoresizingMaskIntoConstraints = NO;
	[_listCard addGestureRecognizer:[[UITapGestureRecognizer alloc] initWithTarget:self
	                                                                        action:@selector(listTapped:)]];
	[self showNothing];
	return @[_hintCard, _pictureCard, _keys.view, _listCard];
}

/* Is this card in the view that is on the display?  The dashboard hides the other one. */
static BOOL is_seen(UIView *card)
{
	for (UIView *v = card.superview; v; v = v.superview)
		if (v.hidden) return NO;
	return YES;
}

- (void)show:(const struct status *)s changed:(const struct status_change *)c
{
	self.sub = disks_there(s);
	for (int i = 0; i < STATUS_DISKS; i++) {
		DiskCard *p = _disks[(NSUInteger)i];
		p.view.hidden = i >= s->disks;
		if (p.view.hidden) continue;
		const struct status_disk *d = &s->disk[i];
		[p.space show:d];
		p.on.text = [NSString stringWithFormat:@"%s, %s", d->device, d->type];
		/* kappara counts blocks of 4096 bytes. */
		p.read.text    = c ? bytes(4096 * c->read[i]) : @"–";
		p.written.text = c ? bytes(4096 * c->written[i]) : @"–";
		fill(p.totals, @[
			@[@"Read, total", [NSString stringWithFormat:@"%@, %.0f blocks", bytes(4096 * d->read), d->read]],
			@[@"Written, total", [NSString stringWithFormat:@"%@, %.0f blocks", bytes(4096 * d->written),
			                                                d->written]],
		]);
	}
	_driverCount.text = [NSString stringWithFormat:@"%d", s->disk_drivers];
	fill_numbers(_drivers, s->disk_driver, s->disk_drivers);

	/* This comes only while the screen is on the display, and kappara is asked only for what one sees. */
	__weak FilesPage *me = self;
	[self showKeys];
	if (_asked || !is_seen(_layersCard)) return;
	_asked = YES;
	[self.machine layers:^(NSString *text) { [me got:text]; }];
}

- (void)got:(NSString *)text
{
	struct status_layers l;
	_asked = NO;
	if (!self.machine.isOn || !text || !status_layers(&l, text.UTF8String)) return;
	_layersCard.hidden = NO;
	_kinds.text = [NSString stringWithFormat:@"%d", l.kinds + l.more];
	_about.text = [@"A program calls the layer at the top.  Under each name stands the kernel's function that "
		"reads there.  Without an arrow down, nothing can be written." stringByAppendingString:l.more
		? [NSString stringWithFormat:@"  Kinds that have no room here: %d.", l.more] : @""];
	[_layers show:&l];
}

/* ---- the record ------------------------------------------------------ */

/* When Record was tapped last, or nil.  One closes the dashboard then, to type a command, and when it is opened again it
 * is a new one.  So this is not a part of it. */
static NSDate *began;

/* kappara writes down what programs do with files, if it was not started again since. */
- (BOOL)records { return began && self.machine.onFor >= -began.timeIntervalSinceNow; }

/* The answer has what was written down before.  Nobody asked for that; but this look begins a new record. */
- (void)recordPressed
{
	if (_waits || !self.onDisplay || !self.machine.isOn) return;
	_record.calls = 0;
	_why  = nil;
	began = [NSDate date];
	[self.machine blocks:^(NSString *text) { (void)text; }];
	[self showKeys];
}

/* The key to the right.  The first tap after Record ends the record, and each one after that is a step. */
- (void)playPressed
{
	if (self.records) [self take];
	else [self go:1];
}

/* kappara answers one question after the other.  The first look ends the record.  The second one is for the names of the
 * layers that a call did not come to. */
- (void)take
{
	__weak FilesPage *me = self;
	__block NSString *record;
	if (_waits || !self.onDisplay || !self.machine.isOn) return;
	_waits = YES;
	[self.machine blocks:^(NSString *text) { record = text; }];
	[self.machine layers:^(NSString *text) { [me took:record layers:text]; }];
	[self showKeys];
}

- (void)took:(NSString *)record layers:(NSString *)layers
{
	struct status_layers l;
	_waits = NO;
	began  = nil;
	if (!self.machine.isOn) return;
	if (!record || !layers || !status_layers(&l, layers.UTF8String) || !status_bio(&_record, &l, record.UTF8String)) {
		_record.calls = 0;
		_why = @"The record of kappara could not be read.  Tap Record for another one.";
	} else if (!_record.calls) {
		_why = @"No program has read or written a file meanwhile.  Tap Record for another try.";
	}
	[self showRecord];
}

/* A part of a row in the list of the calls. */
static NSAttributedString *part(NSString *text, UIFontWeight weight)
{
	return [[NSAttributedString alloc] initWithString:text attributes:@{
		NSFontAttributeName: [UIFont monospacedDigitSystemFontOfSize:15 * text_scale() weight:weight],
		NSForegroundColorAttributeName: text_colour(),
	}];
}

/* Another record, or none. */
- (void)showRecord
{
	const int n = _record.calls;
	NSMutableArray<NSArray<NSString *> *> *rows = [NSMutableArray array];
	for (int i = 0; i < n; i++) [rows addObject:@[@"", @(_record.call[i].gives)]];
	fill(_list, rows);
	for (int i = 0; i < n; i++) {
		NSMutableAttributedString *does = [NSMutableAttributedString new];
		[does appendAttributedString:part(@(_record.call[i].who), UIFontWeightSemibold)];
		[does appendAttributedString:part([@"  " stringByAppendingString:@(_record.call[i].asks)], UIFontWeightRegular)];
		((DashboardRow *)_list.arrangedSubviews[(NSUInteger)i]).left.attributedText = does;
	}
	/* kappara has room for so many, and then it writes no more down. */
	_count.text = [NSString stringWithFormat:_record.full ? @"%d, full" : @"%d", n];
	[_picture take:n ? &_record : NULL];
	if (n) [self choose:0 step:1];
	else [self showKeys];
}

/* ---- one step after the other ---------------------------------------- */

- (void)choose:(int)call step:(int)step
{
	const struct status_call *c = &_record.call[call];
	UIView *row = _list.arrangedSubviews[(NSUInteger)call];
	_call = call;
	_step = step;
	_what.text  = @(c->title);
	_which.text = [NSString stringWithFormat:@"call %d of %d", call + 1, _record.calls];
	[_picture show:call step:step];
	if (_ground.superview != row) {
		[_ground removeFromSuperview];
		[row insertSubview:_ground atIndex:0];
		[NSLayoutConstraint activateConstraints:@[
			[_ground.topAnchor constraintEqualToAnchor:row.topAnchor constant:-ABOVE],
			[_ground.bottomAnchor constraintEqualToAnchor:row.bottomAnchor constant:ABOVE],
			[_ground.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:-ABOVE],
			[_ground.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:ABOVE],
		]];
	}
	[self showKeys];
	/* for tools/test-app.sh */
	fprintf(stderr, "\nfiles: step %d of %d, call %d of %d\n", step, c->steps, call + 1, _record.calls);
}

/* Is there a step before this one, or after it?  The last step of a call is followed by the first one of the next. */
- (BOOL)can:(int)by
{
	if (!_record.calls || _waits || !self.machine.isOn) return NO;
	return by < 0 ? _call || _step > 1 : _call < _record.calls - 1 || _step < _record.call[_call].steps;
}

- (void)go:(int)by
{
	const int step = _step + by;
	if (![self can:by] || !self.onDisplay) return;
	if (step < 1) [self choose:_call - 1 step:_record.call[_call - 1].steps];
	else if (step > _record.call[_call].steps) [self choose:_call + 1 step:1];
	else [self choose:_call step:step];
}

- (void)listTapped:(UITapGestureRecognizer *)tap
{
	const CGPoint at = [tap locationInView:_list];
	for (int i = 0; i < _record.calls; i++) {
		const CGRect row = _list.arrangedSubviews[(NSUInteger)i].frame;
		if (at.y < CGRectGetMinY(row) - ABOVE || at.y >= CGRectGetMaxY(row) + ABOVE) continue;
		[self choose:i step:1];
		return;
	}
}

- (void)showKeys
{
	const BOOL on = self.machine.isOn, records = self.records, shows = _record.calls > 0;
	[_keys back:[self can:-1] on:(on && !_waits && records) || [self can:1]
	       word:records ? @"Recording"
	          : shows ? [NSString stringWithFormat:@"step %d of %d", _step, _record.call[_call].steps] : nil];
	[_keys record:on now:records];
	_hintCard.hidden    = shows;
	_pictureCard.hidden = _listCard.hidden = !shows;
	_hint.text = records ? @"kappara writes down each read and write of a file now.  Tap Done, type a command, and come "
	                        "back.  Then tap the arrow to the right."
	           : _why ? _why
	           : @"Tap Record, then Done, and type a command that reads or writes a file.  Back here, each tap on the "
	              "arrow to the right is one step.";
}

- (BOOL)begins { return _waits; }

/* ---- kappara is off -------------------------------------------------- */

- (void)showNothing
{
	self.sub = @"kappara is off";
	_layersCard.hidden = YES;
	_record.calls = 0;
	_why = nil;
	[self showRecord];
	[_layers show:NULL];
	for (DiskCard *p in _disks) p.view.hidden = YES;
	_driverCount.text = @"–";
	fill_numbers(_drivers, NULL, 0);
}

@end
