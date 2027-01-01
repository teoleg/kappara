/*
 * ios/app/FilesPage.m -- the screen Files of the dashboard, in three views
 *
 * Stack is what a read goes through, each disk that is mounted, and the disk drivers.  Flow is one read() or write() of a
 * program, step by step.  Snapshot is one file with its blocks, in memory and on the disk.
 *
 * No name of a program, a directory, a file system, a disk or a driver is written here.  They are what
 * /proc/layers, /proc/mounts, /proc/streams, /proc/bio, /proc/buf and /proc/extents said.
 */
#import "Pages.h"
#import "CallView.h"
#import "Charts.h"
#import "FileView.h"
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

/* A card with a list, one row of which is chosen.  A tap chooses another one. */
@interface ChoiceList : NSObject
- (instancetype)initWithName:(NSString *)name;
@property (nonatomic, readonly) UIView      *view;
@property (nonatomic, readonly) UILabel     *number;	/* beside its name: how many there are */
@property (nonatomic, readonly) UIStackView *rows;
@property (nonatomic, readonly) UILabel     *more;	/* a remark under them; there is none at first */
@property (nonatomic, copy)     void       (^picks)(int row);
- (void)show:(NSArray<NSArray<NSString *> *> *)rows;
- (void)choose:(int)row;
@end

static const CGFloat ABOVE = 8;			/* so much room a row has around its texts */

@implementation ChoiceList {
	UIView *_ground;			/* behind the row that is chosen */
	int     _many;
}

- (instancetype)initWithName:(NSString *)name
{
	self = [super init];
	if (!self) return nil;
	_number = label(15, UIFontWeightRegular, quiet_colour());
	_rows   = down(2 * ABOVE, @[]);
	_more   = note(@"");
	_view   = card(@[line(title(name), _number), _rows, _more]);
	_more.hidden = YES;
	_ground = [UIView new];
	_ground.backgroundColor    = [UIColor colorWithRed:0.169 green:0.169 blue:0.184 alpha:1];
	_ground.layer.cornerRadius = 9;
	_ground.translatesAutoresizingMaskIntoConstraints = NO;
	[_view addGestureRecognizer:[[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(tapped:)]];
	return self;
}

- (void)show:(NSArray<NSArray<NSString *> *> *)rows
{
	_many = (int)rows.count;
	fill(_rows, rows);
}

- (void)choose:(int)n
{
	UIView *row = _rows.arrangedSubviews[(NSUInteger)n];
	if (_ground.superview == row) return;
	[_ground removeFromSuperview];
	[row insertSubview:_ground atIndex:0];
	[NSLayoutConstraint activateConstraints:@[
		[_ground.topAnchor constraintEqualToAnchor:row.topAnchor constant:-ABOVE],
		[_ground.bottomAnchor constraintEqualToAnchor:row.bottomAnchor constant:ABOVE],
		[_ground.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:-ABOVE],
		[_ground.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:ABOVE],
	]];
}

- (void)tapped:(UITapGestureRecognizer *)tap
{
	const CGPoint at = [tap locationInView:_rows];
	for (int i = 0; i < _many; i++) {
		const CGRect row = _rows.arrangedSubviews[(NSUInteger)i].frame;
		if (at.y < CGRectGetMinY(row) - ABOVE || at.y >= CGRectGetMaxY(row) + ABOVE) continue;
		if (self.picks) self.picks(i);
		return;
	}
}

@end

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
	UILabel     *_what, *_which, *_hint;
	UIView      *_pictureCard, *_hintCard;	/* the second one when there is no record */
	PlayKeys    *_keys;
	ChoiceList  *_calls;
	struct status_snap *_snap;		/* the disks and the buffers at one moment, or NULL */
	BOOL         _took, _taking;		/* one was asked for; its answers are not here yet */
	FileView    *_file;
	UILabel     *_path, *_bytes, *_fault;
	UIView      *_fileCard, *_faultCard;	/* the second one when kappara's answers could not be read */
	PlayKeys    *_key;
	ChoiceList  *_files;
}

