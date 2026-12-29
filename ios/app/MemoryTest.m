/*
 * ios/app/MemoryTest.m -- the test in memtest.h, for the dashboard
 */
#import "MemoryTest.h"

#import <UIKit/UIKit.h>
#include <errno.h>
#include <string.h>

#include "memtest.h"

@implementation MemoryTest {
	struct memtest _test;
}

+ (instancetype)shared
{
	static MemoryTest *it;
	if (!it) it = [MemoryTest new];
	return it;
}

- (instancetype)init
{
	if (!(self = [super init])) return nil;
	_rows = @[];
	[NSNotificationCenter.defaultCenter addObserver:self selector:@selector(left)
		name:UIApplicationDidEnterBackgroundNotification object:nil];
	return self;
}

- (void)left { __atomic_store_n(&_test.stop, 1, __ATOMIC_RELAXED); }

- (int)percent { return __atomic_load_n(&_test.percent, __ATOMIC_RELAXED); }

- (void)start
{
	if (_works) return;
	_works  = YES;
	_result = nil;
	_rows   = @[];
	/* Today's model, one between, and the one that we would like. */
	_test = (struct memtest){ .mb = { 900, 1200, 1500 }, .seconds = 4, .pause = 10 };
	NSString *file = [NSTemporaryDirectory() stringByAppendingPathComponent:@"memory-test"];
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		const int error = memtest(&self->_test, file.fileSystemRepresentation);
		dispatch_async(dispatch_get_main_queue(), ^{ [self ended:error]; });
	});
}

- (void)ended:(int)error
{
	NSMutableArray *rows = [NSMutableArray array];
	double least = 1e9, slowest = 0;
	for (int i = 0; i < _test.runs; i++) {
		const struct memtest_run *r = &_test.run[i];
		const BOOL again = i == MEMTEST_SIZES;
		[rows addObject:@[[NSString stringWithFormat:@"%.1f GB%@", r->mb / 1000.0,
				again ? @", after a pause" : i ? @"" : @", like today's model"],
			[NSString stringWithFormat:@"%.1f times a second", r->rounds]]];
		fprintf(stderr, "\nmemory: %d MB, first %.2f s, then %.1f a second, slowest %.3f s\n",
		        r->mb, r->first, r->rounds, r->slowest);
		if (r->mb != _test.mb[MEMTEST_SIZES - 1]) continue;
		least   = MIN(least, r->rounds);
		slowest = MAX(slowest, MAX(r->slowest, again ? r->first : 0));
	}
	if (error == ENOSPC) _result = @"There is not enough free storage.  It takes 1.5 GB for a moment.";
	else if (error == ECANCELED) _result = @"It stopped because the app was left.  Please try again.";
	else if (error) _result = [NSString stringWithFormat:@"It did not work: %s", strerror(error)];
	else {
		[rows addObject:@[@"Longest wait with 1.5 GB", [NSString stringWithFormat:@"%.2f s", slowest]]];
		_result = least >= 10 ? @"Good: there is room for a model of 1.5 GB."
		        : least >= 4  ? @"Just enough: a model of 1.5 GB would work, but slowly."
		                      : @"Too tight: a model of 1.5 GB would be very slow.";
	}
	_rows  = rows;
	_works = NO;
	fprintf(stderr, "\nroom: %s\n", _result.UTF8String);
	if (self.ended) self.ended();
}

@end
