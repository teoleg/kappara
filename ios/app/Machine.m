/*
 * ios/app/Machine.m -- the emulated computer, as the app sees it
 */
#import "Machine.h"

#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <unistd.h>

#include "../emu/emu.h"
#include "../emu/net.h"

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
- (void)stopped:(BOOL)again;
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
	const BOOL again = machine.again;	/* kappara itself wants that */
	machine_free();
	dispatch_async(dispatch_get_main_queue(), ^{
		[the_machine show];
		[the_machine stopped:again];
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

@implementation Machine {
	BOOL             _again;	/* start again when it has stopped */
	BOOL             _stopping;	/* it was asked to stop */
	NSDate          *_started;
	NSMutableData   *_waiting;	/* typed, but the serial port was full */
	dispatch_queue_t _asking;
}

static NSString *in_folder(NSString *name)
{
	return [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES)
		.firstObject stringByAppendingPathComponent:name];
}

+ (NSString *)modelFile { return in_folder(@"gemma4.model"); }

- (NSString *)start
{
	NSString *disk   = in_folder(@"home.img");
	NSString *model  = Machine.modelFile;
	NSString *kernel = [NSBundle.mainBundle pathForResource:@"kernel" ofType:@"img"];
	if (!kernel) return @"the kernel is not in the app";
	if (!have_disk(disk.fileSystemRepresentation)) return @"there is no space for the disk";
	/* Its table is in a second file next to it (ModelDownload.m). */
	_hasModel = [NSFileManager.defaultManager fileExistsAtPath:model]
	         && [NSFileManager.defaultManager fileExistsAtPath:[model stringByAppendingString:@".2"]];

	the_machine   = self;
	if (!wrote) wrote = [NSMutableData data];
	copy_to_log   = [NSUserDefaults.standardUserDefaults boolForKey:@"log"];
	serial_output = output;
	const struct machine_parts parts = {
		.cpus = 4, .megabytes = 256, .net = 1,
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
	if (failed) return @"cannot start a thread";
	_isOn    = YES;
	_again   = _stopping = NO;
	_started = [NSDate date];
	_waiting = [NSMutableData data];
	return nil;
}

- (void)stopped:(BOOL)again
{
	_isOn = NO;
	NSString *wrong = again || _again ? [self start] : nil;
	if (!_isOn) [self.screen machineStopped];
	if (wrong) NSLog(@"kappara cannot start: %@", wrong);
}

- (NSTimeInterval)onFor { return _isOn ? -_started.timeIntervalSinceNow : 0; }

/* Questions wait for kappara's answer, so not on the main thread. */
- (dispatch_queue_t)asking
{
	if (!_asking) _asking = dispatch_queue_create("kappara status", DISPATCH_QUEUE_SERIAL);
	return _asking;
}

/* In a Wi-Fi, or of the hotspot that this phone is itself.  Never the mobile network. */
static uint32_t own_address(void)
{
	struct ifaddrs *all = NULL;
	uint32_t ip = 0;
	if (getifaddrs(&all)) return 0;
	for (struct ifaddrs *a = all; a; a = a->ifa_next) {
		if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !(a->ifa_flags & IFF_UP)) continue;
		const uint32_t it = ntohl(((struct sockaddr_in *)(void *)a->ifa_addr)->sin_addr.s_addr);
		if (it >> 16 == 0xa9fe) continue;	/* made up, for lack of a real one */
		if (!strcmp(a->ifa_name, "en0")) { ip = it; break; }
		if (!strncmp(a->ifa_name, "bridge", 6)) ip = it;
	}
	freeifaddrs(all);
	return ip;
}

- (BOOL)letGuestsIn:(BOOL)on
{
	const uint32_t ip = on ? own_address() : 0;
	const BOOL works = !net_let_in(ip) && (ip || !on);
	_guests = works && on ? [NSString stringWithFormat:@"%u.%u.%u.%u", ip >> 24, ip >> 16 & 255,
	                                                  ip >> 8 & 255, ip & 255] : nil;
	return works;
}

- (void)switchOff
{
	if (!_isOn || _stopping) return;
	_stopping = YES;
	dispatch_async(self.asking, ^{ free(monitor_ask("halt")); });
}

- (void)restart
{
	_again = YES;
	if (_isOn) [self switchOff];
	else [self stopped:YES];
}

void write_text(const char *format, ...)
{
	static FILE *file;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		if ([NSUserDefaults.standardUserDefaults boolForKey:@"texts"])
			file = fopen(in_folder(@"texts").fileSystemRepresentation, "w");
	});
	if (!file) return;
	va_list values;
	va_start(values, format);
	vfprintf(file, format, values);
	va_end(values);
	fflush(file);
}

/* A file of /proc, or NULL.  free() it. */
static char *answer(const char *file)
{
	char *text = monitor_ask(file);
	if (text) write_text("\nanswer: %s %zu\n%s", file, strlen(text), text);
	return text;
}

static BOOL ask(struct status *s, const char *file, int (*parse)(struct status *, const char *))
{
	char *text = answer(file);
	BOOL ok = text && parse(s, text);
	free(text);
	return ok;
}

