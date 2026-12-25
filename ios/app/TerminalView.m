/*
 * ios/app/TerminalView.m -- the screen and the keyboard
 */
#import "TerminalView.h"

#import "KeyRow.h"

#include "vt.h"

static const int start_cols = 60;		/* that many fit on a phone held upright */
static const CGFloat margin = 4;

/* The 16 colours of a terminal, and what is used when a program asks for none. */
static const uint32_t colours[] = {
	0x000000, 0xcd3131, 0x0dbc79, 0xe5e510, 0x2472c8, 0xbc3fbc, 0x11a8cd, 0xd4d4d4,
	0x7f7f7f, 0xf14c4c, 0x23d18b, 0xf5f543, 0x3b8eea, 0xd670d6, 0x29b8db, 0xffffff,
};
static const uint32_t usual_text = 0xd8dee4, usual_ground = 0x0e1116;

static UIColor *colour(uint32_t c)
{
	return [UIColor colorWithRed:(c >> 16) / 255.0 green:(c >> 8 & 255) / 255.0
	                        blue:(c & 255) / 255.0 alpha:1];
}

/* ---- the part that is drawn: as big as what can be seen -------------- */

struct place { int line, x; };

@interface TerminalPage : UIView
@property (nonatomic) BOOL selected;			/* what lies between these two */
@property (nonatomic) struct place from, to;
@property (nonatomic) const struct vt *vt;
@property (nonatomic) int first;			/* line at the top; < 0: history */
@property (nonatomic) CGFloat shift;			/* how much of that line is gone */
@property (nonatomic) CGSize cell;
@property (nonatomic) UIFont *font, *bold;
@end

@implementation TerminalPage

