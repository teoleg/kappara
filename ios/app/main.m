/*
 * ios/app/main.m -- kappara as an app: a terminal on the emulated computer (docs/APP.md)
 *
 * For tests there are arguments:
 *
 *   -log YES         what kappara writes goes to stderr too
 *   -texts YES       what kappara answers the dashboard, and every text that it shows, go into the
 *                    file `texts` in the app's folder (tools/check-screens.py)
 *   -fetch YES       fetch the model without waiting for a finger
 *   -type COMMANDS   type these, `;` between them, each when kappara has been silent for a while.
 *                    @restart and @dashboard are not typed but do what the buttons do;
 *                    @dashboard 4 opens it at its screen 4 (Dashboard.h has the numbers), and
 *                    what comes next there waits until that has been seen (`ready`);
 *                    @snapshot and @play are the keys of its screen Scheduler; a second @play
 *                    holds the replay 8 seconds after it began, or later on a slow Mac;
 *                    @record and @play are those of Files, Flow: the first @play ends the
 *                    record, and each one after it is a step;
 *                    @tab goes to its other tab;
 *                    @down goes to the last card of a screen; @switch is the key of the
 *                    scheduler on Overview, which asks, and @eevdf and @ts are the yes to that;
 *                    @tour shows each of its screens, with a line "screen: 5 Memory, Kernel"
 *                    when one is ready for a picture, and keeps it until the test has left a
 *                    file pictured-5 in the app's folder (tools/test-app.sh);
 *                    @look opens the dashboard for 3 seconds, @open lets other computers in,
 *                    @proc, @dev, @tellme, @bigger and @smaller are the keys under the terminal:
 *                    after @tellme the next one is the question; @green is the key above it
 */
#import <UIKit/UIKit.h>

#import "Background.h"
#import "Charts.h"
#import "Dashboard.h"
#import "KeyRow.h"
#import "Machine.h"
#import "ModelDownload.h"
#import "TerminalView.h"

@interface TerminalController : UIViewController <MachineScreen>
@end

@implementation TerminalController {
	Machine        *_machine;
	TerminalView   *_terminal;
	KeyRow         *_keys;
	ModelDownload  *_model;		/* nil: it is here */
	UIButton       *_modelButton;
	UIView         *_dot;		/* the line above the terminal: what the model does */
	UILabel        *_state, *_speed;
	UIButton       *_look;		/* at the end of that line: green, or the usual colours */
	CGFloat         _scale;		/* of its letters */
	NSTimer        *_timer;
	NSMutableArray<NSString *> *_toType;
	int             _tour;		/* the screen of the dashboard that @tour shows next */
}