- (NSString *)name   { return @"Files"; }
- (NSString *)symbol { return @"internaldrive"; }
- (NSArray<NSString *> *)views { return @[@"Stack", @"Flow", @"Snapshot"]; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	NSMutableArray<DiskCard *> *disks = [NSMutableArray array];
	NSMutableArray<UIView *> *cards = [NSMutableArray array];
	if (view == 1) return [self callCards];
	if (view == 2) return [self fileCards];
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
	_keys.records = ^{ [me record]; };
	_calls        = [[ChoiceList alloc] initWithName:@"Calls"];
	_calls.picks  = ^(int call) { [me choose:call step:1]; };
	[self showNothing];
	return @[_hintCard, _pictureCard, _keys.view, _calls.view];
}

/* The third view: a file as a drawing; the key for another snapshot; and the list of all files on disks. */
- (NSArray<UIView *> *)fileCards
{
	__weak FilesPage *me = self;
	_file        = [FileView new];
	_file.picks  = ^(int file) { [me pick:file]; };
	_path        = title(@"");
	_path.lineBreakMode = NSLineBreakByTruncatingMiddle;
	_bytes       = label(15, UIFontWeightRegular, quiet_colour());
	_fileCard    = card(@[line(_path, _bytes), _file]);
	_fault       = note(@"The lists of kappara could not be read.  Tap Snapshot for another try.");
	_faultCard   = card(@[_fault]);
	_key         = [[PlayKeys alloc] initWithName:@"Snapshot"];
	_key.records = ^{ [me snapshot]; };
	_files       = [[ChoiceList alloc] initWithName:@"Files on disks"];
	_files.picks = ^(int file) { [me pickInList:file]; };
	[_key only:nil];
	[self showNothing];
	return @[_faultCard, _fileCard, _key.view, _files.view];
}

/* Is this card in the view that is on the display?  The dashboard hides the other ones. */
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
	[self showKey];
	if (!_took && is_seen(_key.view)) [self snapshot];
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

/* From a test: the key of the view that one sees. */
- (void)recordPressed
{
	if (is_seen(_key.view)) [self snapshot];
	else [self record];
}

/* The answer has what was written down before.  Nobody asked for that; but this look begins a new record. */
- (void)record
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
	[_calls show:rows];
	for (int i = 0; i < n; i++) {
		NSMutableAttributedString *does = [NSMutableAttributedString new];
		[does appendAttributedString:part(@(_record.call[i].who), UIFontWeightSemibold)];
		[does appendAttributedString:part([@"  " stringByAppendingString:@(_record.call[i].asks)], UIFontWeightRegular)];
		((DashboardRow *)_calls.rows.arrangedSubviews[(NSUInteger)i]).left.attributedText = does;
	}
	/* kappara has room for so many, and then it writes no more down. */
	_calls.number.text = [NSString stringWithFormat:_record.full ? @"%d, full" : @"%d", n];
	[_picture take:n ? &_record : NULL];
	if (n) [self choose:0 step:1];
	else [self showKeys];
}

/* ---- one step after the other ---------------------------------------- */

