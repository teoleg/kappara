/*
 * ios/app/TerminalView.m -- the screen and the keyboard
 */
#import "TerminalView.h"

#import "Charts.h"
#import "KeyRow.h"

#include "dots.h"
#include "history.h"

/* That many letters fit across a phone or an iPad held upright, when nobody chose another size. */
static int start_cols(void) { return on_ipad() ? 80 : 46; }
static const CGFloat margin = 4, smallest = 5, biggest = 24;

/* The 16 colours of a terminal, and what is used when a program asks for none. */
static const uint32_t colours[] = {
	0x000000, 0xcd3131, 0x0dbc79, 0xe5e510, 0x2472c8, 0xbc3fbc, 0x11a8cd, 0xd4d4d4,
	0x7f7f7f, 0xf14c4c, 0x23d18b, 0xf5f543, 0x3b8eea, 0xd670d6, 0x29b8db, 0xffffff,
};
static const uint32_t usual_text = 0xd8dee4, usual_ground = 0x0e1116;

/* The green look has these four and no other: the ground, the letters, bright letters, and the
 * ground of what is selected. */
enum { DARK, GREEN, BRIGHT, CHOSEN };
static const uint32_t greens[] = { 0x04130a, 0x35e56b, 0x8dffab, 0x17692f };

static UIColor *colour(uint32_t c)
{
	return [UIColor colorWithRed:(c >> 16) / 255.0 green:(c >> 8 & 255) / 255.0
	                        blue:(c & 255) / 255.0 alpha:1];
}

UIColor *terminal_green(void) { return colour(greens[GREEN]); }

/* ---- the part that is drawn: as big as what can be seen -------------- */

struct place { int line, x; };

@interface TerminalPage : UIView
@property (nonatomic) BOOL selected;			/* what lies between these two */
@property (nonatomic) struct place from, to;
@property (nonatomic) const struct history *history;
@property (nonatomic) int first;			/* line at the top; < 0: history */
@property (nonatomic) CGFloat shift;			/* how much of that line is gone */
@property (nonatomic) CGSize cell;
@property (nonatomic) UIFont *font, *bold;
@property (nonatomic) BOOL green;
@property (nonatomic) double took;			/* the last picture: milliseconds */
@end

@implementation TerminalPage {
	NSCache<NSNumber *, UIImage *> *_signs;		/* of the green look, for this size of the letters */
}

/* Bold, underlined, reversed: all of the flags that one can see. */
static int style(struct vt_cell c) { return c.flags & (VT_FLAG_BOLD | VT_FLAG_UNDERLINE | VT_FLAG_REVERSE); }

static void look(struct vt_cell c, bool cursor, uint32_t *text, uint32_t *ground)
{
	/* Bold used to mean bright, and kc counts on it. */
	int fg = c.fg < 8 && (c.flags & VT_FLAG_BOLD) ? c.fg + 8 : c.fg;
	*text   = fg == VT_COLOR_DEFAULT ? usual_text : colours[fg];
	*ground = c.bg == VT_COLOR_DEFAULT ? usual_ground : colours[c.bg];
	if (!!(c.flags & VT_FLAG_REVERSE) == cursor) return;
	uint32_t t = *text;
	*text   = *ground;
	*ground = t;
}

/* These have the width of a cell in Menlo.  Others may come from another font. */
static bool fits(uint32_t ch)
{
	return ch < 0x7f || (ch >= 0x2500 && ch < 0x25a0);
}

static bool after(struct place a, struct place b)
{
	return a.line != b.line ? a.line > b.line : a.x > b.x;
}

- (bool)cursorAt:(int)n :(int)x
{
	const struct vt *t = &self.history->vt;
	return n == t->row && x == t->col && t->cursor_visible;
}

- (bool)selectedAt:(int)n :(int)x
{
	const struct place here = { n, x };
	return self.selected && !after(self.from, here) && !after(here, self.to);
}