- (void)viewDidLoad
{
	[super viewDidLoad];
	_terminal = [[TerminalView alloc] initWithFrame:self.view.bounds];
	self.view.backgroundColor = _terminal.backgroundColor;
	__weak TerminalController *me = self;
	_keys = [[KeyRow alloc] initWithPressed:^(NSString *what) { [me pressed:what]; }];
	_terminal.keys = _keys;
	_modelButton = [UIButton buttonWithConfiguration:UIButtonConfiguration.filledButtonConfiguration
	                                   primaryAction:nil];
	[_modelButton addTarget:self action:@selector(modelPressed)
	       forControlEvents:UIControlEventTouchUpInside];
	_modelButton.hidden = YES;
	UIStackView *all = [[UIStackView alloc]
		initWithArrangedSubviews:@[self.stateLine, _modelButton, _terminal, _keys]];
	all.axis = UILayoutConstraintAxisVertical;
	all.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:all];
	UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
	[NSLayoutConstraint activateConstraints:@[
		[all.topAnchor constraintEqualToAnchor:safe.topAnchor],
		[all.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
		[all.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
		[all.bottomAnchor constraintEqualToAnchor:self.view.keyboardLayoutGuide.topAnchor],
	]];
	[self showLook];

	NSString *commands = [NSUserDefaults.standardUserDefaults stringForKey:@"type"];
	_toType = [[commands componentsSeparatedByString:@";"] mutableCopy];

	[NSNotificationCenter.defaultCenter addObserver:self selector:@selector(awake)
	                                           name:UIApplicationDidBecomeActiveNotification
	                                         object:nil];
	_machine = [Machine new];
	_machine.screen = self;
	__weak Machine *machine = _machine;
	_terminal.typed   = ^(NSData *bytes) { [machine type:bytes]; };
	_terminal.resized = ^(int cols, int rows) { [machine windowIs:cols by:rows]; };
	NSString *wrong = [_machine start];
	if (wrong) [self say:[@"kappara cannot start: " stringByAppendingString:wrong]];
	[BackgroundSwitch.shared beginIfChosen];	/* go on when the app leaves the screen, if that was chosen */
	_timer = [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES
	                                           block:^(NSTimer *t) { (void)t; [me showState]; }];
	[self showState];
	if (_machine.hasModel) return;
	_model = [[ModelDownload alloc] initWithFile:Machine.modelFile];
	_model.changed = ^{ [me showModel]; };
	[self showModel];
	if ([NSUserDefaults.standardUserDefaults boolForKey:@"fetch"]) [_model start];
}

/* What is on the key for the look of the terminal: a screen on its foot, with a prompt. */
static UIImage *screen_sign(void)
{
	UIGraphicsImageRenderer *r = [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(24, 21)];
	return [[r imageWithActions:^(UIGraphicsImageRendererContext *context) {
		(void)context;
		UIBezierPath *p = [UIBezierPath bezierPathWithRoundedRect:CGRectMake(1.2, 1.2, 21.6, 15)
		                                             cornerRadius:2.6];
		[p moveToPoint:CGPointMake(8, 19.6)];		/* the foot */
		[p addLineToPoint:CGPointMake(16, 19.6)];
		[p moveToPoint:CGPointMake(12, 16.4)];
		[p addLineToPoint:CGPointMake(12, 19.4)];
		[p moveToPoint:CGPointMake(5.6, 6)];		/* > */
		[p addLineToPoint:CGPointMake(8.4, 8.5)];
		[p addLineToPoint:CGPointMake(5.6, 11)];
		[p moveToPoint:CGPointMake(10.8, 11.4)];	/* _ */
		[p addLineToPoint:CGPointMake(15, 11.4)];
		p.lineWidth     = 1.7;
		p.lineCapStyle  = kCGLineCapRound;
		p.lineJoinStyle = kCGLineJoinRound;
		[p stroke];
	}] imageWithRenderingMode:UIImageRenderingModeAlwaysTemplate];
}

/* The line above the terminal says what the model does.  A tap on it opens the dashboard.  At its end
 * is the key for the look of the terminal, no higher than the line, so that no line of text is lost. */
- (UIView *)stateLine
{
	_dot = [UIView new];
	_dot.layer.cornerRadius = 5;
	[_dot.widthAnchor constraintEqualToConstant:10].active = YES;
	[_dot.heightAnchor constraintEqualToConstant:10].active = YES;
	_state = [UILabel new];
	_state.textColor = text_colour();
	[_state setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
	[_state setContentCompressionResistancePriority:UILayoutPriorityRequired
	                                        forAxis:UILayoutConstraintAxisHorizontal];
	_speed = [UILabel new];
	_speed.textColor = quiet_colour();
	_speed.textAlignment = NSTextAlignmentRight;
	_speed.adjustsFontSizeToFitWidth = YES;
	_speed.minimumScaleFactor = 0.6;
	UIStackView *line = [[UIStackView alloc] initWithArrangedSubviews:@[_dot, _state, _speed]];
	line.alignment = UIStackViewAlignmentCenter;
	line.spacing = 8;
	line.layoutMarginsRelativeArrangement = YES;
	line.directionalLayoutMargins = NSDirectionalEdgeInsetsMake(6, 12, 6, 12);
	line.isAccessibilityElement = YES;
	line.accessibilityTraits = UIAccessibilityTraitButton;
	line.accessibilityHint = @"Opens the dashboard";
	[line addGestureRecognizer:[[UITapGestureRecognizer alloc]
		initWithTarget:self action:@selector(dashboard)]];
	_look = [UIButton buttonWithType:UIButtonTypeSystem];
	[_look setImage:screen_sign() forState:UIControlStateNormal];
	_look.backgroundColor = key_colour();
	_look.layer.cornerRadius = 8;
	_look.accessibilityLabel = @"Green terminal";
	[_look addTarget:self action:@selector(changeLook) forControlEvents:UIControlEventTouchUpInside];
	[_look.widthAnchor constraintEqualToConstant:48].active = YES;
	[_look.heightAnchor constraintEqualToConstant:30].active = YES;
	UIStackView *both = [[UIStackView alloc] initWithArrangedSubviews:@[line, _look]];
	both.alignment = UIStackViewAlignmentCenter;
	both.layoutMarginsRelativeArrangement = YES;
	both.directionalLayoutMargins = NSDirectionalEdgeInsetsMake(0, 0, 0, 8);
	return both;
}

/* The app keeps the look for the next start, as it keeps the size of the letters. */
static NSString *const green_look = @"greenTerminal";

- (void)showLook
{
	const BOOL green = [NSUserDefaults.standardUserDefaults boolForKey:green_look];
	_terminal.green = green;
	_look.tintColor = green ? terminal_green() : UIColor.whiteColor;
	_look.accessibilityValue = green ? @"On" : @"Off";
	fprintf(stderr, "\nterminal: %s\n", green ? "green" : "usual");
}

- (void)changeLook
{
	fprintf(stderr, "\nterminal: %.2f ms for a picture\n", _terminal.took);
	[NSUserDefaults.standardUserDefaults setBool:!_terminal.green forKey:green_look];
	[self showLook];
}

/* Twice a second. */
- (void)showState
{
	const struct model_now now = _machine.model;
	NSString *state = @"Model ready", *speed = @"";
	UIColor *colour = quiet_colour();
	if (!_machine.isOn) {
		state = @"kappara is off";
	} else if (!_machine.hasModel) {
		state = @"No language model";
	} else if (now.does != ModelIdle) {
		const BOOL reads = now.does == ModelReads;
		const double rate = reads ? now.reads : now.writes;
		state  = reads ? @"Model reads" : @"Model writes";
		colour = reads ? accent_colour() : good_colour();
		speed  = rate > 0 ? [NSString stringWithFormat:@"%d tokens, %.0f a second", now.tokens, rate]
		                  : [NSString stringWithFormat:@"%d tokens", now.tokens];
	} else if (now.reads > 0 && now.writes > 0) {
		speed = [NSString stringWithFormat:@"read %.0f, wrote %.0f a second", now.reads, now.writes];
	} else if (now.reads > 0) {
		speed = [NSString stringWithFormat:@"read %.0f tokens a second", now.reads];
	}
	if (_scale != text_scale()) {		/* the keys A- and A+ */
		_scale = text_scale();
		_state.font = [UIFont systemFontOfSize:15 * _scale weight:UIFontWeightSemibold];
		_speed.font = [UIFont monospacedDigitSystemFontOfSize:14 * _scale weight:UIFontWeightRegular];
	}
	_state.text = state;
	_speed.text = speed;
	_dot.backgroundColor = colour;
	_state.superview.accessibilityLabel = speed.length ? [NSString stringWithFormat:@"%@, %@", state, speed]
	                                                   : state;
}

/* A key under the terminal: something to type, or something to do. */
- (void)pressed:(NSString *)what
{
	if ([what isEqualToString:@"@proc"]) {
		[self goProc];
	} else if ([what isEqualToString:@"@dev"]) {
		[self goDev];
	} else if ([what isEqualToString:@"@dashboard"]) {
		[self dashboard];
	} else if ([what isEqualToString:@"@tellme"]) {
		[self ask];
	} else if ([what isEqualToString:@"@enter"]) {
		[_terminal insertText:@"\r"];
	} else if ([what isEqualToString:@"@bigger"] || [what isEqualToString:@"@smaller"]) {
		[_terminal bigger:[what isEqualToString:@"@bigger"]];
		[self showState];
	} else if ([what isEqualToString:@"@keyboard"]) {
		if (_terminal.isFirstResponder) [_terminal resignFirstResponder];
		else [_terminal becomeFirstResponder];
	} else if ([what isEqualToString:@"@ctrl"]) {
		[_terminal becomeFirstResponder];	/* the letter that follows needs the keyboard */
	} else if (![what hasPrefix:@"@"]) {
		[_terminal insertText:what];
	}
}

/* Go to a folder and list it. */
- (void)go:(NSString *)folder
{
	if ([_terminal run:[NSString stringWithFormat:@"cd %@\rll\r", folder]]) return;
	[[UINotificationFeedbackGenerator new] notificationOccurred:UINotificationFeedbackTypeError];
}

/* The word tellme at the prompt, and the keyboard: only the question is left to type. */
- (void)ask
{
	if ([_terminal run:@"tellme "]) [_terminal becomeFirstResponder];
	else [[UINotificationFeedbackGenerator new] notificationOccurred:UINotificationFeedbackTypeError];
}

- (void)goProc { [self go:@"/proc"]; }
- (void)goDev  { [self go:@"/dev"]; }

/* iOS takes the sockets away while the app sleeps, and the phone may be in another Wi-Fi now. */
- (void)awake
{
	if (_machine.guests) [_machine letGuestsIn:YES];
	keep_awake(_machine);
}

/* The dashboard that is open, or a new one; nil when something else is in front. */
- (Dashboard *)openDashboard
{
	UIViewController *front = self.presentedViewController;
	if (front) return [front isKindOfClass:Dashboard.class] ? (Dashboard *)front : nil;
	[_terminal resignFirstResponder];
	Dashboard *d = [[Dashboard alloc] initWithMachine:_machine model:_model];
	d.modalPresentationStyle = UIModalPresentationFullScreen;
	[self presentViewController:d animated:YES completion:nil];
	return d;
}

- (void)dashboard { [self openDashboard]; }

- (void)showModel
{
	NSString *text = nil;
	const long have = (long)(_model.have / 1000000), size = (long)(_model.size / 1000000);
	switch (_model.state) {
	case ModelMissing:
		text = @"Get the language model: 3 GB, over Wi-Fi";
		break;
	case ModelComing:
		text = [NSString stringWithFormat:@"%ld of %ld MB.  Tap to stop", have, size];
		break;
	case ModelChecking:
		text = @"Checking the model...";
		break;
	case ModelHere:
		text = @"The model is here.  Tap to restart kappara";
		break;
	case ModelFailed:
		text = [NSString stringWithFormat:@"No model: %@  Tap to try again", _model.problem];
		break;
	}
	UIButtonConfiguration *look = _modelButton.configuration;
	look.title = text;
	_modelButton.configuration = look;
	_modelButton.hidden = _machine.hasModel;
	if (_model.state != ModelComing) fprintf(stderr, "\nmodel: %s\n", text.UTF8String);
}

- (void)modelPressed
{
	if (_model.state == ModelHere) [_machine restart];
	else if (_model.state == ModelComing) [_model stop];
	else [_model start];
}

- (void)viewDidAppear:(BOOL)animated
{
	[super viewDidAppear:animated];
	[_terminal becomeFirstResponder];
}

- (UIStatusBarStyle)preferredStatusBarStyle { return UIStatusBarStyleLightContent; }

- (void)say:(NSString *)text
{
	text = [NSString stringWithFormat:@"\r\n\033[0;1m%@\033[0m\r\n", text];
	[_terminal write:[text dataUsingEncoding:NSUTF8StringEncoding]];
}

- (void)machineWrote:(NSData *)bytes
{
	[_terminal write:bytes];
	if (_machine.hasModel) _modelButton.hidden = YES;	/* it restarted with it */
	if (!_toType.count) return;
	/* Not at a prompt: when kappara starts, its messages end up in the middle of it. */
	[NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(typeNext) object:nil];
	[self performSelector:@selector(typeNext) withObject:nil afterDelay:1.5];
}

/* After what kappara answers with nothing in the terminal. */
- (void)typeNextIn:(double)seconds
{
	if (_toType.count) [self performSelector:@selector(typeNext) withObject:nil afterDelay:seconds];
}

- (void)typeNext
{
	/* What the one before began on the dashboard has to be seen first.  By the clock alone a replay was
	 * held in its first moment, on a slow Mac. */
	UIViewController *front = self.presentedViewController;
	if ([front isKindOfClass:Dashboard.class] && !((Dashboard *)front).ready) return [self typeNextIn:0.5];
	if (!_terminal.showsEnd) fputs("\napp: the last line is not on the screen\n", stderr);
	NSString *next = _toType.firstObject;
	[_toType removeObjectAtIndex:0];
	if ([next isEqualToString:@"@restart"]) return [_machine restart];
	if ([next hasPrefix:@"@dashboard"]) {
		[[self openDashboard] goToScreen:[next substringFromIndex:10].intValue];
		return [self typeNextIn:3];
	}
	if ([next isEqualToString:@"@snapshot"] || [next isEqualToString:@"@record"]) {
		[[self openDashboard] recordPressed];
		return [self typeNextIn:4];		/* a snapshot takes a second, and four questions to kappara */
	}
	if ([next isEqualToString:@"@play"]) {
		[[self openDashboard] playPressed];
		return [self typeNextIn:8];
	}
	if ([next isEqualToString:@"@eevdf"] || [next isEqualToString:@"@ts"]) {
		[[self openDashboard] choose:[next isEqualToString:@"@eevdf"]];
		return [self typeNextIn:3];
	}
	if ([next isEqualToString:@"@tab"]) {
		[[self openDashboard] otherTab];
		return [self typeNextIn:3];
	}
	if ([next isEqualToString:@"@down"]) {
		[[self openDashboard] scrollBy:99];
		fputs("\ndashboard: the last card\n", stderr);
		return [self typeNextIn:3];
	}
	if ([next isEqualToString:@"@switch"]) {
		[[self openDashboard] schedulerPressed];
		fputs("\ndashboard: asks\n", stderr);
		return;
	}
	if ([next isEqualToString:@"@tour"]) {
		_tour = 0;
		return [self tourNext];
	}
	if ([next isEqualToString:@"@room"]) {
		Dashboard *d = [self openDashboard];
		[d goToScreen:Dashboard.screens - 1];	/* the test is the last card of the last screen */
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
			[d scrollBy:99];
			[d roomPressed];
		});
		return;
	}
	if ([next isEqualToString:@"@proc"]) return [self goProc];
	if ([next isEqualToString:@"@dev"]) return [self goDev];
	if ([next isEqualToString:@"@tellme"]) return [self ask];
	if ([next isEqualToString:@"@bigger"] || [next isEqualToString:@"@smaller"]) {
		[self pressed:next];
		return [self typeNextIn:1];		/* kappara hears of it a moment later */
	}
	if ([next isEqualToString:@"@green"]) {
		[self changeLook];
		return [self typeNextIn:1];
	}
	if ([next isEqualToString:@"@open"]) {
		[_machine letGuestsIn:YES];
		fprintf(stderr, "\nguests: %s\n", _machine.guests.UTF8String ?: "no");
		return [self typeNext];
	}
	if ([next isEqualToString:@"@look"]) {
		[self dashboard];
		return [self performSelector:@selector(closeDashboard) withObject:nil afterDelay:3];
	}
	next = [next stringByAppendingString:@"\r"];
	[_machine type:[next dataUsingEncoding:NSUTF8StringEncoding]];
}

