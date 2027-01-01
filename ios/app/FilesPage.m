/*
 * ios/app/FilesPage.m -- the screen Files of the dashboard: what a read goes through, each disk that is
 * mounted, and the disk drivers
 *
 * No name of a directory, a file system, a disk or a driver is written here.  They are what /proc/layers,
 * /proc/mounts and /proc/streams said a second ago.
 */
#import "Pages.h"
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
	BOOL         _asked;			/* for the layers, and the answer is not here yet */
	NSArray<DiskCard *> *_disks;		/* for each that there may be; what is not there is hidden */
	UILabel     *_driverCount;
	UIStackView *_drivers;
}

- (NSString *)name   { return @"Files"; }
- (NSString *)symbol { return @"internaldrive"; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	NSMutableArray<DiskCard *> *disks = [NSMutableArray array];
	NSMutableArray<UIView *> *cards = [NSMutableArray array];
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

	/* This comes only while the screen is on the display, and so does the question. */
	if (_asked) return;
	_asked = YES;
	__weak FilesPage *me = self;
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

- (void)showNothing
{
	self.sub = @"kappara is off";
	_layersCard.hidden = YES;
	[_layers show:NULL];
	for (DiskCard *p in _disks) p.view.hidden = YES;
	_driverCount.text = @"–";
	fill_numbers(_drivers, NULL, 0);
}

@end
