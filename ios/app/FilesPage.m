/*
 * ios/app/FilesPage.m -- the screen Files of the dashboard: what a read goes through, each disk that is
 * mounted, and the disk drivers; what is in the kernel's buffers, a map of each disk, and the way of each block
 * that programs asked for
 *
 * No name of a directory, a file system, a disk, a driver or a kind of block is written here.  They are what
 * /proc/layers, /proc/mounts, /proc/streams, /proc/buf, /proc/extents and /proc/bio said.
 */
#import "Pages.h"
#import "BlocksView.h"
#import "Charts.h"
#import "LayersView.h"
#import "MapView.h"
#import "Parts.h"
#import "PlayView.h"

/* The card of one disk. */
@interface DiskCard : NSObject
@property (nonatomic) UIView      *view;
@property (nonatomic) DiskLine    *space;
@property (nonatomic) UILabel     *on, *read, *written;
@property (nonatomic) UIStackView *totals;
@end

@implementation DiskCard
@end

@implementation FilesPage {
	LayersView  *_layers;
	UIView      *_layersCard;		/* hidden until kappara has said them */
	UILabel     *_kinds, *_about;
	NSArray<DiskCard *> *_disks;		/* for each that there may be; what is not there is hidden */
	UILabel     *_driverCount;
	UIStackView *_drivers;
	BlocksView  *_blocks;
	MapView     *_map;
	UIView      *_blocksCard, *_mapCard;	/* hidden likewise */
	UILabel     *_inMemory;
	struct status_buf _buf;			/* what was in the buffers a second ago */
	BOOL         _mapped;			/* kappara has said what the disks have */
	BOOL         _asked[3];			/* for the layers, the buffers, the map; the answer is not here yet */
	PlayKeys    *_keys;
	PlayView    *_play;			/* has the last record */
	UIView      *_playCard;			/* in the place of both others, while that plays */
	BOOL         _took;			/* there is a record, maybe one without a block */
	BOOL         _waits, _plays;		/* for the record; and that plays */
	int          _said;			/* the step that the word beside the key tells of */
}

- (NSString *)name   { return @"Files"; }
- (NSString *)symbol { return @"internaldrive"; }
- (NSArray<NSString *> *)views { return @[@"Layers", @"Blocks"]; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	NSMutableArray<DiskCard *> *disks = [NSMutableArray array];
	NSMutableArray<UIView *> *cards = [NSMutableArray array];
	if (view) {
		UILabel *bright = label(15, UIFontWeightRegular, quiet_colour());
		__weak FilesPage *me = self;
		_blocks     = [BlocksView new];
		_inMemory   = label(15, UIFontWeightRegular, quiet_colour());
		_blocksCard = card(@[line(title(@"Buffers"), _inMemory), _blocks,
		                     note(@"Each square is one block of a disk that the kernel keeps in memory.  "
		                           "Tap on it to see what it is.")]);
		_blocks.tapped = ^{ [me ring]; };
		_map        = [MapView new];
		bright.text = @"bright: also in memory";
		_mapCard    = card(@[line(title(@"Disks"), bright), _map,
		                     note([NSString stringWithFormat:@"A disk in %d parts.  The colour says what most of the "
		                           "blocks in use there are for.  Empty: all of them are free.", MAP_PARTS])]);
		_play         = [[PlayView alloc] initWithFrame:CGRectZero];
		_play.drew    = ^{ [me drew]; };
		_playCard     = card(@[_play]);
		_keys         = [[PlayKeys alloc] initWithName:@"Record"];
		_keys.plays   = ^{ [me playPressed]; };
		_keys.records = ^{ [me recordPressed]; };
		[self showNothing];
		return @[_playCard, _blocksCard, _keys.view, _mapCard];
	}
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
	if (_plays && !is_seen(_playCard)) [self backToNow];	/* the other view was chosen */
	[self showKeys];
	if (!_asked[0] && is_seen(_layersCard)) {
		_asked[0] = YES;
		[self.machine layers:^(NSString *text) { [me got:text]; }];
	}
	if (!_asked[1] && !_plays && is_seen(_blocksCard)) {
		_asked[1] = YES;
		[self.machine buffers:^(NSString *text) { [me gotBuffers:text]; }];
	}
	if (!_asked[2] && !_plays && is_seen(_mapCard)) {
		_asked[2] = YES;
		[self.machine extents:^(NSString *text) { [me gotExtents:text]; }];
	}
}

- (void)got:(NSString *)text
{
	struct status_layers l;
	_asked[0] = NO;
	if (!self.machine.isOn || !text || !status_layers(&l, text.UTF8String)) return;
	_layersCard.hidden = NO;
	_kinds.text = [NSString stringWithFormat:@"%d", l.kinds + l.more];
	_about.text = [@"A program calls the layer at the top.  Under each name stands the kernel's function that "
		"reads there.  Without an arrow down, nothing can be written." stringByAppendingString:l.more
		? [NSString stringWithFormat:@"  Kinds that have no room here: %d.", l.more] : @""];
	[_layers show:&l];
}

- (void)gotBuffers:(NSString *)text
{
	struct status_buf b;
	int full = 0;
	_asked[1] = NO;
	if (!self.machine.isOn || !text || !status_buf(&b, text.UTF8String)) return;
	_buf = b;
	for (int i = 0; i < b.buffers; i++) full += b.block[i].uses > 0;
	_inMemory.text = [NSString stringWithFormat:@"%d blocks in memory", full];
	[_blocks show:&b];
	[self showCards];
}

