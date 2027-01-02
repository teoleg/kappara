/*
 * ios/app/FileView.m -- one file and its blocks, in memory and on the disk, as a drawing
 */
#import "FileView.h"
#import "CallView.h"
#import "Charts.h"
#import "Parts.h"
#import "StreamsView.h"

/* How high the box of VFS is, the way between two boxes, the file system with its three parts, and one of these; the line
 * with the name of a box; and how much room the numbers beside the squares have.  These and the other lengths here go with
 * the letters that iOS starts with; `big` makes them fit others. */
enum { TOP = 40, WAY = 22, SYSTEM = 96, PART = 60, NAME = 26, NUMBERS = 35 };

/* The squares of the buffers, or of the disk. */
struct grid {
	int     disk;				/* -1: the buffers */
	int     rows;
	long    row[2 * SNAP_ROWS + 1];		/* it begins with this one; -1: here rows are left out */
	CGFloat top;
};

/* ---- the pieces ------------------------------------------------------- */

static UIColor *grey(CGFloat light) { return [UIColor colorWithWhite:light alpha:1]; }
static UIColor *way_colour(BOOL on) { return on ? [UIColor colorWithRed:0.79 green:0.66 blue:0.06 alpha:1] : grey(0.34); }

static UIFont *letters(CGFloat size, UIFontWeight weight)
{
	return [UIFont monospacedDigitSystemFontOfSize:size weight:weight];
}

/* The words for the kinds of blocks are kappara's, and nothing here knows them.  So their places in its list choose the
 * colours.  Those behind the fifth have none. */
static UIColor *kind_colour(int kind)
{
	NSArray<UIColor *> *all = @[accent_colour(), third_colour(), second_colour(), fifth_colour(), grey(0.73)];
	return kind >= 0 && (NSUInteger)kind < all.count ? all[(NSUInteger)kind] : nil;
}

/* A kind without a colour is hollow, and has gaps in its edge when nobody knows what the block is for. */
static void square_at(CGRect r, int kind, BOOL known, BOOL bright)
{
	UIColor *colour = kind_colour(kind);
	const CGFloat round = 0.25 * r.size.width, gaps[] = { 2.4, 2.2 };
	if (colour) {
		[[colour colorWithAlphaComponent:bright ? 1 : 0.36] setFill];
		[[UIBezierPath bezierPathWithRoundedRect:r cornerRadius:round] fill];
		return;
	}
	UIBezierPath *edge = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, 0.6, 0.6) cornerRadius:round - 0.6];
	edge.lineWidth = 1.1;
	if (!known) [edge setLineDash:gaps count:2 phase:0];
	[grey(0.3) setStroke];
	[edge stroke];
}

/* A line around a square. */
static void ring_at(CGRect r, CGFloat wide, UIColor *colour)
{
	UIBezierPath *ring = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, -1.2, -1.2)
	                                                cornerRadius:0.25 * r.size.width + 1];
	ring.lineWidth = wide;
	[colour setStroke];
	[ring stroke];
}

/* 1, 2 or 3 */
static void number_at(CGFloat x, CGFloat y, int n, CGFloat big)
{
	const CGRect r = CGRectMake(x - 8 * big, y - 8 * big, 16 * big, 16 * big);
	[fourth_colour() setFill];
	[[UIBezierPath bezierPathWithOvalInRect:r] fill];
	put(count(n), r, letters(10.5 * big, UIFontWeightBold), card_colour());
}

/* A box with its name in the first line. */
static void frame_at(CGRect r, NSString *name, UIColor *ground, UIColor *edge, CGFloat round, CGFloat big)
{
	UIBezierPath *box = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, 0.6, 0.6) cornerRadius:round];
	box.lineWidth = 1.2;
	[ground setFill];
	[edge setStroke];
	[box fill];
	[box stroke];
	put(name, CGRectMake(r.origin.x + 5, r.origin.y, r.size.width - 10, NAME * big),
	    [UIFont systemFontOfSize:13.2 * big weight:UIFontWeightMedium], text_colour());
}