/* The next screen of the dashboard.  It has kappara's numbers a second later, and its pictures
 * of the last minute need no time: every screen keeps them from when the dashboard opened. */
- (void)tourNext
{
	if (_tour >= Dashboard.screens) {
		fputs("\ntoured\n", stderr);
		return;
	}
	const int screen = _tour++;
	NSString *name = [[self openDashboard] goToScreen:screen];
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
		fprintf(stderr, "\nscreen: %d %s\n", screen, name.UTF8String ?: "none");
		[self tourWaits:screen since:[NSDate date]];
	});
}

/* A screen of the tour stays until the test is done with it, which then leaves a file pictured-5 in
 * the app's folder, and until it has been seen (`ready`).  The simulated iPhone on GitHub's Mac
 * needs 15 seconds for a picture, and with a fixed time for each screen the pictures showed a
 * later screen than their names said.  Without a test the next screen comes after a minute. */
- (void)tourWaits:(int)screen since:(NSDate *)since
{
	NSString *folder = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory,
	                                                       NSUserDomainMask, YES).firstObject;
	NSString *taken = [folder stringByAppendingPathComponent:
		[NSString stringWithFormat:@"pictured-%d", screen]];
	const BOOL done = [self openDashboard].ready && [NSFileManager.defaultManager fileExistsAtPath:taken];
	if (done || -since.timeIntervalSinceNow > 60) return [self tourNext];
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 2), dispatch_get_main_queue(),
	               ^{ [self tourWaits:screen since:since]; });
}

- (void)closeDashboard
{
	[self dismissViewControllerAnimated:YES completion:^{
		fputs("\nlooked\n", stderr);
		if (self->_toType.count) [self typeNext];
	}];
}

- (void)machineStopped
{
	[self say:@"kappara is off.  The dashboard can switch it on again."];
}

@end

@interface SceneDelegate : UIResponder <UIWindowSceneDelegate>
@property (nonatomic) UIWindow *window;
@end

@implementation SceneDelegate
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session
      options:(UISceneConnectionOptions *)options
{
	static TerminalController *terminal;	/* the machine lives longer than a window */
	if (!terminal) terminal = [TerminalController new];
	self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)scene];
	self.window.rootViewController = terminal;
	[self.window makeKeyAndVisible];
}
@end

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@end

@implementation AppDelegate
@end

int main(int argc, char **argv)
{
	@autoreleasepool {
		return UIApplicationMain(argc, argv, nil, NSStringFromClass(AppDelegate.class));
	}
}
