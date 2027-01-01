/*
 * ios/app/LayersView.m -- what a read of each kind of file goes through, as a drawing
 */
#import "LayersView.h"
#import "Charts.h"
#import "Parts.h"
#import "StreamsView.h"

static CGFloat width_of(NSString *text, UIFont *font)
{
	return [text sizeWithAttributes:@{ NSFontAttributeName: font }].width;
}

/* The directories over a kind, in two lines: of more than two the first two, and a mark. */
static NSString *place(const struct status_kind *k, int line)
{
	if (!line) return k->places > 1 ? @(k->place[0]) : @"";
	return [@(k->place[k->places > 1]) stringByAppendingString:k->places > 2 ? @", …" : @""];
}

/* Do both kinds go through the same layer there? */
static BOOL shared(const struct status_kind *a, const struct status_kind *b, int row)
{
	if (row >= a->layers || row >= b->layers) return NO;
	const struct status_layer *x = &a->layer[row], *y = &b->layer[row];
	return !strcmp(x->name, y->name) && !strcmp(x->reads, y->reads) && !strcmp(x->writes, y->writes);
}

/* A disk: its name, and how big it is. */
static void disk_at(CGRect r, const struct status_layer *l, CGFloat big)
{
	const CGFloat half = MIN(r.size.width, 62 * big) / 2, flat = 6;
	const CGFloat x = CGRectGetMidX(r), top = r.origin.y + flat + 1, low = top + r.size.height - 10;
	UIBezierPath *side = [UIBezierPath bezierPath];
	[side moveToPoint:CGPointMake(x - half, top)];
	[side addLineToPoint:CGPointMake(x - half, low)];
	[side addCurveToPoint:CGPointMake(x, low + flat)
	        controlPoint1:CGPointMake(x - half, low + 0.55 * flat)
	        controlPoint2:CGPointMake(x - 0.55 * half, low + flat)];
	[side addCurveToPoint:CGPointMake(x + half, low)
	        controlPoint1:CGPointMake(x + 0.55 * half, low + flat)
	        controlPoint2:CGPointMake(x + half, low + 0.55 * flat)];
	[side addLineToPoint:CGPointMake(x + half, top)];
	UIBezierPath *lid = [UIBezierPath bezierPathWithOvalInRect:CGRectMake(x - half, top - flat, 2 * half, 2 * flat)];
	side.lineWidth = lid.lineWidth = 1.2;
	[[UIColor colorWithWhite:0.36 alpha:1] setStroke];
	[[UIColor colorWithWhite:0.14 alpha:1] setFill];
	[side fill];
	[side stroke];
	[[UIColor colorWithWhite:0.17 alpha:1] setFill];
	[lid fill];
	[lid stroke];
	put(@(l->name), CGRectMake(x - half + 2.5, top + flat, 2 * half - 5, 15 * big),
	    [UIFont systemFontOfSize:11 * big weight:UIFontWeightMedium], text_colour());
	put(size(l->kb), CGRectMake(x - half + 2.5, top + flat + 13 * big, 2 * half - 5, 14 * big),
	    [UIFont monospacedDigitSystemFontOfSize:9.8 * big weight:UIFontWeightRegular], quiet_colour());
}

@implementation LayersView {
	struct status_layers _is;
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
	return self;
}

- (void)show:(const struct status_layers *)l
{
	if (l) _is = *l;
	else memset(&_is, 0, sizeof _is);
	NSMutableString *says = [NSMutableString string];
	for (int c = 0; c < _is.kinds; c++) {
		const struct status_kind *k = &_is.kind[c];
		[says appendFormat:@"%ld %s in %@%s%@:", k->files, k->files == 1 ? "file" : "files", place(k, 0),
		                   k->places > 1 ? " " : "", place(k, 1)];
		for (int i = 0; i < k->layers; i++)
			[says appendFormat:@"%s %s %@%s", i ? "," : "", k->layer[i].name,
			                   k->layer[i].kb ? size(k->layer[i].kb) : @(k->layer[i].reads),
			                   k->layer[i].kb || k->layer[i].writes[0] ? "" : ", only to read"];
		[says appendString:@".  "];
	}
	self.accessibilityLabel = says;
	[self setNeedsLayout];
	[self setNeedsDisplay];
}