/* From one part of the file to the next. */
static void lead_at(CGFloat from, CGFloat to, CGFloat y, UIColor *colour)
{
	UIBezierPath *shaft = [UIBezierPath bezierPath], *head = [UIBezierPath bezierPath];
	[shaft moveToPoint:CGPointMake(from, y)];
	[shaft addLineToPoint:CGPointMake(to - 4, y)];
	shaft.lineWidth = 1.8;
	[head moveToPoint:CGPointMake(to, y)];
	[head addLineToPoint:CGPointMake(to - 5.2, y - 3.8)];
	[head addLineToPoint:CGPointMake(to - 5.2, y + 3.8)];
	[head closePath];
	[colour setStroke];
	[colour setFill];
	[shaft stroke];
	[head fill];
}

/* ---- the drawing ------------------------------------------------------ */

@implementation FileView {
	const struct status_snap *_snap;
	int                  _file;
	struct status_part   _part[3];
	struct grid          _grid[2];		/* the buffers, and the disk */
	char                 _told[128];	/* what the square is that was tapped last, or "" */
	int                  _buffer;		/* and which one that is: in the buffers, */
	int                  _disk;		/* and on the disk; -1: it is not there */
	long                 _block;
	CGFloat              _room;		/* for this width the height is right */
	NSLayoutConstraint  *_tall;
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
	[self addGestureRecognizer:[[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(tapped:)]];
	return self;
}

- (void)show:(const struct status_snap *)s file:(int)file
{
	_snap = s;
	_file = file;
	_told[0] = 0;
	_buffer  = _disk = -1;
	if (s) {
		status_parts(_part, s, file);
		for (int i = 0; i < 2; i++) {
			_grid[i].disk = i ? s->file[file].disk : -1;
			_grid[i].rows = status_rows(s, file, _grid[i].disk, _grid[i].row);
		}
	}
	[self changed];
}

- (void)changed
{
	_room = 0;
	self.accessibilityLabel = _snap ? [self says] : nil;
	[self setNeedsLayout];
	[self setNeedsDisplay];
}

/* ---- all of it in words ---------------------------------------------- */

/* The squares with this number that are drawn: "15 to 17, 20". */
- (NSString *)squares:(int)mark in:(const struct grid *)g
{
	NSMutableArray<NSString *> *runs = [NSMutableArray array];
	long from = -1, last = -1;
	for (int r = 0; r < g->rows; r++)
		for (long at = g->row[r]; g->row[r] >= 0 && at < g->row[r] + SNAP_WIDE; at++) {
			if (status_mark(_snap, _file, g->disk, at) != mark) continue;
			if (from >= 0 && at == last + 1) [runs removeLastObject];
			else from = at;
			last = at;
			[runs addObject:from == last ? [NSString stringWithFormat:@"%ld", from]
			                             : [NSString stringWithFormat:@"%ld to %ld", from, last]];
		}
	return [runs componentsJoinedByString:@", "];
}

/* A box with squares: ": rows 0, 16; 1 in 3; 2 in 14; 3 in 4". */
- (NSString *)grid:(const struct grid *)g
{
	NSMutableArray<NSString *> *rows = [NSMutableArray array];
	for (int r = 0; r < g->rows; r++) [rows addObject:g->row[r] < 0 ? @"…" : [NSString stringWithFormat:@"%ld", g->row[r]]];
	NSMutableString *all = [NSMutableString stringWithFormat:@": rows %@", [rows componentsJoinedByString:@", "]];
	for (int mark = 1; mark <= 3; mark++) {
		NSString *squares = [self squares:mark in:g];
		if (squares.length) [all appendFormat:@"; %d in %@", mark, squares];
	}
	return all;
}

/* All that one sees, from top to bottom. */
- (NSString *)says
{
	const struct status_file *f = &_snap->file[_file];
	NSMutableString *all = [NSMutableString stringWithFormat:@"%@, %@.  %@", @(_snap->disk[f->disk].above[0]), @(f->path),
	                                                         @(_snap->disk[f->disk].above[1])];
	for (int i = 0; i < 3; i++) {
		const struct status_part *p = &_part[i];
		[all appendFormat:@"%@ %d %@, %@", i ? @";" : @":", i + 1, @(p->head), @(p->has)];
		if (p->leads[0]) [all appendFormat:@", %@", @(p->leads)];
		[all appendFormat:@", %@", @(p->place)];
		if (p->kind >= 0) [all appendString:p->held ? @", in memory" : @", not in memory"];
	}
	[all appendFormat:@".  %@, %d%@.  %@.  %@, %@%@.", @(_snap->disk[f->disk].above[2]), _snap->buffers,
	                  [self grid:&_grid[0]], @(_snap->disk[f->disk].above[3]), @(_snap->disk[f->disk].name),
	                  size(_snap->disk[f->disk].kb), [self grid:&_grid[1]]];
	for (int i = 0; i < 3; i++)
		if (_part[i].says[0]) [all appendFormat:@"  %@", @(_part[i].says)];
	if (_told[0]) [all appendFormat:@"  %@", @(_told)];
	return all;
}

/* ---- where things are ------------------------------------------------- */

/* 1 with the letters that iOS starts with.  On a narrow phone all of it is a little smaller. */
- (CGFloat)big { return MIN(MIN(text_scale(), 1.25 * screen_scale()) / 1.13, self.bounds.size.width / 320); }

/* The squares have the room beside the numbers, less a little at the right end.  From one to the next, and where the first
 * one of a row begins. */
- (CGFloat)rest  { return self.bounds.size.width - (NUMBERS + 3) * self.big; }
- (CGFloat)pitch { return MIN(self.rest / SNAP_WIDE, 22 * self.big); }
- (CGFloat)left  { return NUMBERS * self.big + (self.rest - SNAP_WIDE * self.pitch) / 2; }

/* A row, or the three dots for those that are left out. */
- (CGFloat)high:(long)row { return row < 0 ? 0.7 * self.pitch : self.pitch; }

- (CGFloat)highOf:(const struct grid *)g
{
	CGFloat sum = 0;
	for (int r = 0; r < g->rows; r++) sum += [self high:g->row[r]];
	return sum;
}

- (void)tapped:(UITapGestureRecognizer *)tap
{
	const CGPoint p = [tap locationInView:self];
	const int column = (int)floor((p.x - self.left) / self.pitch);
	if (!_snap || column < 0 || column >= SNAP_WIDE) return;
	for (int i = 0; i < 2; i++) {
		CGFloat y = _grid[i].top;
		for (int r = 0; r < _grid[i].rows; r++) {
			const long row = _grid[i].row[r];
			const CGFloat high = [self high:row];
			if (row >= 0 && p.y >= y && p.y < y + high) return [self pick:_grid[i].disk at:row + column];
			y += high;
		}
	}
}

/* A square of a file chooses that file.  Of another one this says what it is. */
- (void)pick:(int)disk at:(long)at
{
	const int file = status_owner(_snap, disk, at);
	if (file >= 0) {
		if (self.picks) self.picks(file);
		return;
	}
	status_tell(_told, sizeof _told, _snap, disk, at);
	_buffer = _disk = -1;
	if (!_told[0]) return [self changed];		/* behind the last block */
	if (disk < 0) {
		_buffer = (int)at;
		_disk   = _snap->buffer[at].disk;
		_block  = _snap->buffer[at].block;
	} else {
		_buffer = _snap->disk[disk].block[at].buffer;
		_disk   = disk;
		_block  = at;
	}
	[self changed];
}

/* ---- from top to bottom ---------------------------------------------- */

/* One of the three parts of the file. */
- (void)part:(int)i in:(CGRect)r
{
	const struct status_part *p = &_part[i];
	const CGFloat big = self.big, x = r.origin.x + 9 * big, ends = CGRectGetMaxX(r) - 8 * big;
	const CGFloat first = r.origin.y + 14 * big, second = r.origin.y + 31.5 * big, third = r.origin.y + 47 * big;
	UIBezierPath *box = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(r, 0.7, 0.7) cornerRadius:7];
	box.lineWidth = 1.4;
	[grey(0.14) setFill];
	[(kind_colour(p->kind) ?: grey(0.3)) setStroke];
	[box fill];
	[box stroke];
	number_at(x + 4 * big, first, i + 1, big);
	text_at(@(p->head), x + 17 * big, first, ends - x - 17 * big, NO, letters(11.8 * big, UIFontWeightSemibold), text_colour());
	const CGFloat leads = text_at(@(p->leads), ends, second, (ends - x) / 2, YES, letters(11.5 * big, UIFontWeightSemibold),
	                              fourth_colour());
	text_at(@(p->has), x, second, ends - x - (leads > 0 ? leads + 4 : 0), NO, letters(11 * big, UIFontWeightRegular),
	        p->kind < 0 ? quiet_colour() : grey(0.83));
	text_at(@(p->place), x, third, ends - x, NO, letters(11 * big, UIFontWeightRegular), quiet_colour());
}

