/*
 * ios/app/Pages.m -- what all screens of the dashboard have in common
 */
#import "Pages.h"

@implementation DashboardPage

- (instancetype)initWithMachine:(Machine *)machine
{
	self = [super init];
	if (!self) return nil;
	_machine = machine;
	_sub = @"";
	return self;
}

- (NSString *)name    { return @""; }
- (NSString *)symbol  { return @""; }
- (UIImage *)picture  { return [UIImage systemImageNamed:self.symbol]; }
- (NSString *)heading { return self.name; }
- (UIView *)beside    { return nil; }
- (NSArray<NSString *> *)views { return @[self.name]; }
- (NSArray<UIView *> *)cards:(NSUInteger)view { return @[]; }
- (BOOL)fits          { return NO; }

- (void)keep:(const struct status *)s changed:(const struct status_change *)c {}
- (void)show:(const struct status *)s changed:(const struct status_change *)c {}
- (void)showNothing {}
- (void)tick {}

@end