- (void)choose:(int)call step:(int)step
{
	const struct status_call *c = &_record.call[call];
	_call = call;
	_step = step;
	_what.text  = @(c->title);
	_which.text = [NSString stringWithFormat:@"call %d of %d", call + 1, _record.calls];
	[_picture show:call step:step];
	[_calls choose:call];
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

- (void)showKeys
{
	const BOOL on = self.machine.isOn, records = self.records, shows = _record.calls > 0;
	[_keys back:[self can:-1] on:(on && !_waits && records) || [self can:1]
	       word:records ? @"Recording"
	          : shows ? [NSString stringWithFormat:@"step %d of %d", _step, _record.call[_call].steps] : nil];
	[_keys record:on now:records];
	_hintCard.hidden    = shows;
	_pictureCard.hidden = _calls.view.hidden = !shows;
	_hint.text = records ? @"kappara writes down each read and write of a file now.  Tap Done, type a command, and come "
	                        "back.  Then tap the arrow to the right."
	           : _why ? _why
	           : @"Tap Record, then Done, and type a command that reads or writes a file.  Back here, each tap on the "
	              "arrow to the right is one step.";
}

- (BOOL)begins { return _waits || _taking; }

/* ---- one file and its blocks ----------------------------------------- */

/* The path of the file that was chosen last.  The dashboard is a new one each time that it is opened, and this stays. */
static NSString *picked;

/* kappara answers one question after the other. */
- (void)snapshot
{
	__weak FilesPage *me = self;
	__block NSString *buffers, *extents;
	if (_taking || !self.onDisplay || !self.machine.isOn) return;
	_took = _taking = YES;
	[self.machine buffers:^(NSString *text) { buffers = text; }];
	[self.machine extents:^(NSString *text) { extents = text; }];
	[self.machine layers:^(NSString *text) { [me tookBuffers:buffers extents:extents layers:text]; }];
	[self showKey];
}

- (void)tookBuffers:(NSString *)buffers extents:(NSString *)extents layers:(NSString *)layers
{
	NSDateFormatter *clock = [NSDateFormatter new];
	_taking = NO;
	if (!self.machine.isOn) return;
	[clock setLocalizedDateFormatFromTemplate:@"jmmss"];
	[_key only:[clock stringFromDate:[NSDate date]]];
	[self showSnapshot:buffers && extents && layers
	                   ? status_snap(buffers.UTF8String, extents.UTF8String, layers.UTF8String) : NULL];
	_faultCard.hidden = _snap != NULL;
}

/* Another snapshot, or none. */
- (void)showSnapshot:(struct status_snap *)s
{
	struct status_snap *old = _snap;
	_snap = s;
	_fileCard.hidden = _files.view.hidden = !s;
	if (s) {
		NSMutableArray<NSArray<NSString *> *> *rows = [NSMutableArray array];
		for (int i = 0; i < s->files; i++) {
			const struct status_file *f = &s->file[i];
			[rows addObject:@[@(f->path), f->blocks ? [NSString stringWithFormat:@"%ld of %ld in memory", f->held, f->blocks]
			                                        : @"no block"]];
		}
		[_files show:rows];
		_files.number.text = count(s->files + s->more);
		_files.more.hidden = !s->more;
		_files.more.text   = [NSString stringWithFormat:@"Files that have no room here: %d.", s->more];
		const int file = picked ? status_file_named(s, picked.UTF8String) : -1;
		[self pick:file < 0 ? status_first_file(s) : file];
	} else {
		[_file show:NULL file:0];
	}
	free(old);
	[self showKey];
}

- (void)pick:(int)file
{
	struct status_part part[3];
	status_parts(part, _snap, file);
	picked = @(_snap->file[file].path);
	_path.text  = picked;
	_bytes.text = @(part[1].has);
	[_file show:_snap file:file];
	[_files choose:file];
}

/* The list stands under the picture, and can be long.  So the picture comes back to where one sees it. */
- (void)pickInList:(int)file
{
	UIView *v = _fileCard;
	[self pick:file];
	while (v && ![v isKindOfClass:UIScrollView.class]) v = v.superview;
	UIScrollView *scroll = (UIScrollView *)v;
	[scroll setContentOffset:CGPointMake(0, -scroll.adjustedContentInset.top) animated:YES];
}

- (void)showKey { [_key record:self.machine.isOn && !_taking now:NO]; }

- (void)dealloc
{
	[_file show:NULL file:0];		/* it can be there a moment longer */
	free(_snap);
}

/* ---- kappara is off -------------------------------------------------- */

- (void)showNothing
{
	self.sub = @"kappara is off";
	_layersCard.hidden = YES;
	_record.calls = 0;
	_why = nil;
	[self showRecord];
	_took = NO;
	_faultCard.hidden = YES;
	[_key only:nil];
	[self showSnapshot:NULL];
	[_layers show:NULL];
	for (DiskCard *p in _disks) p.view.hidden = YES;
	_driverCount.text = @"–";
	fill_numbers(_drivers, NULL, 0);
}

@end