- (void)squares:(const struct grid *)g
{
	const CGFloat big = self.big, pitch = self.pitch, left = self.left, side = 0.857 * pitch;
	CGFloat y = g->top;
	for (int r = 0; r < g->rows; r++) {
		const long row = g->row[r];
		const CGFloat high = [self high:row];
		if (row < 0) {
			put(@"· · ·", CGRectMake(left, y, SNAP_WIDE * pitch, high), letters(12 * big, UIFontWeightBold), grey(0.47));
			y += high;
			continue;
		}
		text_at([NSString stringWithFormat:@"%ld", row], left - 7 * big, y + side / 2, left - 9 * big, YES,
		        letters(10.3 * big, UIFontWeightRegular), quiet_colour());
		for (int i = 0; i < SNAP_WIDE; i++) {
			const long at = row + i;
			const CGRect it = CGRectMake(left + i * pitch, y, side, side);
			const int mark = status_mark(_snap, _file, g->disk, at);
			int kind;
			BOOL bright = YES, told;
			if (g->disk < 0) {
				if (at >= _snap->buffers) break;
				kind = _snap->buffer[at].kind;
				told = at == _buffer;
			} else {
				if (at >= _snap->disk[g->disk].blocks) break;
				kind   = _snap->disk[g->disk].block[at].kind;
				bright = _snap->disk[g->disk].block[at].buffer >= 0;
				told   = g->disk == _disk && at == _block;
			}
			square_at(it, kind, kind >= 0 && kind < _snap->kinds - 1, bright);
			if (mark) {
				ring_at(it, 2.2, fourth_colour());
				put(count(mark), it, letters(0.68 * side, UIFontWeightBold), UIColor.whiteColor);
			} else if (told) {
				ring_at(it, 1.4, UIColor.whiteColor);
			}
		}
		y += high;
	}
}