- (void)look:(int)n :(int)x text:(uint32_t *)text ground:(uint32_t *)ground
{
	look(history_line(self.history, n)[x], [self cursorAt:n :x], text, ground);
	if (![self selectedAt:n :x]) return;
	*text   = 0xffffff;
	*ground = 0x2f5d8f;
}

- (void)drawLine:(int)n at:(CGFloat)y
{
	const struct vt_cell *line = history_line(self.history, n);
	const int cols = self.history->vt.cols;
	const CGSize cell = self.cell;
	for (int x = 0, end; x < cols; x = end) {
		uint32_t text, ground, text2, ground2;
		unichar s[VT_COLS_MAX * 2];
		NSUInteger len = 0;
		bool empty = true;
		[self look:n :x text:&text ground:&ground];
		for (end = x; end < cols; end++) {
			const uint32_t ch = line[end].ch;
			[self look:n :end text:&text2 ground:&ground2];
			if (end > x && (text2 != text || ground2 != ground
			             || style(line[end]) != style(line[x])
			             || !fits(ch) || !fits(line[end - 1].ch))) break;
			if (ch != ' ') empty = false;
			if (ch < 0x10000) {
				s[len++] = (unichar)ch;
			} else {
				s[len++] = (unichar)(0xd800 + ((ch - 0x10000) >> 10));
				s[len++] = (unichar)(0xdc00 + ((ch - 0x10000) & 0x3ff));
			}
		}
		if (ground != usual_ground) {
			[colour(ground) setFill];
			UIRectFill(CGRectMake(margin + x * cell.width, y,
			                      (end - x) * cell.width, cell.height));
		}
		if (empty) continue;
		NSMutableDictionary *how = [@{
			NSFontAttributeName: line[x].flags & VT_FLAG_BOLD ? self.bold : self.font,
			NSForegroundColorAttributeName: colour(text),
			NSLigatureAttributeName: @0,
		} mutableCopy];
		if (line[x].flags & VT_FLAG_UNDERLINE)
			how[NSUnderlineStyleAttributeName] = @(NSUnderlineStyleSingle);
		[[NSString stringWithCharacters:s length:len]
			drawAtPoint:CGPointMake(margin + x * cell.width, y) withAttributes:how];
	}
}

- (void)setCell:(CGSize)cell
{
	_cell  = cell;
	_signs = nil;
}

- (void)setGreen:(BOOL)green
{
	_green = green;
	_signs = nil;
	[self setNeedsDisplay];
}

/* A sign of the green look, as big as its cell.  It is drawn once, and then only copied.  One that has
 * no dots comes from the font, in green. */
- (UIImage *)sign:(uint32_t)sign style:(int)style text:(int)text ground:(int)ground
{
	NSNumber *key = @(sign | (uint64_t)style << 32 | (uint64_t)text << 40 | (uint64_t)ground << 48);
	UIImage *ready = [_signs objectForKey:key];
	if (ready) return ready;
	const bool bold = style & VT_FLAG_BOLD;
	const CGFloat pixels = self.contentScaleFactor;		/* in a point */
	const CGSize size = { ceil(self.cell.width * pixels) / pixels, self.cell.height };
	UIGraphicsImageRendererFormat *format = UIGraphicsImageRendererFormat.preferredFormat;
	format.scale  = pixels;
	format.opaque = YES;
	format.preferredRange = UIGraphicsImageRendererFormatRangeStandard;
	ready = [[[UIGraphicsImageRenderer alloc] initWithSize:size format:format]
		imageWithActions:^(UIGraphicsImageRendererContext *context) {
		struct dots piece[DOTS_MAX];
		const int n = dots_of(sign, bold, piece);
		[colour(greens[ground]) setFill];
		UIRectFill(CGRectMake(0, 0, size.width, size.height));
		/* First a little light around the dots of a letter, then the dots.  The light of a frame would
		 * end where its cell ends. */
		for (int light = sign < 128; light >= 0; light--) {
			[[colour(greens[text]) colorWithAlphaComponent:light ? 0.2 : 1] setFill];
			for (int i = 0; i < n; i++) {
				CGRect r = CGRectMake(piece[i].x * size.width, piece[i].y * size.height,
				                      piece[i].w * size.width, piece[i].h * size.height);
				if (light) r = CGRectInset(r, -0.06 * size.width, -0.03 * size.height);
				UIRectFillUsingBlendMode(r, kCGBlendModeNormal);
			}
		}
		if (style & VT_FLAG_UNDERLINE)
			UIRectFill(CGRectMake(0, size.height * 0.914, size.width, size.height * 0.074));
		if (n || sign <= ' ') return;
		NSString *s = [[NSString alloc] initWithBytes:&sign length:sizeof sign
		                                     encoding:NSUTF32LittleEndianStringEncoding];
		NSDictionary *how = @{
			NSFontAttributeName: bold ? self.bold : self.font,
			NSForegroundColorAttributeName: colour(greens[text]),
		};
		/* Some are wider than a letter: they are made as narrow as one. */
		const CGFloat wide = [s sizeWithAttributes:how].width;
		if (wide > size.width) CGContextScaleCTM(context.CGContext, size.width / wide, 1);
		[s drawAtPoint:CGPointZero withAttributes:how];
	}];
	if (!_signs) _signs = [NSCache new];
	[_signs setObject:ready forKey:key];
	return ready;
}

