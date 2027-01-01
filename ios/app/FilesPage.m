/*
 * ios/app/FilesPage.m -- the screen Files of the dashboard: what a read goes through, each disk that is
 * mounted, and the disk drivers; what is in the kernel's buffers
 *
 * No name of a directory, a file system, a disk, a driver or a kind of block is written here.  They are what
 * /proc/layers, /proc/mounts, /proc/streams and /proc/buf said a second ago.
 */
#import "Pages.h"
#import "BlocksView.h"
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

@implementation FilesPage {
	LayersView  *_layers;
	UIView      *_layersCard;		/* hidden until kappara has said them */
	UILabel     *_kinds, *_about;
	NSArray<DiskCard *> *_disks;		/* for each that there may be; what is not there is hidden */
	UILabel     *_driverCount;
	UIStackView *_drivers;
	BlocksView  *_blocks;
	UIView      *_blocksCard;		/* hidden likewise */
	UILabel     *_inMemory;
	BOOL         _asked[2];			/* for the drawing of each view, and the answer is not here yet */
}

- (NSString *)name   { return @"Files"; }
- (NSString *)symbol { return @"internaldrive"; }
- (NSArray<NSString *> *)views { return @[@"Layers", @"Blocks"]; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	NSMutableArray<DiskCard *> *disks = [NSMutableArray array];
	NSMutableArray<UIView *> *cards = [NSMutableArray array];
	if (view) {
		_blocks     = [BlocksView new];
		_inMemory   = label(15, UIFontWeightRegular, quiet_colour());
		_blocksCard = card(@[line(title(@"Buffers"), _inMemory), _blocks,
		                     note(@"Each square is one block of a disk that the kernel keeps in memory.  "
		                           "Tap on it to see what it is.")]);
		[self showNothing];
		return @[_blocksCard];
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
		[p.space show:d more:@""];
		p.on.text = [NSString stringWithFormat:@"%s, %s%s", d->device, d->type,
		             disk_in_memory(d) ? ", in memory" : ""];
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
	if (!_asked[0] && is_seen(_layersCard)) {
		_asked[0] = YES;
		[self.machine layers:^(NSString *text) { [me got:text]; }];
	}
	if (!_asked[1] && is_seen(_blocksCard)) {
		_asked[1] = YES;
		[self.machine buffers:^(NSString *text) { [me gotBuffers:text]; }];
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
	for (int i = 0; i < b.buffers; i++) full += b.block[i].uses > 0;
	_blocksCard.hidden = NO;
	_inMemory.text = [NSString stringWithFormat:@"%d blocks in memory", full];
	[_blocks show:&b];
}

- (void)showNothing
{
	self.sub = @"kappara is off";
	_layersCard.hidden = _blocksCard.hidden = YES;
	[_layers show:NULL];
	[_blocks show:NULL];
	for (DiskCard *p in _disks) p.view.hidden = YES;
	_driverCount.text = @"–";
	fill_numbers(_drivers, NULL, 0);
}

@end