/* What the colours mean, in as many lines as it needs.  The last kind is for what nobody knows. */
- (CGFloat)kindsFrom:(CGFloat)y draw:(BOOL)draw
{
	const CGFloat big = self.big, room = self.bounds.size.width, start = 12 * big, side = 8 * big;
	UIFont *font = letters(10.2 * big, UIFontWeightRegular);
	CGFloat x = start;
	for (int k = 0; k + 1 < _snap->kinds; k++) {
		NSString *name = @(_snap->kind[k]);
		const CGFloat need = side + 3.5 * big + width_of(name, font);
		if (x > start && x + need > room - 5 * big) {
			x = start;
			y += 14 * big;
		}
		if (draw) {
			square_at(CGRectMake(x, y + 3 * big, side, side), k, YES, YES);
			text_at(name, x + side + 3.5 * big, y + 7 * big, room - x - side, NO, font, quiet_colour());
		}
		x += need + 7 * big;
	}
	return y + 14 * big;
}

/* A sentence, beside its number or beside the white edge of the square that was tapped. */
- (CGFloat)sentence:(const char *)says number:(int)n from:(CGFloat)y draw:(BOOL)draw
{
	const CGFloat big = self.big, x = 24 * big, room = self.bounds.size.width - x;
	UIFont *font = letters(13 * big, UIFontWeightRegular);
	NSDictionary *look = @{ NSFontAttributeName: font, NSForegroundColorAttributeName: text_colour() };
	const CGFloat high = ceil([@(says) boundingRectWithSize:CGSizeMake(room, CGFLOAT_MAX)
	                                                options:NSStringDrawingUsesLineFragmentOrigin
	                                             attributes:look context:nil].size.height);
	if (draw) {
		const CGFloat middle = y + font.lineHeight / 2;
		if (n) number_at(8 * big, middle, n, big);
		else ring_at(CGRectMake(3.5 * big, middle - 4.5 * big, 9 * big, 9 * big), 1.4, UIColor.whiteColor);
		[@(says) drawInRect:CGRectMake(x, y, room, high + 1) withAttributes:look];
	}
	return y + MAX(high, 16 * big) + 5 * big;
}