/* It was asked for right after the buffers, so both tell of the same moment. */
- (void)gotExtents:(NSString *)text
{
	struct status_extents e;
	_asked[2] = NO;
	if (!self.machine.isOn || !text || !_buf.buffers || !status_extents(&e, &_buf, text.UTF8String)) return;
	_mapped = YES;
	[_map show:&e with:&_buf];
	[self ring];
	[self showCards];
}

- (void)ring { [_map ring:_blocks.chosenBlock]; }

/* Either how it is now, or the record. */
- (void)showCards
{
	_playCard.hidden   = !_plays;
	_blocksCard.hidden = _plays || !_buf.buffers;
	_mapCard.hidden    = _plays || !_mapped;
}

/* ---- the record ------------------------------------------------------ */

/* When Record was tapped last, or nil.  One closes the dashboard then, to type a command, and when it is opened again it
 * is a new one.  So this is not a part of it. */
static NSDate *began;

/* kappara writes down what programs do with blocks, if it was not started again since. */
- (BOOL)records { return began && self.machine.onFor >= -began.timeIntervalSinceNow; }

/* Beside Play stands how far it is, or how many blocks the record has.  kappara writes down no more than
 * STATUS_STEPS. */
- (void)showKeys
{
	const BOOL on = self.machine.isOn, records = self.records;
	const int blocks = _play.steps;
	NSString *word = nil;
	_said = _play.step;
	if (_plays) word = [NSString stringWithFormat:@"block %d of %d", _said, blocks];
	else if (records) word = @"Recording";
	else if (_took && !blocks) word = @"no blocks";
	else if (_took) word = [NSString stringWithFormat:@"%d block%s%s", blocks, blocks == 1 ? "" : "s",
	                                                  blocks == STATUS_STEPS ? ", full" : ""];
	[_keys play:on && !_waits && (_plays || records || (_took && blocks)) goes:_plays && !_play.stands word:word];
	[_keys record:on now:records];
}

/* The answer has what was written down before.  Nobody asked for that; but this look begins a new record. */
- (void)recordPressed
{
	if (_waits || !self.onDisplay || !self.machine.isOn) return;
	if (_plays) [self backToNow];
	_took = NO;
	began = [NSDate date];
	[self.machine blocks:^(NSString *text) { (void)text; }];
	[self showKeys];
}

- (void)playPressed
{
	if (_waits || !self.onDisplay || !self.machine.isOn) return;
	if (_plays) _play.stands = !_play.stands;
	else if (self.records) [self take];
	else if (_took && _play.steps) [self replay];
	if (_plays && _play.stands)		/* for tools/test-app.sh */
		fprintf(stderr, "\nfiles: stands at block %d of %d\n", _play.step, _play.steps);
	[self showKeys];
}

/* kappara answers one question after the other.  The first look ends the record; the others are for what goes with it. */
- (void)take
{
	NSMutableArray<NSString *> *all = [NSMutableArray array];
	__weak FilesPage *me = self;
	void (^then)(NSString *) = ^(NSString *text) {
		[all addObject:text ? text : @""];
		if (all.count == 4) [me took:all];
	};
	_waits = YES;
	[self.machine blocks:then];
	[self.machine buffers:then];
	[self.machine extents:then];
	[self.machine layers:then];
}

- (void)took:(NSArray<NSString *> *)says
{
	static struct status_bio r;
	static struct status_buf b;
	static struct status_extents e;
	static struct status_layers l;
	_waits = NO;
	began  = nil;
	if (self.machine.isOn && status_buf(&b, says[1].UTF8String) && status_bio(&r, &b, says[0].UTF8String)
	    && status_extents(&e, &b, says[2].UTF8String) && status_layers(&l, says[3].UTF8String)) {
		_took = YES;
		[_play take:&r kinds:&b layers:&l maps:&e];
		fprintf(stderr, "\nfiles: plays %d blocks\n", r.steps);	/* for tools/test-app.sh */
		if (r.steps && self.onDisplay && is_seen(_playCard)) [self replay];
	}
	[self showKeys];
}

- (void)replay
{
	_plays = YES;
	[self showCards];
	[_play play];
}

- (void)backToNow
{
	_plays = NO;
	[_play stop];
	[_keys bar:0];
	[self showCards];
	[self showKeys];
}

- (void)drew
{
	if (!_plays) return;
	[_keys bar:_play.done];
	if (_play.done >= 1) [self backToNow];
	else if (_play.step != _said) [self showKeys];
}

- (BOOL)begins { return _waits || (_plays && !_play.drawn); }

/* Nothing plays that nobody can see. */
- (void)setOnDisplay:(BOOL)on
{
	super.onDisplay = on;
	if (!on && _plays) [self backToNow];
	[self showKeys];
}

/* ---- kappara is off -------------------------------------------------- */

- (void)showNothing
{
	self.sub = @"kappara is off";
	_layersCard.hidden = YES;
	_buf.buffers = 0;
	_mapped = _took = NO;
	[self backToNow];
	[_layers show:NULL];
	[_blocks show:NULL];
	[_map show:NULL with:NULL];
	for (DiskCard *p in _disks) p.view.hidden = YES;
	_driverCount.text = @"–";
	fill_numbers(_drivers, NULL, 0);
}

@end
