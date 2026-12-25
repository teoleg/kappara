/*
 * ios/app/main.m -- kappara as an app: a terminal on the emulated computer (docs/APP.md)
 *
 * For tests there are two arguments:
 *
 *   -log YES         what kappara writes goes to stderr too
 *   -type COMMANDS   type these, `;` between them, each when kappara has been silent for a while
 */
#import <UIKit/UIKit.h>

#import "Machine.h"
#import "TerminalView.h"

@interface TerminalController : UIViewController <MachineScreen>
@end

@implementation TerminalController {
	Machine        *_machine;
	TerminalView   *_terminal;
	NSMutableArray<NSString *> *_toType;
}

- (void)viewDidLoad
{
	[super viewDidLoad];
	_terminal = [[TerminalView alloc] initWithFrame:self.view.bounds];
	_terminal.translatesAutoresizingMaskIntoConstraints = NO;
	self.view.backgroundColor = _terminal.backgroundColor;
	[self.view addSubview:_terminal];
	UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
	[NSLayoutConstraint activateConstraints:@[
		[_terminal.topAnchor constraintEqualToAnchor:safe.topAnchor],
		[_terminal.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
		[_terminal.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
		[_terminal.bottomAnchor constraintEqualToAnchor:self.view.keyboardLayoutGuide.topAnchor],
	]];

	NSString *commands = [NSUserDefaults.standardUserDefaults stringForKey:@"type"];
	_toType = [[commands componentsSeparatedByString:@";"] mutableCopy];

	_machine = [Machine new];
	_machine.screen = self;
	__weak Machine *machine = _machine;
	_terminal.typed = ^(NSData *bytes) { [machine type:bytes]; };
	NSString *wrong = [_machine start];
	if (wrong) [self say:[@"kappara cannot start: " stringByAppendingString:wrong]];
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
