/*
 * ios/app/main.m -- kappara as an app: a terminal on the emulated computer (docs/APP.md)
 *
 * For tests there are two arguments:
 *
 *   -log YES         what kappara writes goes to stderr too
 *   -fetch YES       fetch the model without waiting for a finger
 *   -type COMMANDS   type these, `;` between them, each when kappara has been silent for a while.
 *                    @restart and @dashboard are not typed but do what the buttons do;
 *                    @dashboard 1 also scrolls it down by a screen;
 *                    @look opens the dashboard for 3 seconds, @open lets other computers in,
 *                    @proc and @dev are the buttons with these names
 */
#import <UIKit/UIKit.h>

#import "Charts.h"
#import "Dashboard.h"
#import "Machine.h"
#import "ModelDownload.h"
#import "TerminalView.h"

@interface TerminalController : UIViewController <MachineScreen>
@end

@implementation TerminalController {
	Machine        *_machine;
	TerminalView   *_terminal;
	ModelDownload  *_model;		/* nil: it is here */
	UIButton       *_modelButton;
	NSMutableArray<NSString *> *_toType;
}

- (void)viewDidLoad
{
	[super viewDidLoad];
	_terminal = [[TerminalView alloc] initWithFrame:self.view.bounds];
	self.view.backgroundColor = _terminal.backgroundColor;
	_modelButton = [UIButton buttonWithConfiguration:UIButtonConfiguration.filledButtonConfiguration
	                                   primaryAction:nil];
	[_modelButton addTarget:self action:@selector(modelPressed)
	       forControlEvents:UIControlEventTouchUpInside];
	_modelButton.hidden = YES;
	UIStackView *all = [[UIStackView alloc]
		initWithArrangedSubviews:@[self.bar, _modelButton, _terminal]];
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

	NSString *commands = [NSUserDefaults.standardUserDefaults stringForKey:@"type"];
	_toType = [[commands componentsSeparatedByString:@";"] mutableCopy];

	[NSNotificationCenter.defaultCenter addObserver:self selector:@selector(awake)
	                                           name:UIApplicationDidBecomeActiveNotification
	                                         object:nil];
	_machine = [Machine new];
	_machine.screen = self;
	__weak Machine *machine = _machine;
	_terminal.typed = ^(NSData *bytes) { [machine type:bytes]; };
	NSString *wrong = [_machine start];
	if (wrong) [self say:[@"kappara cannot start: " stringByAppendingString:wrong]];
	if (_machine.hasModel) return;
	_model = [[ModelDownload alloc] initWithFile:Machine.modelFile];
	__weak TerminalController *me = self;
	_model.changed = ^{ [me showModel]; };
	[self showModel];
	if ([NSUserDefaults.standardUserDefaults boolForKey:@"fetch"]) [_model start];
}

/* The line above the terminal. */
static UIButton *bar_button(NSString *title, id target, SEL does)
{
	UIButtonConfiguration *look = UIButtonConfiguration.plainButtonConfiguration;
	look.title = title;
	look.baseForegroundColor = accent_colour();
	look.contentInsets = NSDirectionalEdgeInsetsMake(6, 10, 6, 10);
	look.titleLineBreakMode = NSLineBreakByTruncatingTail;	/* one line; the usual is as many as it likes */
	UIButton *button = [UIButton buttonWithConfiguration:look primaryAction:nil];
	[button addTarget:target action:does forControlEvents:UIControlEventTouchUpInside];
	[button setContentHuggingPriority:UILayoutPriorityRequired
	                          forAxis:UILayoutConstraintAxisHorizontal];
	[button setContentCompressionResistancePriority:UILayoutPriorityRequired
	                                        forAxis:UILayoutConstraintAxisHorizontal];
	return button;
}

- (UIView *)bar
{
	UILabel *name = [UILabel new];
	name.text = @"kappara";
	name.font = [UIFont systemFontOfSize:15 weight:UIFontWeightSemibold];
	name.textColor = quiet_colour();
	UIButton *proc = bar_button(@"/proc", self, @selector(goProc));
	UIButton *dev  = bar_button(@"/dev", self, @selector(goDev));
	proc.accessibilityLabel = @"Go to slash proc and list it";
	dev.accessibilityLabel  = @"Go to slash dev and list it";
	UIButton *button = bar_button(@"Dashboard", self, @selector(dashboard));
	UIButtonConfiguration *look = button.configuration;
	look.image = [UIImage systemImageNamed:@"gauge.with.dots.needle.50percent"];
	look.imagePadding = 6;
	look.contentInsets = NSDirectionalEdgeInsetsMake(6, 10, 6, 4);
	button.configuration = look;
	UIStackView *bar = [[UIStackView alloc] initWithArrangedSubviews:@[name, proc, dev, button]];
	bar.layoutMarginsRelativeArrangement = YES;
	bar.directionalLayoutMargins = NSDirectionalEdgeInsetsMake(0, 10, 0, 6);
	return bar;
}

/* Go to a folder and list it. */
- (void)go:(NSString *)folder
{
	if ([_terminal run:[NSString stringWithFormat:@"cd %@\rll\r", folder]]) return;
	[[UINotificationFeedbackGenerator new] notificationOccurred:UINotificationFeedbackTypeError];
}

- (void)goProc { [self go:@"/proc"]; }
- (void)goDev  { [self go:@"/dev"]; }

/* iOS takes the sockets away while the app sleeps, and the phone may be in another Wi-Fi now. */
- (void)awake
{
	if (_machine.guests) [_machine letGuestsIn:YES];
	keep_awake(_machine);
}

- (void)dashboard
{
	if (self.presentedViewController) return;
	[_terminal resignFirstResponder];
	Dashboard *d = [[Dashboard alloc] initWithMachine:_machine model:_model];
	d.modalPresentationStyle = UIModalPresentationFullScreen;
	[self presentViewController:d animated:YES completion:nil];
}

- (void)showModel
{
	NSString *text = nil;
	const long have = (long)(_model.have / 1000000), size = (long)(_model.size / 1000000);
	switch (_model.state) {
	case ModelMissing:
		text = @"Get the language model: 0.9 GB, over Wi-Fi";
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

- (void)typeNext
{
	if (!_terminal.showsEnd) fputs("\napp: the last line is not on the screen\n", stderr);
	NSString *next = _toType.firstObject;
	[_toType removeObjectAtIndex:0];
	if ([next isEqualToString:@"@restart"]) return [_machine restart];
	if ([next hasPrefix:@"@dashboard"]) {
		const int down = [next substringFromIndex:10].intValue;
		[self dashboard];
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC), dispatch_get_main_queue(),
		               ^{ [(Dashboard *)self.presentedViewController scrollBy:down]; });
		return;
	}
	if ([next isEqualToString:@"@room"]) {
		[self dashboard];
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(),
		               ^{ [(Dashboard *)self.presentedViewController roomPressed]; });
		return;
	}
	if ([next isEqualToString:@"@proc"]) return [self goProc];
	if ([next isEqualToString:@"@dev"]) return [self goDev];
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
