/*
 * ios/app/Machine.m -- the emulated computer, as the app sees it
 */
#import "Machine.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include "../emu/emu.h"

static const off_t disk_size = 64 << 20;

/* What kappara wrote and the screen has not shown yet.  The emulator gives one byte at a
 * time, from the thread of the CPU that wrote it. */
static pthread_mutex_t wrote_lock = PTHREAD_MUTEX_INITIALIZER;
static NSMutableData *wrote;
static BOOL told;			/* the main thread knows that there is something */
static BOOL copy_to_log;
static __weak Machine *the_machine;

@interface Machine ()
- (void)show;
@end

static void output(uint8_t c)
{
	pthread_mutex_lock(&wrote_lock);
	[wrote appendBytes:&c length:1];
	BOOL tell = !told;
	told = YES;
	pthread_mutex_unlock(&wrote_lock);
	if (copy_to_log) fputc(c, stderr);
	if (tell) dispatch_async(dispatch_get_main_queue(), ^{ [the_machine show]; });
}

static void *run(void *unused)
{
	(void)unused;
	pthread_setname_np("kappara CPU 0");
	machine_run();
	dispatch_async(dispatch_get_main_queue(), ^{
		[the_machine show];
		[the_machine.screen machineStopped];
	});
	return NULL;
}

/* A new disk is empty.  The file takes space only where something was written. */
static BOOL have_disk(const char *path)
{
	int fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0644);
	if (fd < 0) return errno == EEXIST;
	BOOL ok = ftruncate(fd, disk_size) == 0;
	close(fd);
	if (!ok) unlink(path);
	return ok;
}

@implementation Machine

static NSString *in_folder(NSString *name)
{
	return [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES)
		.firstObject stringByAppendingPathComponent:name];
}

+ (NSString *)modelFile { return in_folder(@"smollm2.model"); }

- (NSString *)start
{
	NSString *disk   = in_folder(@"home.img");
	NSString *model  = Machine.modelFile;
	NSString *kernel = [NSBundle.mainBundle pathForResource:@"kernel" ofType:@"img"];
	if (!kernel) return @"the kernel is not in the app";
	if (!have_disk(disk.fileSystemRepresentation)) return @"there is no space for the disk";
	_hasModel = [NSFileManager.defaultManager fileExistsAtPath:model];

	the_machine   = self;
	wrote         = [NSMutableData data];
	copy_to_log   = [NSUserDefaults.standardUserDefaults boolForKey:@"log"];
	serial_output = output;
	const struct machine_parts parts = {
		.cpus = 4, .megabytes = 256,
		.kernel = kernel.fileSystemRepresentation,
		.disk   = disk.fileSystemRepresentation,
		.model  = _hasModel ? model.fileSystemRepresentation : NULL,
	};
	const char *wrong = machine_new(&parts);
	if (wrong) return @(wrong);

	pthread_attr_t a;
	pthread_t thread;
	pthread_attr_init(&a);
	pthread_attr_set_qos_class_np(&a, QOS_CLASS_USER_INITIATED, 0);
	pthread_attr_setstacksize(&a, 1 << 20);
	int failed = pthread_create(&thread, &a, run, NULL);
	pthread_attr_destroy(&a);
	return failed ? @"cannot start a thread" : nil;
}

- (void)show
{
	pthread_mutex_lock(&wrote_lock);
	NSData *bytes = wrote;
	wrote = [NSMutableData data];
	told = NO;
	pthread_mutex_unlock(&wrote_lock);
	if (bytes.length) [self.screen machineWrote:bytes];
}

/* The serial port holds only so much: what does not fit waits. */
- (void)type:(NSData *)bytes
{
	static NSMutableData *waiting;
	if (!waiting) waiting = [NSMutableData data];
	BOOL idle = waiting.length == 0;
	[waiting appendData:bytes];
	if (idle) [self feed:waiting];
}

- (void)feed:(NSMutableData *)waiting
{
	size_t took = serial_input(waiting.bytes, waiting.length);
	[waiting replaceBytesInRange:NSMakeRange(0, took) withBytes:NULL length:0];
	if (!waiting.length) return;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC),
	               dispatch_get_main_queue(), ^{ [self feed:waiting]; });
}

@end