/* The same line in the green look. */
- (void)drawGreenLine:(int)n at:(CGFloat)y
{
	const struct vt_cell *line = history_line(self.history, n);
	const CGFloat pixels = self.contentScaleFactor, wide = self.cell.width;
	for (int x = 0; x < self.history->vt.cols; x++) {
		const struct vt_cell c = line[x];
		/* One colour can only be bright, or reversed.  A light ground is reversed: green, yellow, cyan
		 * and white, whose numbers have the bit of green.  A dark one is none. */
		const bool light  = c.bg < VT_COLOR_DEFAULT && c.bg & 2;
		const bool bright = c.flags & VT_FLAG_BOLD || (c.fg > 8 && c.fg < VT_COLOR_DEFAULT);
		int text = light ? DARK : bright ? BRIGHT : GREEN, ground = light ? GREEN : DARK;
		if (!!(c.flags & VT_FLAG_REVERSE) != [self cursorAt:n :x]) {
			const int t = text;
			text   = ground;
			ground = t;
		}
		if ([self selectedAt:n :x]) {
			text   = BRIGHT;
			ground = CHOSEN;
		}
		if (c.ch == ' ' && ground == DARK && !(c.flags & VT_FLAG_UNDERLINE)) continue;
		/* On whole pixels, or the dots get blurred. */
		[[self sign:c.ch style:c.flags & (VT_FLAG_BOLD | VT_FLAG_UNDERLINE) text:text ground:ground]
			drawAtPoint:CGPointMake(round((margin + x * wide) * pixels) / pixels, round(y * pixels) / pixels)];
	}
}

- (void)drawRect:(CGRect)rect
{
	const CFTimeInterval began = CACurrentMediaTime();
	[colour(self.green ? greens[DARK] : usual_ground) setFill];
	UIRectFill(rect);
	CGFloat y = -self.shift;
	for (int n = self.first; n < self.history->vt.rows && y < CGRectGetMaxY(rect); n++) {
		if (y + self.cell.height > CGRectGetMinY(rect)) {
			if (self.green) [self drawGreenLine:n at:y];
			else [self drawLine:n at:y];
		}
		y += self.cell.height;
	}
	self.took = (CACurrentMediaTime() - began) * 1000;
}

@end

/* ---- scrolling, sizes and keys --------------------------------------- */

@implementation TerminalView {
	struct history *_history;
	struct vt    *_vt;			/* the screen in it */
	TerminalPage *_page;
	CGFloat       _size, _sizeBefore;	/* of the letters; 0: not known yet */
	CGFloat       _base;			/* the size with which start_cols() fit */
	int           _cols, _rows;		/* what `resized` was told last */
	struct place  _pressed;			/* where a long press began */
	UIEditMenuInteraction *_menu;
	BOOL          _follow;			/* show the end, unless a finger went elsewhere */
}

