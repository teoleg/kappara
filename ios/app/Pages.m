/*
 * ios/app/Pages.m -- what all screens of the dashboard have in common
 */
#import "Pages.h"
#import "Charts.h"
#import "Parts.h"

@implementation DashboardPage

- (instancetype)initWithMachine:(Machine *)machine
{
	self = [super init];
	if (!self) return nil;
	_machine = machine;
	_sub = @"";
	return self;
}

- (NSString *)name    { return @""; }
- (NSString *)symbol  { return @""; }
- (UIImage *)picture  { return [UIImage systemImageNamed:self.symbol]; }
- (NSString *)heading { return self.name; }
- (UIView *)beside    { return nil; }
- (NSArray<NSString *> *)views { return @[self.name]; }
- (NSArray<UIView *> *)cards:(NSUInteger)view { return @[]; }
- (BOOL)fits          { return NO; }

- (void)keep:(const struct status *)s changed:(const struct status_change *)c {}
- (void)show:(const struct status *)s changed:(const struct status_change *)c {}
- (void)showNothing {}
- (void)tick {}

@end

@implementation DiskLine {
	UILabel   *_where, *_space;
	MeterView *_meter;
}

- (instancetype)initWithName:(UILabel *)where
{
	self = [super init];
	if (!self) return nil;
	_where = where;
	_space = label(15, UIFontWeightRegular, quiet_colour());
	_meter = [[MeterView alloc] initWithFrame:CGRectZero];
	_view  = hideable(down(8, @[line(_where, _space), _meter]));
	return self;
}

- (void)show:(const struct status_disk *)d more:(NSString *)more
{
	const long used = d->kb - d->free_kb;
	_where.text  = @(d->where);
	_space.text  = [NSString stringWithFormat:@"%@ of %@%@%@", size(used), size(d->kb), more,
	                used > d->kb * 0.9 ? @", almost full" : @""];
	_meter.share = d->kb ? (double)used / d->kb : 0;
}

@end

NSString *disks_there(const struct status *s)
{
	return [NSString stringWithFormat:s->disks == 1 ? @"%d disk" : @"%d disks", s->disks];
}

BOOL disk_in_memory(const struct status_disk *d) { return !strncmp(d->device, "ram", 3); }

void fill_numbers(UIStackView *rows, const struct status_driver *d, int n)
{
	const NSUInteger want = ((NSUInteger)n + 2) / 3;
	while (rows.arrangedSubviews.count < want)
		[rows addArrangedSubview:tiles(@[label(13.5, UIFontWeightRegular, text_colour()),
		                                 label(13.5, UIFontWeightRegular, text_colour()),
		                                 label(13.5, UIFontWeightRegular, text_colour())])];
	for (NSUInteger i = 0; i < rows.arrangedSubviews.count; i++) {
		UIStackView *row = (UIStackView *)rows.arrangedSubviews[i];
		row.hidden = i >= want;
		for (NSUInteger k = 0; k < 3 && !row.hidden; k++) {
			UILabel *l = (UILabel *)row.arrangedSubviews[k];
			const NSUInteger at = 3 * i + k;
			if (at >= (NSUInteger)n) {
				l.attributedText = nil;
				continue;
			}
			NSString *number = [NSString stringWithFormat:@"%d", d[at].number];
			NSMutableAttributedString *text = [[NSMutableAttributedString alloc]
				initWithString:[NSString stringWithFormat:@"%@  %s", number, d[at].name]
				    attributes:@{ NSFontAttributeName: l.font, NSForegroundColorAttributeName: text_colour() }];
			[text addAttribute:NSForegroundColorAttributeName value:quiet_colour()
			             range:NSMakeRange(0, number.length)];
			l.attributedText = text;
		}
	}
}
