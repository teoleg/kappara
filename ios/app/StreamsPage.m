/*
 * ios/app/StreamsPage.m -- the screen Streams of the dashboard: the open streams as a drawing, and what
 * kappara can build streams from
 *
 * All of it is what /proc/streams said a second ago.
 */
#import "Pages.h"
#import "Charts.h"
#import "Parts.h"
#import "StreamsView.h"

@implementation StreamsPage {
	UILabel     *_open, *_about;
	StreamsView *_drawing;
	UIStackView *_queues;
	UIView      *_queueCard;		/* hidden when kappara has no such objects */

	UILabel     *_moduleCount, *_driverCount, *_diskCount;
	ChipsView   *_modules;
	UIStackView *_drivers, *_disks;
}

- (NSString *)name   { return @"Streams"; }
- (NSString *)symbol { return @"square.stack.3d.up.fill"; }
- (NSArray<NSString *> *)views { return @[@"Open", @"Modules and drivers"]; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	if (view) {
		_moduleCount = label(15, UIFontWeightRegular, quiet_colour());
		_driverCount = label(15, UIFontWeightRegular, quiet_colour());
		_diskCount   = label(15, UIFontWeightRegular, quiet_colour());
		_modules = [[ChipsView alloc] initWithFrame:CGRectZero];
		_drivers = down(7, @[]);
		_disks   = down(7, @[]);
		return @[
			card(@[line(title(@"Modules and drivers, by name"), _moduleCount), _modules,
			       note(@"These are the names that push takes.  Filled: on an open stream now.")]),
			card(@[line(title(@"Drivers, by number"), _driverCount), _drivers,
			       note(@"The number is what mknod takes, and what ll /dev shows.")]),
			card(@[line(title(@"Disk drivers, by number"), _diskCount), _disks]),
		];
	}
	_open    = label(15, UIFontWeightRegular, quiet_colour());
	_drawing = [[StreamsView alloc] initWithFrame:CGRectZero];
	_about   = note(@"");
	_queues  = down(8, @[]);
	UIStackView *kinds = stack(UILayoutConstraintAxisHorizontal, 14, @[
		swatch(piece_colour(PIECE_HEAD), @"Stream head"), swatch(piece_colour(PIECE_MODULE), @"Module"),
		swatch(piece_colour(PIECE_DRIVER), @"Driver"), [UIView new],
	]);
	_queueCard = card(@[title(@"Queues and messages"), _queues]);
	[self showNothing];
	return @[card(@[line(title(@"Open streams"), _open), kinds, _drawing, _about]), _queueCard];
}

/* The drawing remembers which kinds it has seen, so it gets every look. */
- (void)keep:(const struct status *)s changed:(const struct status_change *)c
{
	[_drawing show:s];
}

/* Numbers with their names, three in a row. */
static void numbered(UIStackView *rows, const struct status_driver *d, int n)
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

- (void)show:(const struct status *)s changed:(const struct status_change *)c
{
	if (!s->streams && !s->modules) {	/* a kappara that has no such list */
		[self showNothing];
		self.sub = @"kappara does not say";
		return;
	}
	NSString *open = [NSString stringWithFormat:s->streams_cut ? @"%d or more" : @"%d", s->open_streams];
	self.sub = [NSString stringWithFormat:s->more_streams ? @"%@ open, of more than %d kinds"
	                                      : s->streams == 1 ? @"%@ open, of %d kind" : @"%@ open, of %d kinds",
	                                      open, s->streams];
	_open.text = open;

	/* What the drawing shows, and of each multiplexor what it is: kappara's lines say which
	 * driver has streams linked under it. */
	NSMutableString *about = [NSMutableString stringWithString:@"One drawing for each kind of stream, "
		"however many are open.  A program writes at the top, and the driver is at the bottom."];
	int said[STATUS_STREAMS] = { 0 }, groups = 0;
	for (int i = 0; i < s->streams; i++) {
		const int group = s->stream[i].group;
		int linked = 0, k = 0;
		while (k < groups && said[k] != group) k++;
		if (!group || k < groups) continue;
		said[groups++] = group;
		const char *name = status_multiplexor(s, group, &linked);
		if (!name) continue;
		[about appendFormat:linked == 1 ? @"  %s is a multiplexor: several streams share it, and %d stream "
		                                   "is linked under it."
		                                : @"  %s is a multiplexor: several streams share it, and %d streams "
		                                   "are linked under it.", name, linked];
	}
	if (s->more_streams)
		[about appendFormat:@"  Open streams of other kinds, which this drawing has no room for: %d.",
		                    s->more_streams];
	if (s->streams_cut)
		[about appendString:@"  The list that came from kappara was not whole: its end is missing here."];
	_about.text = about;

	/* The kernel's objects that streams are made of (/proc/slabinfo): a head for each stream, a
	 * pair of queues for each piece of it, the messages that go through them, and what TCP
	 * knows of each connection. */
	NSMutableArray<NSArray<NSString *> *> *rows = [NSMutableArray array];
	for (NSArray<NSString *> *of in @[@[@"Stream heads in use", @"stream_head"],
	                                  @[@"Pairs of queues in use", @"queue"],
	                                  @[@"Messages in use", @"dblk_"],
	                                  @[@"TCP connections in use", @"tcp_tcb"]]) {
		const struct status_slab sum = status_objects(s, of[1].UTF8String);
		[rows addObject:@[of[0], [NSString stringWithFormat:@"%ld of %ld", sum.used, sum.all]]];
	}
	fill(_queues, rows);
	_queueCard.hidden = !s->slabs;

	NSMutableArray<NSString *> *names = [NSMutableArray array];
	NSMutableSet<NSString *> *used = [NSMutableSet set];
	for (int i = 0; i < s->modules; i++) [names addObject:@(s->module[i])];
	for (int i = 0; i < s->streams; i++)
		for (int k = 0; k < s->stream[i].pieces; k++) [used addObject:@(s->stream[i].piece[k])];
	[_modules show:names filled:used];
	_moduleCount.text = [NSString stringWithFormat:@"%d", s->modules];
	_driverCount.text = [NSString stringWithFormat:@"%d", s->drivers];
	_diskCount.text   = [NSString stringWithFormat:@"%d", s->disk_drivers];
	numbered(_drivers, s->driver, s->drivers);
	numbered(_disks, s->disk_driver, s->disk_drivers);
}

- (void)showNothing
{
	self.sub = @"kappara is off";
	_open.text = _moduleCount.text = _driverCount.text = _diskCount.text = @"–";
	_about.text = @"One drawing for each kind of stream, however many are open.";
	[_drawing clear];
	[_modules show:@[] filled:[NSSet set]];
	fill(_queues, @[]);
	_queueCard.hidden = YES;
	numbered(_drivers, NULL, 0);
	numbered(_disks, NULL, 0);
}

@end
