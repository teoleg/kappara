/*
 * ios/app/MemoryPage.m -- the screen Memory of the dashboard: what is in use; the kernel's objects
 */
#import "Pages.h"
#import "Charts.h"
#import "Parts.h"

/* The table of the kernel's objects: after the kind how big one is, how many are in use, and
 * the memory that all of them have. */
#define SLAB_COLUMNS @[@50, @90, @56]

@implementation MemoryPage {
	UILabel     *_ram;
	MeterView   *_ramMeter;
	LoadView    *_chart;
	UIStackView *_memory;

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
	[_chart.heightAnchor constraintEqualToConstant:104 * screen_scale()].active = YES;
	_chart.isAccessibilityElement = YES;
	_memory = down(8, @[]);
	UIView *memory = card(@[down(8, @[line(title(@"Memory"), _ram), _ramMeter]), down(8, @[past, _chart]),
	                        _memory]);

	[self showNothing];
	return @[memory];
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
	_ram.text = _slabSum.text = @"–";
	_ramMeter.share = 0;
	[_chart clear];
	fill(_memory, @[]);
	fill_table(_slabs, SLAB_COLUMNS, @[]);
}

@end
