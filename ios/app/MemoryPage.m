/*
 * ios/app/MemoryPage.m -- the screen Memory of the dashboard: memory, files and disk; the kernel's objects
 */
#import "Pages.h"
#import "Charts.h"
#import "Parts.h"

/* The table of the kernel's objects: after the kind how big one is, how many are in use, and
 * the memory that all of them have. */
#define SLAB_COLUMNS @[@50, @90, @56]

/* What the card Files shows of one file system. */
@interface DiskPart : NSObject
@property (nonatomic) UIView      *view;
@property (nonatomic) UILabel     *called, *space, *on;
@property (nonatomic) MeterView   *meter;
@end

@implementation DiskPart
@end

@implementation MemoryPage {
	UILabel     *_ram;
	MeterView   *_ramMeter;
	LoadView    *_chart;
	UIStackView *_memory, *_disks, *_totals;
	NSMutableArray<DiskPart *> *_parts;	/* one for each file system that was seen */
	UIView      *_homeDisk;
	UILabel     *_read, *_written;

	UILabel     *_slabSum;
	UIStackView *_slabs;
}

- (NSString *)name   { return @"Memory"; }
- (NSString *)symbol { return @"memorychip"; }
- (NSArray<NSString *> *)views { return @[@"Memory", @"Kernel"]; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	if (view) {
		_slabSum = label(15, UIFontWeightRegular, quiet_colour());
		_slabs   = down(8, @[]);
		return @[card(@[line(title(@"Kernel objects (slab)"), _slabSum),
		                table_head(SLAB_COLUMNS, @[@"Kind", @"Each", @"In use", @"Memory"]), _slabs])];
	}
	_ram      = label(15, UIFontWeightRegular, quiet_colour());
	_ramMeter = [[MeterView alloc] initWithFrame:CGRectZero];
	UILabel *past = label(13, UIFontWeightRegular, text_colour());
	past.text = @"In use, the last minute";
	_chart = [[LoadView alloc] initWithFrame:CGRectZero];
	[_chart.heightAnchor constraintEqualToConstant:104].active = YES;
	_chart.isAccessibilityElement = YES;
	_memory = down(8, @[]);
	UIView *memory = card(@[down(8, @[line(title(@"Memory"), _ram), _ramMeter]), down(8, @[past, _chart]),
	                        _memory]);

	_parts = [NSMutableArray array];
	_disks = down(16, @[]);
	UIView *files = card(@[title(@"Files"), _disks]);

	_read    = label(22, UIFontWeightSemibold, text_colour());
	_written = label(22, UIFontWeightSemibold, text_colour());
	_totals  = down(8, @[]);
	_homeDisk = card(@[title(@"Disk of /home"),
	                   tiles(@[tile(@"Read now, a second", _read), tile(@"Written now, a second", _written)]),
	                   _totals]);
	[self showNothing];
	return @[memory, files, _homeDisk];
}

- (void)addDiskPart
{
	if (!_parts) _parts = [NSMutableArray array];
	DiskPart *p = [DiskPart new];
	p.called = label(15, UIFontWeightSemibold, text_colour());
	p.space  = label(15, UIFontWeightRegular, quiet_colour());
	p.on     = label(13, UIFontWeightRegular, quiet_colour());
	p.meter  = [[MeterView alloc] initWithFrame:CGRectZero];
	p.view   = hideable(down(8, @[line(p.called, p.space), p.meter, p.on]));
	[_parts addObject:p];
	[_disks addArrangedSubview:p.view];
}

- (void)keep:(const struct status *)s changed:(const struct status_change *)c
{
	[_chart addAmount:1024.0 * (s->ram_kb - s->ram_free_kb)];
}

- (void)show:(const struct status *)s changed:(const struct status_change *)c
{
	const long ram = s->ram_kb - s->ram_free_kb;
	NSString *in_use = [NSString stringWithFormat:@"%@ of %@", size(ram), size(s->ram_kb)];
	self.sub = [in_use stringByAppendingString:@" in use"];
	_ram.text = in_use;
	_ramMeter.share = s->ram_kb ? (double)ram / s->ram_kb : 0;
	_chart.accessibilityLabel = [NSString stringWithFormat:@"Memory in use in the last minute, now %@",
	                                                       size(ram)];
	fill(_memory, @[
		@[@"Free", [NSString stringWithFormat:@"%@, %ld pages", size(s->ram_free_kb), s->pages_free]],
		@[@"Kernel objects", [NSString stringWithFormat:@"%ld, %@", s->objects, size(s->objects_kb)]],
		@[@"Language model, extra", s->model_kb ? size(s->model_kb) : @"not there"],
	]);

	/* Every file system that is mounted.  The two that every kappara has get a word of what
	 * they are for; one that lives in memory is gone after a restart. */
	const struct status_disk *home = NULL;
	int at = -1;
	while (_parts.count < (NSUInteger)s->disks) [self addDiskPart];
	for (NSUInteger i = 0; i < _parts.count; i++) {
		DiskPart *p = _parts[i];
		p.view.hidden = i >= (NSUInteger)s->disks;
		if (p.view.hidden) continue;
		const struct status_disk *d = &s->disk[i];
		const long full = d->kb - d->free_kb;
		if (!strcmp(d->where, "/home")) {
			home = d;
			at = (int)i;
		}
		p.called.text = !strcmp(d->where, "/home") ? @"Your files, /home"
		              : !strcmp(d->where, "/usr/bin") ? @"Programs, /usr/bin" : @(d->where);
		p.space.text  = [NSString stringWithFormat:@"%@ of %@%@", size(full), size(d->kb),
		                 d->kb && full > d->kb * 0.9 ? @", almost full" : @""];
		p.meter.share = d->kb ? (double)full / d->kb : 0;
		p.on.text     = [NSString stringWithFormat:@"%s, %s%s", d->device, d->type,
		                 strncmp(d->device, "ram", 3) ? "" : ", in memory"];
	}

	/* kappara counts blocks of 4096 bytes. */
	_homeDisk.hidden = !home;
	if (home) {
		_read.text    = c ? bytes(4096 * c->read[at]) : @"–";
		_written.text = c ? bytes(4096 * c->written[at]) : @"–";
		fill(_totals, @[
			@[@"Read, total", [NSString stringWithFormat:@"%@, %.0f blocks", bytes(4096 * home->read),
			                                             home->read]],
			@[@"Written, total", [NSString stringWithFormat:@"%@, %.0f blocks", bytes(4096 * home->written),
			                                                home->written]],
		]);
	}

	NSMutableArray<NSArray<NSString *> *> *rows = [NSMutableArray array];
	long kb = 0;
	for (int i = 0; i < s->slabs; i++) {
		const struct status_slab *b = &s->slab[i];
		kb += b->kb;
		[rows addObject:@[@(b->name), [NSString stringWithFormat:@"%ld B", b->each],
		                  [NSString stringWithFormat:@"%ld of %ld", b->used, b->all], size(b->kb)]];
	}
	_slabSum.text = size(kb);
	fill_table(_slabs, SLAB_COLUMNS, rows);
}

- (void)showNothing
{
	self.sub = @"kappara is off";
	_ram.text = _read.text = _written.text = _slabSum.text = @"–";
	_ramMeter.share = 0;
	[_chart clear];
	fill(_memory, @[]);
	fill(_totals, @[]);
	fill_table(_slabs, SLAB_COLUMNS, @[]);
	for (DiskPart *p in _parts) p.view.hidden = YES;
}

@end
