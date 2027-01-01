/*
 * ios/app/Pages.h -- the screens of the dashboard, one for each subject
 *
 * Each is in a file of its own.  Dashboard.m shows one of them at a time and asks kappara for all.
 */
#import <UIKit/UIKit.h>

#import "Machine.h"
#import "ModelDownload.h"

/* A screen: what it is called, the cards of each of its views, and how it shows kappara. */
@interface DashboardPage : NSObject
- (instancetype)initWithMachine:(Machine *)machine;
@property (nonatomic, readonly) Machine  *machine;
@property (nonatomic, readonly) NSString *name;		/* on its key at the bottom */
@property (nonatomic, readonly) NSString *symbol;	/* the picture on that key, one of iOS's, */
@property (nonatomic, readonly) UIImage  *picture;	/* or one that the screen draws itself */
@property (nonatomic, readonly) NSString *heading;	/* at the top, in big letters */
@property (nonatomic, readonly) UIView   *beside;	/* a switch of its own beside that, or nil */
@property (nonatomic, copy)     NSString *sub;		/* under it: how things are, in a few words, or nil */
@property (nonatomic, readonly) NSArray<NSString *> *views;	/* two: there is a switch between them */
- (NSArray<UIView *> *)cards:(NSUInteger)view;		/* asked once for each view */
@property (nonatomic, readonly) BOOL fits;		/* all its cards shall be seen at once: one can give way */

/* kappara answered.  `c` is what changed since its answer before, NULL when there was none.
 * keep: comes every second, for what has a memory, like a graph of the last minute.  show:
 * comes only while this screen is the one on the display, and after keep:. */
- (void)keep:(const struct status *)s changed:(const struct status_change *)c;
- (void)show:(const struct status *)s changed:(const struct status_change *)c;
- (void)showNothing;					/* kappara is off */
/* Every second while this screen is on the display, for what does not come from kappara. */
- (void)tick;
/* It is the one on the display now, or no more. */
@property (nonatomic) BOOL onDisplay;
@end

/* In the order of the keys at the bottom. */
enum { PAGE_OVERVIEW, PAGE_PROCESSOR, PAGE_SCHEDULER, PAGE_MEMORY, PAGE_FILES,
       PAGE_STREAMS, PAGE_NETWORK, PAGE_MODEL, PAGES };

@interface OverviewPage : DashboardPage
@property (nonatomic, copy) void (^go)(int page, int view);	/* a tap on a card leads there */
@end

@interface ProcessorPage : DashboardPage
@end

@interface SchedulerPage : DashboardPage
- (void)snapshotPressed;				/* its two keys */
- (void)playPressed;
- (void)otherTab;					/* and its tabs */
@property (nonatomic, readonly) BOOL begins;		/* a snapshot is not there yet, or a replay is in its
							 * first moment */
@end

@interface MemoryPage : DashboardPage
@end

@interface FilesPage : DashboardPage
@end

@interface StreamsPage : DashboardPage
@end

@interface NetworkPage : DashboardPage
@end

@interface ModelPage : DashboardPage
- (instancetype)initWithMachine:(Machine *)machine model:(ModelDownload *)model;	/* nil: it is here */
- (void)roomPressed;					/* the key of the memory test */
@end

/* ---- what two of them show -------------------------------------------- */

/* How full a disk is: its directory, "15.7 MB of 64 MB", and a bar under both. */
@interface DiskLine : NSObject
- (instancetype)initWithName:(UILabel *)where;		/* the directory comes into this label */
@property (nonatomic, readonly) UIView *view;
- (void)show:(const struct status_disk *)d more:(NSString *)more;	/* `more` stands behind the numbers */
@end

NSString *disks_there(const struct status *s);		/* 2 disks */
/* What is on it is gone after a restart.  kappara does not say that yet, but the name of such a disk begins
 * with "ram". */
BOOL disk_in_memory(const struct status_disk *d);

/* Drivers with their numbers, three in a row. */
void fill_numbers(UIStackView *rows, const struct status_driver *d, int n);
