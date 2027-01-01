/*
 * ios/app/MapView.m -- the disks that are mounted, with a map of each
 */
#import "MapView.h"
#import "BlocksView.h"
#import "Charts.h"
#import "Parts.h"
#import "StreamsView.h"

enum { ACROSS = 16 };				/* so many parts stand in a row */
static const CGFloat BETWEEN = 2;		/* so much room is between two parts, */
static const CGFloat BESIDE = 14;		/* and between two disks */
static const CGFloat FAINT = 0.42;		/* a part that is not in memory */

/* What most of the blocks in use there are for: the kinds in use have a colour.  When none is, what most of the others
 * are. */
static int kind_of(const int *of)
{
	int kind = BUF_KINDS;
	for (int k = KINDS_WITH_COLOUR - 1; k >= 0; k--)
		if (of[k] && (kind == BUF_KINDS || of[k] >= of[kind])) kind = k;
	if (kind < BUF_KINDS) return kind;
	for (int k = BUF_KINDS - 1; k >= KINDS_WITH_COLOUR; k--)
		if (of[k] >= of[kind]) kind = k;
	return kind;
}

/* "15.7 of 64 MB", and "392 KB of 64 MB" */
static NSString *how_full(long kb, long all)
{
	NSString *used = size(kb), *room = size(all), *unit = [room substringFromIndex:room.length - 3];
	if ([used hasSuffix:unit]) used = [used substringToIndex:used.length - 3];
	return [NSString stringWithFormat:@"%@ of %@", used, room];
}

@implementation MapView {
	struct status_extents _is;
	char                _kind[BUF_KINDS + 1][16];	/* the names of the kinds */
	BOOL                _inMemory[STATUS_DISKS][MAP_PARTS];
	struct status_block _ring;			/* its disk is "" when there is none */
	NSLayoutConstraint *_tall;
}

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (!self) return nil;
	self.backgroundColor = UIColor.clearColor;
	self.contentMode = UIViewContentModeRedraw;
	self.isAccessibilityElement = YES;
	_tall = [self.heightAnchor constraintEqualToConstant:0];
	_tall.active = YES;
	return self;
}

/* ---- what there is to say ------------------------------------------- */

/* In KB.  A block has 4096 bytes. */
- (long)used:(int)disk
{
	const struct status_map *m = &_is.map[disk];
	long blocks = 0;
	for (int p = 0; p < m->parts; p++)
		for (int k = 0; k < KINDS_WITH_COLOUR; k++) blocks += m->of[p][k];
	return 4 * blocks;
}

/* The part with the ring, or -1. */
- (int)ringOn:(int)disk
{
	const struct status_map *m = &_is.map[disk];
	return !strcmp(_ring.disk, m->disk) && _ring.block < m->blocks ? status_part(m, (long)_ring.block) : -1;
}

- (NSString *)says
{
	NSMutableString *says = [NSMutableString string];
	for (int i = 0; i < _is.disks; i++) {
		const struct status_map *m = &_is.map[i];
		int of[BUF_KINDS + 1] = { 0 }, bright = 0, said = 0;
		for (int p = 0; p < m->parts; p++) {
			of[kind_of(m->of[p])]++;
			bright += _inMemory[i][p];
		}
		[says appendFormat:@"%s, driver %s, %@.  In %d parts:", m->disk, m->driver,
		                   how_full([self used:i], 4 * m->blocks), m->parts];
		for (int k = 0; k <= BUF_KINDS; k++)
			if (of[k]) [says appendFormat:@"%s %s %d", said++ ? "," : "", _kind[k], of[k]];
		[says appendFormat:@".  Also in memory: %d.  ", bright];
		if ([self ringOn:i] >= 0) [says appendFormat:@"The chosen block is in part %d.  ", [self ringOn:i] + 1];
	}
	return says;
}

/* ---- what kappara says ------------------------------------------------ */

- (void)show:(const struct status_extents *)e with:(const struct status_buf *)b
{
	memset(&_is, 0, sizeof _is);
	memset(_inMemory, 0, sizeof _inMemory);
	strcpy(_kind[BUF_KINDS], "?");
	if (e && b) {
		_is = *e;
		for (int k = 0; k < b->kinds; k++) memcpy(_kind[k], b->kind[k].name, sizeof _kind[k]);
		for (int i = 0; i < b->buffers; i++)
			for (int d = 0; d < _is.disks; d++) {
				const struct status_block *in = &b->block[i];
				const struct status_map *m = &_is.map[d];
				if (!in->uses || strcmp(in->disk, m->disk) || in->block >= m->blocks) continue;
				_inMemory[d][status_part(m, (long)in->block)] = YES;
			}
	}
	[self showIt];
}