static void look(struct cell c, bool cursor, uint32_t *text, uint32_t *ground)
{
	/* Bold used to mean bright, and kc counts on it. */
	int fg = c.fg < 8 && (c.style & VT_BOLD) ? c.fg + 8 : c.fg;
	*text   = fg == VT_DEFAULT ? usual_text : colours[fg];
	*ground = c.bg == VT_DEFAULT ? usual_ground : colours[c.bg];
	if (!!(c.style & VT_INVERSE) == cursor) return;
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

- (void)look:(int)n :(int)x text:(uint32_t *)text ground:(uint32_t *)ground
{
	const struct vt *t = self.vt;
	const struct place here = { n, x };
	look(vt_line(t, n)[x], n == t->y && x == t->x && t->cursor_on, text, ground);
	if (!self.selected || after(self.from, here) || after(here, self.to)) return;
	*text   = 0xffffff;
	*ground = 0x2f5d8f;
}

- (void)drawLine:(int)n at:(CGFloat)y
{
	const struct vt *t = self.vt;
	const struct cell *line = vt_line(t, n);
	const CGSize cell = self.cell;
	for (int x = 0, end; x < t->cols; x = end) {
		uint32_t text, ground, text2, ground2;
		unichar s[VT_COLS * 2];
		NSUInteger len = 0;
		bool empty = true;
		[self look:n :x text:&text ground:&ground];
		for (end = x; end < t->cols; end++) {
			uint32_t ch = line[end].ch ? line[end].ch : ' ';
			[self look:n :end text:&text2 ground:&ground2];
			if (end > x && (text2 != text || ground2 != ground
			             || line[end].style != line[x].style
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
			NSFontAttributeName: line[x].style & VT_BOLD ? self.bold : self.font,
			NSForegroundColorAttributeName: colour(text),
			NSLigatureAttributeName: @0,
		} mutableCopy];
		if (line[x].style & VT_UNDERLINE)
			how[NSUnderlineStyleAttributeName] = @(NSUnderlineStyleSingle);
		[[NSString stringWithCharacters:s length:len]
			drawAtPoint:CGPointMake(margin + x * cell.width, y) withAttributes:how];
	}
}

- (void)drawRect:(CGRect)rect
{
	[colour(usual_ground) setFill];
	UIRectFill(rect);
	CGFloat y = -self.shift;
	for (int n = self.first; n < self.vt->rows && y < CGRectGetMaxY(rect); n++) {
		if (y + self.cell.height > CGRectGetMinY(rect)) [self drawLine:n at:y];
		y += self.cell.height;
	}
}

@end

/* ---- scrolling, sizes and keys --------------------------------------- */

@implementation TerminalView {
	struct vt    *_vt;
	TerminalPage *_page;
	KeyRow       *_keys;
	CGFloat       _size, _sizeBefore;	/* of the letters; 0: not known yet */
	struct place  _pressed;			/* where a long press began */
	UIEditMenuInteraction *_menu;
	BOOL          _follow;			/* show the end, unless a finger went elsewhere */
}

/* For the terminal's answers.  There is one terminal. */
static __weak TerminalView *the_view;

static void reply(const char *s)
{
	if (the_view.typed) the_view.typed([NSData dataWithBytes:s length:strlen(s)]);
}

- (instancetype)initWithFrame:(CGRect)frame
{
	if (!(self = [super initWithFrame:frame])) return nil;
	the_view = self;
	_follow = YES;
	_vt = vt_new(start_cols, 24);
	_vt->reply = reply;
	_page = [TerminalPage new];
	_page.vt = _vt;
	_page.contentMode = UIViewContentModeRedraw;
	_page.userInteractionEnabled = NO;
	[self addSubview:_page];
	__weak TerminalView *me = self;
	_keys = [[KeyRow alloc] initWithKeys:^(NSString *bytes) { [me insertText:bytes]; }
	                                hide:^{ [me resignFirstResponder]; }];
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

- (void)dealloc { free(_vt); }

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
		[self useSize:10 * (MIN(whole.width, whole.height) - 2 * margin)
		              / (start_cols * _page.cell.width) * 0.999];
	}
	if (self.tracking || self.dragging || self.decelerating) _follow = self.showsEnd;
	int cols = (int)((room.width - 2 * margin) / _page.cell.width);
	int rows = (int)(room.height / _page.cell.height);
	vt_resize(_vt, cols, rows);
	[self fit];
	[self place];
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
	CGSize size = CGSizeMake(self.bounds.size.width, _vt->history * h + MAX(room, _vt->rows * h));
	if (!CGSizeEqualToSize(size, self.contentSize)) self.contentSize = size;
	if (_follow && !self.tracking && !self.decelerating)
		self.contentOffset = CGPointMake(0, size.height - room);
}

- (void)place
{
	const CGFloat h = _page.cell.height;
	CGRect seen = self.bounds;
	if (!CGRectEqualToRect(_page.frame, seen)) _page.frame = seen;
	CGFloat y = MIN(MAX(seen.origin.y, 0), _vt->history * h);
	int gone = (int)(y / h);
	_page.first = gone - _vt->history;
	_page.shift = y - gone * h;
	[_page setNeedsDisplay];
}

- (void)write:(NSData *)bytes
{
	_page.selected = NO;			/* the text moves away under it */
	vt_write(_vt, bytes.bytes, bytes.length);
	if (!_size) return;
	[self fit];
	[self place];
}

- (BOOL)run:(NSString *)commands
{
	const int there = vt_prompt(_vt);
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
	CGFloat size = round(MIN(MAX(_sizeBefore * g.scale, 5), 24) * 4) / 4;
	if (size == _size) return;
	[self useSize:size];
	[self setNeedsLayout];
}

/* ---- copy and paste -------------------------------------------------- */

- (struct place)placeAt:(CGPoint)p		/* in the view that scrolls */
{
	int line = (int)floor(p.y / _page.cell.height) - _vt->history;
	int x    = (int)floor((p.x - margin) / _page.cell.width);
	return (struct place){ MIN(MAX(line, -_vt->history), _vt->rows - 1),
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
		const struct cell *c = vt_line(_vt, here.line);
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
	char *text = vt_text(_vt, _page.from.line, _page.from.x, _page.to.line, _page.to.x);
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
	[self selectFrom:(struct place){ -_vt->history, 0 }
	              to:(struct place){ _vt->y, _vt->cols - 1 }];
	const CGRect seen = self.bounds;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 300 * NSEC_PER_MSEC),
	               dispatch_get_main_queue(), ^{
		[self showMenuAt:CGPointMake(seen.size.width / 2, seen.origin.y + seen.size.height / 2)];
	});
}

/* ---- keys ------------------------------------------------------------ */

- (BOOL)canBecomeFirstResponder { return YES; }
- (BOOL)hasText { return YES; }		/* so that delete always works */
- (UIView *)inputAccessoryView { return _keys; }

- (void)insertText:(NSString *)text
{
	text = [text stringByReplacingOccurrencesOfString:@"\n" withString:@"\r"];
	if (_keys.control) {
		/* Ctrl-A is 1, and so on up to Ctrl-_ */
		unichar c = text.length ? [text characterAtIndex:0] : 0;
		if (c >= '@' && c < 0x7f) text = [NSString stringWithFormat:@"%C", (unichar)(c & 31)];
		_keys.control = NO;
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