/* Returns how high all of it is. */
- (CGFloat)walk:(BOOL)draw
{
	const struct status_file *f = &_snap->file[_file];
	const CGFloat big = self.big, room = self.bounds.size.width, middle = room / 2, way = WAY * big;
	const CGFloat between = 11.5 * big, inside = 12 * big, wide = (room - 2 * inside - 2 * between) / 3;
	UIFont *small = letters(11 * big, UIFontWeightRegular);
	const char (*above)[16] = _snap->disk[f->disk].above;
	CGFloat y = 0, high = TOP * big;

	if (draw) {
		box_at(CGRectMake(0, y, room, high), above[0], f->path, PIECE_HEAD, 13.2 * big);
		arrow_at(middle, high + 2, high + way - 1, 3.8, 1.8, way_colour(YES));
	}
	y += high + way;

	/* What the file system has on the disk for this file. */
	high = SYSTEM * big;
	if (draw) frame_at(CGRectMake(0, y, room, high), @(above[1]), piece_colour(PIECE_MODULE), UIColor.clearColor, 8, big);
	for (int i = 0; draw && i < 3; i++) {
		const CGFloat x = inside + i * (wide + between);
		[self part:i in:CGRectMake(x, y + NAME * big, wide, PART * big)];
		if (i && _part[i - 1].leads[0]) lead_at(x - between + 1, x - 1, y + (NAME + 31.5) * big, way_colour(YES));
		if (_part[i].kind >= 0)
			arrow_at(x + wide / 2, y + high + 2, y + high + way - 1, 3.8, 1.8, way_colour(_part[i].held));
	}
	y += high + way;

	/* The buffers. */
	_grid[0].top = y + NAME * big;
	high = NAME * big + [self highOf:&_grid[0]] + 5 * big;
	if (draw) {
		frame_at(CGRectMake(0, y, room, high), @(above[2]), piece_colour(PIECE_MODULE), UIColor.clearColor, 8, big);
		text_at(count(_snap->buffers), room - inside, y + NAME * big / 2, 60 * big, YES, small, quiet_colour());
		[self squares:&_grid[0]];
	}
	y += high;

	/* The driver, between two ways that go down and up. */
	high = NAME * big;
	for (int i = 0; draw && i < 2; i++) {
		const CGFloat from = y + i * (way + high);
		arrow_at(middle, from + way / 2, from + 2, 3.8, 1.8, way_colour(YES));
		arrow_at(middle, from + way / 2, from + way - 1, 3.8, 1.8, way_colour(YES));
	}
	y += way;
	if (draw) frame_at(CGRectMake(0, y, room, high), @(above[3]), piece_colour(PIECE_DRIVER), UIColor.clearColor, 8, big);
	y += high + way;

	/* The disk. */
	_grid[1].top = y + NAME * big;
	const CGFloat kinds = _grid[1].top + [self highOf:&_grid[1]] + 4 * big;
	high = [self kindsFrom:kinds draw:NO] + 5 * big - y;
	if (draw) {
		frame_at(CGRectMake(0, y, room, high), @(_snap->disk[f->disk].name), grey(0.12), grey(0.36), 12, big);
		text_at(@"bright: in memory too", inside, y + NAME * big / 2, middle - 40 * big, NO,
		        letters(10.2 * big, UIFontWeightRegular), quiet_colour());
		text_at(size(_snap->disk[f->disk].kb), room - inside, y + NAME * big / 2, 80 * big, YES, small, quiet_colour());
		[self squares:&_grid[1]];
		[self kindsFrom:kinds draw:YES];
	}
	y += high + 11 * big;

	for (int i = 0; i < 3; i++)
		if (_part[i].says[0]) y = [self sentence:_part[i].says number:i + 1 from:y draw:draw];
	if (_told[0]) y = [self sentence:_told number:0 from:y draw:draw];
	return y - 3 * big;
}

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGFloat room = self.bounds.size.width;
	if (room == _room) return;
	_room = room;
	const CGFloat tall = _snap && room >= 60 ? ceil([self walk:NO]) : 0;
	if (fabs(_tall.constant - tall) > 0.5) _tall.constant = tall;
}

- (void)drawRect:(CGRect)dirty
{
	if (_snap && self.bounds.size.width >= 60) [self walk:YES];
}

@end
