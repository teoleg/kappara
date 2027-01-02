/*
 * ios/app/Machine.h -- the emulated computer, as the app sees it
 *
 * There is one.  Its files are in the app's folder, which the Files app shows:
 *
 *   home.img         the disk with /home; made here, kappara formats it
 *   gemma4.model     the language model, if it is there, and gemma4.model.2, its table
 */
#import <Foundation/Foundation.h>

#include "status.h"

/* What the model does, how many tokens that were so far, and how many a second it read and wrote
 * lately, 0: not known yet. */
struct model_now {
	enum { ModelIdle, ModelReads, ModelWrites } does;
	int    tokens;
	double reads, writes;
};

/* What the model did since kappara started: its tokens, the seconds that it computed, and the
 * last pieces of its work, the newest first.  A piece is one text that a program asked about:
 * tellme begins one for each question.  The one that is going on is among them. */
enum { MODEL_LAST = 4 };
struct model_work {
	double read, wrote, seconds;
	int    pieces;			/* how many there were so far */
	struct {
		int    read, wrote;	/* tokens */
		double read_s, write_s;	/* and the seconds that they took */
	} last[MODEL_LAST];
};

@protocol MachineScreen
- (void)machineWrote:(NSData *)bytes;		/* both on the main thread */
- (void)machineStopped;
@end

@interface Machine : NSObject
@property (nonatomic, weak) id<MachineScreen> screen;
@property (nonatomic, readonly) BOOL isOn;
@property (nonatomic, readonly) BOOL hasModel;		/* it was there at the start */
@property (nonatomic, readonly) NSTimeInterval onFor;	/* seconds since the start */
+ (NSString *)modelFile;
- (NSString *)start;				/* nil, or what is wrong */
- (void)type:(NSData *)bytes;

/* Ask kappara to switch itself off, as its command `halt` does.  If it does not react, it is
 * stopped all the same.  Then machineStopped comes, or it starts again. */
- (void)switchOff;
- (void)restart;

/* Other computers may use telnet and FTP, as long as the app is open.  `guests` is this phone's address
 * for them; nil: they may not, or there is no Wi-Fi.  Returns NO when it did not work. */
@property (nonatomic, readonly) NSString *guests;
- (BOOL)letGuestsIn:(BOOL)on;

/* A replay goes on, and the phone must not lock itself: keep_awake() in Dashboard.h. */
@property (nonatomic) BOOL replays;

/* What kappara's /proc says; ok is NO when it did not answer.  On the main thread, later.  A
 * kappara that does not know one of the newer files (streams, arp, tellme) leaves its part
 * empty, and the rest is still good. */
- (void)status:(void (^)(BOOL ok, struct status s))then;
/* Who has a core and who waits for one at this moment, the text of /proc/runq (ADR-0032), or nil.  On the main
 * thread, later. */
- (void)now:(void (^)(NSString *text))then;
/* All that happens in a second, as ftrace writes it down: each interrupt, each step of the scheduler, each call from
 * core to core and each system call (ADR-0074; struct ftrace_raw, and its steps).  Who gets it frees it.  Or NULL, and
 * what is wrong.  Not on the main thread, later. */
- (void)second:(void (^)(void *all, size_t n, NSString *wrong))then;
/* What a read of each kind of file goes through, the text of /proc/layers, or nil.  On the main thread,
 * later. */
- (void)layers:(void (^)(NSString *text))then;
/* Each read() and write() of a file since the last look, with the blocks that it needed, the text of /proc/bio; and this
 * look begins a new record of them (ADR-0062). */
- (void)blocks:(void (^)(NSString *text))then;
/* What is in the buffers, and whose the blocks of the disks are: the texts of /proc/buf and /proc/extents (ADR-0063). */
- (void)buffers:(void (^)(NSString *text))then;
- (void)extents:(void (^)(NSString *text))then;
/* All programs go over to the scheduler EEVDF, or to that of System V, while they run (ADR-0034).  The
 * answer is who has a core and who waits then, as from now:. */
- (void)use:(BOOL)eevdf then:(void (^)(NSString *text))then;
@property (nonatomic, readonly) struct model_now model;
@property (nonatomic, readonly) struct model_work modelWork;

/* What computes the model: the loops that cmd/bigmodel.h was built with for this chip, and on how
 * many threads; nil when there is no model.  And the processor that kappara's programs find, which
 * is the emulator's and not this chip. */
@property (nonatomic, readonly) NSString *modelLoops, *processor;

/* The terminal has so many columns and rows. */
- (void)windowIs:(int)cols by:(int)rows;
@end

/* With -texts YES, for tools/check-screens.py: what kappara answers, and what the display shows, go into the
 * file `texts` in the app's folder.  Not to stderr: the simulated iPhone passes that on so slowly that four
 * looks at a second of the scheduler, 100 to 150 KB each, were not through after a minute and a half. */
void write_text(const char *format, ...) __attribute__((format(printf, 1, 2)));