/* For the terminal's answers.  There is one terminal. */
static __weak TerminalView *the_view;

static void answer(struct vt *v, const char *s)
{
	(void)v;
	if (the_view.typed) the_view.typed([NSData dataWithBytes:s length:strlen(s)]);
}

- (instancetype)initWithFrame:(CGRect)frame
{
	if (!(self = [super initWithFrame:frame])) return nil;
	the_view = self;
	_follow = YES;
	_history = history_new(start_cols(), 24);
	_vt = &_history->vt;
	_vt->answer = answer;
	_page = [TerminalPage new];
	_page.history = _history;
	_page.contentMode = UIViewContentModeRedraw;
	_page.userInteractionEnabled = NO;
	[self addSubview:_page];
	self.backgroundColor = colour(usual_ground);
	self.alwaysBounceVertical = YES;
	self.indicatorStyle = UIScrollViewIndicatorStyleWhite;
	self.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
	[self addGestureRecognizer:[[UITapGestureRecognizer alloc]
		initWithTarget:self action:@selector(tapped)]];
	[self addGestureRecognizer:[[UIPinchGestureRecognizer alloc]
		initWithTarget:self action:@selector(pinched:)]];
	[self addGestureRecognizer:[[UILongPressGestureRecognizer alloc]
		initWithTarget:self action:@selector(held:)]];
	_menu = [[UIEditMenuInteraction alloc] initWithDelegate:nil];
	[self addInteraction:_menu];
	return self;
}

- (void)dealloc { free(_history); }

- (BOOL)green { return _page.green; }
- (double)took { return _page.took; }

- (void)setGreen:(BOOL)green
{
	_page.green = green;
	self.backgroundColor = colour(green ? greens[DARK] : usual_ground);
}

- (void)useSize:(CGFloat)size
{
	_size = size;
	_page.font = [UIFont fontWithName:@"Menlo-Regular" size:size];
	_page.bold = [UIFont fontWithName:@"Menlo-Bold" size:size];
	CGSize one = [@"M" sizeWithAttributes:@{ NSFontAttributeName: _page.font }];
	_page.cell = CGSizeMake(one.width, ceil(_page.font.lineHeight));
}

- (void)layoutSubviews
{
	[super layoutSubviews];
	const CGSize room = self.bounds.size;
	if (room.width < 50 || room.height < 50) return;
	if (!_size) {
		/* The narrow side: the letters stay the same when the phone is turned. */
		CGSize whole = self.window ? self.window.bounds.size : room;
		[self useSize:10];
		_base = 10 * (MIN(whole.width, whole.height) - 2 * margin)
		      / (start_cols() * _page.cell.width) * 0.999;
		[self useSize:MIN(MAX(_base * text_size(), smallest), biggest)];
	}
	if (self.tracking || self.dragging || self.decelerating) _follow = self.showsEnd;
	int cols = (int)((room.width - 2 * margin) / _page.cell.width);
	int rows = (int)(room.height / _page.cell.height);
	const int cols_before = _vt->cols, rows_before = _vt->rows;
	_history->mark = _page.first;		/* the line at the top */
	history_resize(_history, cols, rows);
	[self fit];
	/* Another size: the lines were laid out again.  What was at the top stays there. */
	if ((_vt->cols != cols_before || _vt->rows != rows_before) && !_follow)
		self.contentOffset = CGPointMake(0, (_history->lines + _history->mark) * _page.cell.height);
	[self place];
	if (_vt->cols != _cols || _vt->rows != _rows) {
		const BOOL first = !_cols;
		_cols = _vt->cols;
		_rows = _vt->rows;
		/* Not for every step of two fingers: vi and kc draw their whole screen again each time. */
		[NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(tellSize) object:nil];
		if (first) [self tellSize];
		else [self performSelector:@selector(tellSize) withObject:nil afterDelay:0.15];
	}
}

