/*
 * ios/app/main.m -- kappara as an app: a terminal on the emulated computer (docs/APP.md)
 *
 * For tests there are two arguments:
 *
 *   -log YES         what kappara writes goes to stderr too
 *   -fetch YES       fetch the model without waiting for a finger
 *   -type COMMANDS   type these, `;` between them, each when kappara has been silent for a while
 */
#import <UIKit/UIKit.h>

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
	UIStackView *all = [[UIStackView alloc] initWithArrangedSubviews:@[_modelButton, _terminal]];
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
		text = @"The model is here.  Close kappara and open it again";
		break;
	case ModelFailed:
		text = [NSString stringWithFormat:@"No model: %@  Tap to try again", _model.problem];
		break;
	}
	UIButtonConfiguration *look = _modelButton.configuration;
	look.title = text;
	_modelButton.configuration = look;
	_modelButton.hidden = NO;
	if (_model.state != ModelComing) fprintf(stderr, "\nmodel: %s\n", text.UTF8String);
}

- (void)modelPressed
{
	if (_model.state == ModelComing) [_model stop];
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
	if (!_toType.count) return;
	/* Not at a prompt: when kappara starts, its messages end up in the middle of it. */
	[NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(typeNext) object:nil];
	[self performSelector:@selector(typeNext) withObject:nil afterDelay:1.5];
}

- (void)typeNext
{
	if (!_terminal.showsEnd) fputs("\napp: the last line is not on the screen\n", stderr);
	NSString *next = [_toType.firstObject stringByAppendingString:@"\r"];
	[_toType removeObjectAtIndex:0];
	[_machine type:[next dataUsingEncoding:NSUTF8StringEncoding]];
}

- (void)machineStopped
{
	[self say:@"kappara is off.  To start it again, close the app and open it."];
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