/* Lays the drawing out for the width that this view has and returns its height; draws it too when asked.
 * Every column gets what its longest text needs, and a part of what is left over.  Is there too little room,
 * all get less, and put() takes smaller letters. */
- (CGFloat)walk:(BOOL)draw
{
	const int n = _is.kinds;
	const CGFloat room = self.bounds.size.width;
	if (!n || room < 60) return 0;
	const CGFloat big = MIN(text_scale(), 1.25) / 1.13;	/* 1 with the letters that iOS starts with */
	const CGFloat gap = 6, box = 38 * big, link = 18, top = 50 * big, letters = 13 * big;
	UIFont *bold  = [UIFont systemFontOfSize:12.3 * big weight:UIFontWeightSemibold];
	UIFont *name  = [UIFont systemFontOfSize:letters weight:UIFontWeightMedium];
	UIFont *small = [UIFont systemFontOfSize:0.74 * letters weight:UIFontWeightRegular];

	int rows = 0, end[LAYERS_DEEP][LAYERS_KINDS] = { { 0 } };	/* where the box that begins here ends */
	CGFloat need[LAYERS_KINDS], all = 0, x[LAYERS_KINDS], at = 0;
	for (int c = 0; c < n; c++) {
		rows = MAX(rows, _is.kind[c].layers);
		need[c] = 44 * big;
		for (int i = 0; i < 2; i++) need[c] = MAX(need[c], width_of(place(&_is.kind[c], i), bold) + 2);
	}
	for (int r = 0; r < rows; r++)
		for (int c = 0, e; c < n; c = e) {
			for (e = c + 1; e < n && shared(&_is.kind[c], &_is.kind[e], r); ) e++;
			if (r >= _is.kind[c].layers) continue;
			const struct status_layer *l = &_is.kind[c].layer[r];
			const CGFloat text = MAX(width_of(@(l->name), name), width_of(@(l->reads), small)) + 8;
			for (int i = c; i < e; i++) need[i] = MAX(need[i], (text - (e - c - 1) * gap) / (e - c));
			end[r][c] = e;
		}
	for (int c = 0; c < n; c++) all += need[c];
	const CGFloat there = room - (n - 1) * gap;
	for (int c = 0; c < n; c++) {
		need[c] = all > there ? need[c] * there / all : need[c] + (there - all) / n;
		x[c] = at;
		at += need[c] + gap;
	}
	for (int c = 0; draw && c < n; c++) {
		const struct status_kind *k = &_is.kind[c];
		const CGFloat left = x[c] - 1.5, w = need[c] + 3;
		put(place(k, 0), CGRectMake(left, 0, w, 16 * big), bold, text_colour());
		put(place(k, 1), CGRectMake(left, 15 * big, w, 16 * big), bold, text_colour());
		put([NSString stringWithFormat:@"%ld %s", k->files, k->files == 1 ? "file" : "files"],
		    CGRectMake(left, 31 * big, w, 16 * big),
		    [UIFont monospacedDigitSystemFontOfSize:11 * big weight:UIFontWeightRegular], quiet_colour());
		for (int r = 1; r < k->layers; r++) {
			/* To a disk goes what the driver writes. */
			const struct status_layer *l = &k->layer[k->layer[r].kb ? r - 1 : r];
			const CGFloat y = top + r * (box + link);
			link_at(x[c] + need[c] / 2, y - link, y, l->writes[0] != 0);
		}
		for (int r = 0; r < k->layers; r++) {
			const int e = end[r][c];
			if (!e) continue;		/* a column to the left has the box */
			const struct status_layer *l = &k->layer[r];
			const CGRect it = CGRectMake(x[c], top + r * (box + link), x[e - 1] + need[e - 1] - x[c], box);
			if (l->kb) disk_at(it, l, big);
			else box_at(it, l->name, l->reads[0] ? l->reads : "-",
			            !r ? PIECE_HEAD : r + 1 < k->layers && l[1].kb ? PIECE_DRIVER : PIECE_MODULE,
			            letters);
		}
	}
	return top + rows * (box + link) - link + 6;	/* a disk is a little higher than a box */
}

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGFloat tall = [self walk:NO];
	if (fabs(_tall.constant - tall) > 0.5) _tall.constant = tall;
}

- (void)drawRect:(CGRect)dirty
{
	[self walk:YES];
}

@end