- (void)tellSize
{
	if (self.resized) self.resized(_cols, _rows);
}

- (BOOL)showsEnd
{
	return self.contentOffset.y + self.bounds.size.height
	    >= self.contentSize.height - _page.cell.height;
}

/* The content is the history and the screen. */
- (void)fit
{
	const CGFloat h = _page.cell.height, room = self.bounds.size.height;
	CGSize size = CGSizeMake(self.bounds.size.width, _history->lines * h + MAX(room, _vt->rows * h));
	if (!CGSizeEqualToSize(size, self.contentSize)) self.contentSize = size;
	if (_follow && !self.tracking && !self.decelerating)
		self.contentOffset = CGPointMake(0, size.height - room);
}

- (void)place
{
	const CGFloat h = _page.cell.height;
	CGRect seen = self.bounds;
	if (!CGRectEqualToRect(_page.frame, seen)) _page.frame = seen;
	CGFloat y = MIN(MAX(seen.origin.y, 0), _history->lines * h);
	int gone = (int)(y / h);
	_page.first = gone - _history->lines;
	_page.shift = y - gone * h;
	[_page setNeedsDisplay];
}

- (void)write:(NSData *)bytes
{
	_page.selected = NO;			/* the text moves away under it */
	vt_feed_bytes(_vt, bytes.bytes, bytes.length);
	if (!_size) return;
	[self fit];
	[self place];
}

- (BOOL)run:(NSString *)commands
{
	const int there = history_prompt(_history);
	if (there < -1 || !self.typed) return NO;
	/* Away with what was typed; or on to a prompt that can be seen. */
	NSString *first = there < 0 ? @"\r" : [@"" stringByPaddingToLength:(NSUInteger)there
	                                                       withString:@"\177" startingAtIndex:0];
	_follow = YES;
	self.typed([[first stringByAppendingString:commands] dataUsingEncoding:NSUTF8StringEncoding]);
	return YES;
}

- (void)tapped
{
	_page.selected = NO;
	[_page setNeedsDisplay];
	[self becomeFirstResponder];
}

- (void)pinched:(UIPinchGestureRecognizer *)g
{
	if (g.state == UIGestureRecognizerStateBegan) _sizeBefore = _size;
	CGFloat size = round(MIN(MAX(_sizeBefore * g.scale, smallest), biggest) * 4) / 4;
	if (size != _size) {
		[self useSize:size];
		[self setNeedsLayout];
	}
	if (g.state == UIGestureRecognizerStateEnded && _base > 0) set_text_size(_size / _base);
}

/* One step: about a twelfth more or fewer letters in a row. */
- (void)bigger:(BOOL)bigger
{
	if (_base <= 0 || _size <= 0) return;
	const int cols = (int)round(start_cols() * _base / _size), step = MAX(cols / 12, 2);
	const CGFloat size = _base * start_cols() / MAX(bigger ? cols - step : cols + step, 8);
	[self useSize:MIN(MAX(size, smallest), biggest)];
	set_text_size(_size / _base);
	_follow = YES;
	[self setNeedsLayout];
}

/* ---- copy and paste -------------------------------------------------- */

- (struct place)placeAt:(CGPoint)p		/* in the view that scrolls */
{
	int line = (int)floor(p.y / _page.cell.height) - _history->lines;
	int x    = (int)floor((p.x - margin) / _page.cell.width);
	return (struct place){ MIN(MAX(line, -_history->lines), _vt->rows - 1),
	                       MIN(MAX(x, 0), _vt->cols - 1) };
}

- (void)selectFrom:(struct place)a to:(struct place)b
{
	_page.from = after(a, b) ? b : a;
	_page.to   = after(a, b) ? a : b;
	_page.selected = YES;
	[_page setNeedsDisplay];
}

