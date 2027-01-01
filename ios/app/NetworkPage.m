/*
 * ios/app/NetworkPage.m -- the screen Network of the dashboard: the traffic of each interface; who is
 * connected, and the door for other computers
 */
#import "Pages.h"
#import "Dashboard.h"
#import "Charts.h"
#import "Parts.h"

/* What the screen shows of one interface: a card of its own. */
@interface NetPart : NSObject
@property (nonatomic) NSString    *of;		/* eth0 */
@property (nonatomic) UIView      *view;
@property (nonatomic) UIStackView *rows;
@property (nonatomic) UILabel     *called, *address, *received, *sent;
@property (nonatomic) LoadView    *chart;
@end

@implementation NetPart
@end

@implementation NetworkPage {
	UIStackView *_nets, *_network;
	NSMutableArray<NetPart *> *_parts;	/* one for each interface that was seen */

	UIStackView *_services, *_peers, *_drops, *_neighbours;
	UIView      *_between;
	UILabel     *_window, *_more;
	UILabel     *_segmentsIn, *_segmentsOut, *_again, *_neighbourCount;
	UISwitch    *_guests;
	UILabel     *_guestText, *_guestLines;
}

- (NSString *)name   { return @"Network"; }
- (NSString *)symbol { return @"arrow.up.arrow.down"; }
- (NSArray<NSString *> *)views { return @[@"Traffic", @"Connections"]; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	if (!view) {
		_parts   = [NSMutableArray array];
		_nets    = down(12, @[]);
		_network = down(8, @[]);
		[self showNothing];
		return @[_nets, card(@[_network])];
	}
	_services = down(8, @[]);
	_peers    = down(10, @[]);
	_between  = rule();
	_window   = note(@"Window: how much TCP may send at once.");
	_more     = note(@"");
	UIView *services = card(@[title(@"Services"), _services, _between, _window, _peers, _more]);

	_segmentsIn  = label(22, UIFontWeightSemibold, text_colour());
	_segmentsOut = label(22, UIFontWeightSemibold, text_colour());
	_again       = label(22, UIFontWeightSemibold, text_colour());
	_drops       = down(8, @[]);
	UIView *counts = card(@[title(@"TCP and IP, since kappara started"),
	                        tiles(@[tile(@"Segments in", _segmentsIn), tile(@"Segments out", _segmentsOut),
	                                tile(@"Sent again", _again)]),
	                        _drops]);

	_neighbourCount = label(15, UIFontWeightRegular, quiet_colour());
	_neighbours     = down(10, @[]);
	UIView *neighbours = card(@[line(title(@"Neighbours (ARP)"), _neighbourCount), _neighbours]);

	_guests = [UISwitch new];
	_guests.onTintColor = accent_colour();
	_guests.accessibilityLabel = @"Let other computers in";
	[_guests addTarget:self action:@selector(guestsChanged) forControlEvents:UIControlEventValueChanged];
	[_guests setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
	UIStackView *top = across(@[title(@"Let other computers in"), _guests]);
	top.alignment = UIStackViewAlignmentCenter;
	_guestText  = note(@"");
	/* What to type on the other computer, in letters of one width as in a terminal. */
	_guestLines = words(13, text_colour());
	_guestLines.font = [UIFont monospacedSystemFontOfSize:13 * text_scale() weight:UIFontWeightRegular];
	[self showNothing];
	[self showGuests:NO];
	return @[services, counts, neighbours, card(@[top, _guestText, _guestLines])];
}

/* One more interface: its picture of the last minute, like the processor's, what it carries
 * now, and under them what it carried since kappara started. */
- (void)addNetPart
{
	if (!_parts) _parts = [NSMutableArray array];
	NetPart *p = [NetPart new];
	p.called   = title(@"");
	p.address  = label(15, UIFontWeightRegular, quiet_colour());
	p.received = label(22, UIFontWeightSemibold, text_colour());
	p.sent     = label(22, UIFontWeightSemibold, text_colour());
	p.chart    = [[LoadView alloc] initWithFrame:CGRectZero];
	[p.chart.heightAnchor constraintEqualToConstant:104 * screen_scale()].active = YES;
	p.chart.isAccessibilityElement = YES;
	p.rows = down(8, @[]);
	p.view = card(@[line(p.called, p.address), p.chart,
	                tiles(@[tile_of(@"In now, a second", accent_colour(), p.received),
	                        tile_of(@"Out now, a second", second_colour(), p.sent)]),
	                p.rows]);
	[_parts addObject:p];
	[_nets addArrangedSubview:p.view];
}

/* Each interface by itself.  What kappara sends to 127.0.0.1, as load does, is on lo0 and never
 * on the network card: one sum of all would hide that. */
- (void)keep:(const struct status *)s changed:(const struct status_change *)c
{
	while (_parts.count < (NSUInteger)s->nets) [self addNetPart];
	for (NSUInteger i = 0; i < (NSUInteger)s->nets; i++) {
		NetPart *p = _parts[i];
		if (![p.of isEqualToString:@(s->net[i].name)]) {	/* another one stands here now */
			p.of = @(s->net[i].name);
			[p.chart clear];
		}
		if (c) [p.chart addReceived:c->in[i] sent:c->out[i]];
	}
}

- (void)show:(const struct status *)s changed:(const struct status_change *)c
{
	const struct status_net *up = NULL;
	for (NSUInteger i = 0; i < _parts.count; i++) {
		NetPart *p = _parts[i];
		p.view.hidden = i >= (NSUInteger)s->nets;
		if (p.view.hidden) continue;
		const struct status_net *n = &s->net[i];
		const BOOL own = !strncmp(n->name, "lo", 2);	/* kappara to itself */
		if (!own && n->ip[0] && !up) up = n;
		p.called.text  = p.of;
		p.address.text = !n->ip[0] ? @"no address"
		               : own ? [NSString stringWithFormat:@"%s, kappara to itself", n->ip] : @(n->ip);
		p.received.text = c ? bytes(c->in[i]) : @"–";
		p.sent.text     = c ? bytes(c->out[i]) : @"–";
		p.chart.accessibilityLabel = [NSString stringWithFormat:
			@"Traffic of %s in the last minute, now %@ in and %@ out a second",
			n->name, bytes(c ? c->in[i] : 0), bytes(c ? c->out[i] : 0)];
		/* kappara counts these since it started; nothing is stored here. */
		fill(p.rows, @[
			@[@"In, total", [NSString stringWithFormat:@"%@, %.0f packets", bytes(n->in), n->packets_in]],
			@[@"Out, total", [NSString stringWithFormat:@"%@, %.0f packets", bytes(n->out), n->packets_out]],
			@[@"Mask", n->mask[0] ? @(n->mask) : @"–"],
			@[@"Packets now, a second", c ? [NSString stringWithFormat:@"%.0f in, %.0f out",
			                                 c->packets_in[i], c->packets_out[i]] : @"–"],
			@[@"Biggest packet", n->mtu ? [NSString stringWithFormat:@"%d bytes", n->mtu] : @"–"],
		]);
	}
	self.sub = up ? [NSString stringWithFormat:@"Up.  %s has %s", up->name, up->ip] : @"No address yet";
	fill(_network, @[
		@[@"Router", s->gateway[0] ? @(s->gateway) : @"–"],
		@[@"Name server", s->dns[0] ? @(s->dns) : @"–"],
	]);
	[self showConnections:s];
}

/* What waits for callers, who is connected, and what TCP and ARP know. */
- (void)showConnections:(const struct status *)s
{
	NSMutableArray<NSArray<NSString *> *> *services = [NSMutableArray array], *peers = [NSMutableArray array];
	for (int i = 0; i < s->ports; i++) {
		const char *program, *what = status_service(s->port[i], &program);
		const int now = s->connected[i];
		[services addObject:@[@(what), [NSString stringWithFormat:@"%s%sport %d, %@", program,
			program[0] ? ", " : "", s->port[i],
			now ? [NSString stringWithFormat:@"%d connected", now] : @"waits"]]];
	}
	if (!services.count) [services addObject:@[@"None", @""]];
	for (int i = 0; i < s->peers; i++) {
		const struct status_peer *p = &s->peer[i];
		[peers addObject:@[
			[NSString stringWithFormat:@"%s, port %d", p->peer, p->port],
			[@(p->state).lowercaseString stringByReplacingOccurrencesOfString:@"_" withString:@" "],
			[NSString stringWithFormat:@"round trip %d ms, window %@, %@", p->round_ms,
			 bytes((double)p->window),
			 p->waits ? [bytes((double)p->waits) stringByAppendingString:@" wait to be sent"]
			          : @"nothing waits"],
		]];
	}
	fill(_services, services);
	fill(_peers, peers);
	_peers.hidden = _between.hidden = _window.hidden = !peers.count;
	_more.hidden  = !s->more_peers;
	_more.text    = [NSString stringWithFormat:@"And %d more connection%s", s->more_peers,
	                                           s->more_peers == 1 ? "" : "s"];

	_segmentsIn.text  = count(s->segments_in);
	_segmentsOut.text = count(s->segments_out);
	_again.text       = count(s->segments_again);
	fill(_drops, @[
		@[@"Dropped, wrong checksum", count(s->bad_sum)],
		@[@"Dropped, damaged", count(s->damaged)],
	]);

	NSMutableArray<NSArray<NSString *> *> *known = [NSMutableArray array];
	for (int i = 0; i < s->neighbours; i++) {
		const struct status_neighbour *n = &s->neighbour[i];
		[known addObject:@[@(n->ip), @(n->mac),
		                   [NSString stringWithFormat:@"%s, heard %d s ago", n->net, n->age]]];
	}
	if (!known.count) [known addObject:@[@"None yet", @""]];
	_neighbourCount.text = [NSString stringWithFormat:@"%d", s->neighbours];
	fill(_neighbours, known);
}

- (void)showNothing
{
	self.sub = @"kappara is off";
	for (NetPart *p in _parts) {
		p.view.hidden = YES;
		[p.chart clear];
	}
	fill(_network, @[@[@"Router", @"–"], @[@"Name server", @"–"]]);
	fill(_services, @[]);
	fill(_peers, @[]);
	fill(_drops, @[]);
	fill(_neighbours, @[]);
	_peers.hidden = _between.hidden = _window.hidden = _more.hidden = YES;
	_segmentsIn.text = _segmentsOut.text = _again.text = _neighbourCount.text = @"–";
}

- (void)showGuests:(BOOL)failed
{
	NSString *address = self.machine.guests;
	_guests.on = address != nil;
	_guestText.text = failed
		? [NSString stringWithFormat:@"That did not work.  Is this %@ in a Wi-Fi?", UIDevice.currentDevice.model]
		: !address ? @"Off.  When it is on, anyone in the same Wi-Fi can use the shell and "
		              "the files in /home, without a password, while this app is open."
		: @"On, for anyone in the same Wi-Fi, without a password, while this app is open.  "
		   "On a Mac, in Terminal:";
	_guestLines.hidden = failed || !address;
	/* raw: the Mac sends each key at once, as the arrow keys and vi need it. */
	_guestLines.text   = [NSString stringWithFormat:@"stty raw -echo; nc %@ 2323; stty sane\n\n"
	                                                 "curl -T FILE ftp://%@:2121/", address, address];
}

- (void)guestsChanged
{
	const BOOL works = [self.machine letGuestsIn:_guests.on];
	keep_awake(self.machine);
	[self showGuests:!works];
}

@end