- (void)ring:(const struct status_block *)block
{
	if (block) _ring = *block;
	else memset(&_ring, 0, sizeof _ring);
	[self showIt];
}

- (void)showIt
{
	self.accessibilityLabel = self.says;
	[self setNeedsLayout];
	[self setNeedsDisplay];
}

/* ---- the drawing ----------------------------------------------------- */

- (NSMutableAttributedString *)called:(int)disk big:(CGFloat)big
{
	return text_in(@(_is.map[disk].disk), 12.5 * big, UIFontWeightSemibold, text_colour());
}

- (NSMutableAttributedString *)full:(int)disk big:(CGFloat)big
{
	return text_in(how_full([self used:disk], 4 * _is.map[disk].blocks), 12 * big, UIFontWeightRegular, quiet_colour());
}

/* Lays the drawing out for the width that this view has and returns its height; draws it too when asked.  Or says where
 * the way to a block goes. */
- (CGFloat)walk:(BOOL)draw way:(struct map_way *)w to:(const struct status_block *)block
{
	const CGFloat room = self.bounds.size.width;
	if (!_is.disks || room < 60) return 0;
	const CGFloat big = big_for(room), each = (room - BESIDE) / 2;
	const CGFloat side = (each - (ACROSS - 1) * BETWEEN) / ACROSS, step = side + BETWEEN;
	CGFloat top = 0, low = 0;
	for (int i = 0; i < _is.disks; i++) {
		const struct status_map *m = &_is.map[i];
		const CGFloat x = i % 2 * (each + BESIDE);
		if (i && i % 2 == 0) top = low + 18 * big;	/* the next two */
		const CGFloat map = top + 55 * big, middle = top + 42 * big;
		const CGRect driver = CGRectMake(x, top, each, 26 * big);
		low = MAX(low, map + (m->parts + ACROSS - 1) / ACROSS * step - BETWEEN);
		if (w && !strcmp(block->disk, m->disk) && block->block < m->blocks) {
			const int p = status_part(m, (long)block->block), column = p % ACROSS;
			const CGFloat left = x + column * step, name = ceil([self called:i big:big].size.width);
			w->driver = driver;
			w->part   = CGRectMake(left, map + p / ACROSS * step, side, side);
			w->down   = CGPointMake(x + (name + each - ceil([self full:i big:big].size.width)) / 2, map - 2.5 * big);
			w->beside = column < ACROSS - 1 ? left + side + BETWEEN / 2 : left - BETWEEN / 2;
		}
		if (!draw) continue;

		box_at(driver, m->driver, NULL, PIECE_DRIVER, 12.5 * big);
		NSMutableAttributedString *full = [self full:i big:big];
		line_at([self called:i big:big], x, x + each - ceil(full.size.width) - 4, middle, NSTextAlignmentLeft);
		line_at(full, x, x + each, middle, NSTextAlignmentRight);
		for (int p = 0; p < m->parts; p++)
			square_at(CGRectMake(x + p % ACROSS * step, map + p / ACROSS * step, side, side),
			          kind_of(m->of[p]), _inMemory[i][p] ? 1 : FAINT, NO);

		const int chosen = [self ringOn:i];
		if (chosen < 0) continue;	/* else it lies over the parts beside it, and not outside of this view */
		const CGRect part = CGRectMake(x + chosen % ACROSS * step, map + chosen / ACROSS * step, side, side);
		const CGRect r = CGRectIntersection(CGRectInset(part, -2.2, -2.2), CGRectInset(self.bounds, 0.9, 0.9));
		UIBezierPath *ring = [UIBezierPath bezierPathWithRoundedRect:r cornerRadius:4];
		ring.lineWidth = 1.8;
		[accent_colour() setStroke];
		[ring stroke];
	}
	return low + 3.1;			/* a ring has room under the last row too */
}

- (BOOL)way:(struct map_way *)w to:(const struct status_block *)block
{
	memset(w, 0, sizeof *w);
	[self walk:NO way:w to:block];
	return w->driver.size.width > 0;
}

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGFloat tall = [self walk:NO way:NULL to:NULL];
	if (fabs(_tall.constant - tall) > 0.5) _tall.constant = tall;
}

- (void)drawRect:(CGRect)dirty
{
	[self walk:YES way:NULL to:NULL];
}

@end