- (void)status:(void (^)(BOOL, struct status))then
{
	dispatch_async(self.asking, ^{
		struct status s = { 0 };
		BOOL ok = ask(&s, "cpuload", status_cpuload) && ask(&s, "intr", status_intr)
		       && ask(&s, "ps", status_ps)
		       && ask(&s, "meminfo", status_meminfo) && ask(&s, "mounts", status_mounts)
		       && ask(&s, "netif", status_netif) && ask(&s, "tcp", status_tcp)
		       && ask(&s, "slabinfo", status_slabinfo);
		if (ok) {			/* without these the rest is still good */
			ask(&s, "streams", status_streams);
			ask(&s, "arp", status_arp);
			ask(&s, "tellme", status_tellme);
		}
		dispatch_async(dispatch_get_main_queue(), ^{ then(ok, s); });
	});
}

- (void)file:(const char *)name then:(void (^)(NSString *))then
{
	dispatch_async(self.asking, ^{
		char *says = answer(name);
		NSString *text = says ? @(says) : nil;
		free(says);
		dispatch_async(dispatch_get_main_queue(), ^{ then(text); });
	});
}

- (void)now:(void (^)(NSString *))then    { [self file:"runq" then:then]; }
- (void)layers:(void (^)(NSString *))then { [self file:"layers" then:then]; }
- (void)blocks:(void (^)(NSString *))then { [self file:"bio" then:then]; }
- (void)buffers:(void (^)(NSString *))then { [self file:"buf" then:then]; }
- (void)extents:(void (^)(NSString *))then { [self file:"extents" then:then]; }
- (void)use:(BOOL)eevdf then:(void (^)(NSString *))then { [self file:eevdf ? "eevdf" : "ts" then:then]; }

/* A command for ftrace.  nil: kappara has nothing to say against it. */
static NSString *ask_ftrace(const char *command)
{
	char *says = monitor_ask(command);
	NSString *wrong = !says ? @"no answer" : *says ? @(says) : nil;
	free(says);
	return wrong;
}

/* The lines that one can type too: docs/FTRACE.md.  There is room for about 10,000 steps.  When it is full before the
 * second is over, the first ones stay and the others are not written down (ADR-0076).  Meanwhile nobody else here asks
 * kappara anything, or its work on the answers would be in the snapshot too. */
- (void)second:(void (^)(void *, size_t, NSString *))then
{
	dispatch_async(self.asking, ^{
		static const char *const begin[] = { "ftrace buffer_size_kb 480", "ftrace trace_options nooverwrite",
		                                     "ftrace set_event irq,sched,ipi,syscalls" };
		NSString *wrong = nil;
		void *all = NULL;
		size_t n = 0;
		for (int i = 0; i < 3 && !wrong; i++) wrong = ask_ftrace(begin[i]);
		if (!wrong) [NSThread sleepForTimeInterval:1];
		NSString *no = ask_ftrace("ftrace off");
		ask_ftrace("ftrace trace_options overwrite");	/* as it was.  What is written down stays, for ftrace dump */
		if (!wrong && !no) all = monitor_raw("trace_pipe_raw", &n);
		then(all, n, all ? nil : wrong ?: no ?: @"no answer");
	});
}

- (struct model_now)model
{
	const struct model_speed m = model_speed();
	return (struct model_now){
		.does = m.does == NOW_READS ? ModelReads : m.does == NOW_WRITES ? ModelWrites : ModelIdle,
		.tokens = m.tokens, .reads = m.read, .writes = m.write,
	};
}

- (struct model_work)modelWork
{
	const struct model_history h = model_history();
	struct model_work w = { .read = h.read, .wrote = h.wrote, .seconds = h.seconds, .pieces = h.pieces };
	_Static_assert(MODEL_LAST == MODEL_PIECES, "as many pieces as the emulator keeps");
	for (int i = 0; i < MODEL_LAST; i++) {
		w.last[i].read    = h.last[i].read;
		w.last[i].wrote   = h.last[i].wrote;
		w.last[i].read_s  = h.last[i].read_s;
		w.last[i].write_s = h.last[i].write_s;
	}
	return w;
}

- (NSString *)modelLoops
{
	int threads;
	const char *loops = model_loops(&threads);
	if (!threads) return nil;
	return [NSString stringWithFormat:threads == 1 ? @"%s, on %d thread" : @"%s, on %d threads",
	                                  loops, threads];
}

- (NSString *)processor { return @(cpu_says()); }

- (void)windowIs:(int)cols by:(int)rows { window_size((unsigned)cols, (unsigned)rows); }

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
	if (!_isOn) return;
	BOOL idle = _waiting.length == 0;
	[_waiting appendData:bytes];
	if (idle) [self feed:_waiting];
}

- (void)feed:(NSMutableData *)waiting
{
	if (waiting != _waiting) return;	/* that was for the machine before */
	size_t took = serial_input(waiting.bytes, waiting.length);
	[waiting replaceBytesInRange:NSMakeRange(0, took) withBytes:NULL length:0];
	if (!waiting.length) return;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC),
	               dispatch_get_main_queue(), ^{ [self feed:waiting]; });
}

@end