- (void)held:(UILongPressGestureRecognizer *)g
{
	const CGPoint p = [g locationInView:self];
	const struct place here = [self placeAt:p];
	if (g.state == UIGestureRecognizerStateBegan) {
		const struct vt_cell *c = history_line(_history, here.line);
		struct place a = here, b = here;
		while (a.x > 0 && c[a.x - 1].ch > ' ') a.x--;
		while (b.x < _vt->cols - 1 && c[b.x + 1].ch > ' ') b.x++;
		_pressed = here;
		[self selectFrom:a to:b];
	} else if (g.state == UIGestureRecognizerStateChanged) {
		if (here.line != _pressed.line || abs(here.x - _pressed.x) > 1)
			[self selectFrom:_pressed to:here];
	} else if (g.state == UIGestureRecognizerStateEnded) {
		[self becomeFirstResponder];
		[self showMenuAt:p];
	}
}

- (void)showMenuAt:(CGPoint)p
{
	[_menu presentEditMenuWithConfiguration:
		[UIEditMenuConfiguration configurationWithIdentifier:nil sourcePoint:p]];
}

- (BOOL)canPerformAction:(SEL)action withSender:(id)sender
{
	(void)sender;
	if (action == @selector(copy:)) return _page.selected;
	if (action == @selector(paste:)) return UIPasteboard.generalPasteboard.hasStrings;
	return action == @selector(selectAll:);
}

- (void)copy:(id)sender
{
	(void)sender;
	if (!_page.selected) return;
	char *text = history_text(_history, _page.from.line, _page.from.x, _page.to.line, _page.to.x);
	if (text) UIPasteboard.generalPasteboard.string = @(text);
	free(text);
	_page.selected = NO;
	[_page setNeedsDisplay];
}

- (void)paste:(id)sender
{
	(void)sender;
	NSString *text = UIPasteboard.generalPasteboard.string;
	if (text) [self insertText:text];
}

- (void)selectAll:(id)sender
{
	(void)sender;
	[self selectFrom:(struct place){ -_history->lines, 0 }
	              to:(struct place){ _vt->row, _vt->cols - 1 }];
	const CGRect seen = self.bounds;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 300 * NSEC_PER_MSEC),
	               dispatch_get_main_queue(), ^{
		[self showMenuAt:CGPointMake(seen.size.width / 2, seen.origin.y + seen.size.height / 2)];
	});
}

/* ---- keys ------------------------------------------------------------ */

- (BOOL)canBecomeFirstResponder { return YES; }
- (BOOL)hasText { return YES; }		/* so that delete always works */

- (void)insertText:(NSString *)text
{
	text = [text stringByReplacingOccurrencesOfString:@"\n" withString:@"\r"];
	KeyRow *keys = self.keys;
	if (keys.control) {
		/* Ctrl-A is 1, and so on up to Ctrl-_ */
		unichar c = text.length ? [text characterAtIndex:0] : 0;
		if (c >= '@' && c < 0x7f) text = [NSString stringWithFormat:@"%C", (unichar)(c & 31)];
		keys.control = NO;
	}
	NSData *bytes = [text dataUsingEncoding:NSUTF8StringEncoding];
	if (self.typed && bytes) self.typed(bytes);
	_follow = YES;
	[self setNeedsLayout];
}

- (void)deleteBackward { [self insertText:@"\x7f"]; }

- (UITextAutocorrectionType)autocorrectionType { return UITextAutocorrectionTypeNo; }
- (UITextAutocapitalizationType)autocapitalizationType { return UITextAutocapitalizationTypeNone; }
- (UITextSpellCheckingType)spellCheckingType { return UITextSpellCheckingTypeNo; }
- (UITextSmartQuotesType)smartQuotesType { return UITextSmartQuotesTypeNo; }
- (UITextSmartDashesType)smartDashesType { return UITextSmartDashesTypeNo; }
- (UITextSmartInsertDeleteType)smartInsertDeleteType { return UITextSmartInsertDeleteTypeNo; }
- (UIKeyboardType)keyboardType { return UIKeyboardTypeASCIICapable; }
- (UIKeyboardAppearance)keyboardAppearance { return UIKeyboardAppearanceDark; }

@end
