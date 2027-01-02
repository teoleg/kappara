/*
 * ios/app/ModelPage.m -- the screen Model of the dashboard: the language model and its answers; this
 * iPhone, which computes it
 *
 * The model is computed outside kappara (ADR-0007), so most of this the app knows without asking.
 */
#import "Pages.h"
#import "Dashboard.h"
#import "Background.h"
#import "Charts.h"
#import "MemoryTest.h"
#import "Parts.h"

#include <mach/mach.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>

/* What a sentence calls it. */
static NSString *phone(void) { return on_ipad() ? @"iPad" : @"phone"; }

@implementation ModelPage {
	ModelDownload *_model;			/* nil: it is here */
	UILabel     *_modelState, *_reads, *_writes, *_modelText;
	UIView      *_speeds;
	UIStackView *_totals;
	UIButton    *_fetch;

	UIView      *_lastCard;
	UILabel     *_lastText;
	NSArray<UIView *>    *_pieces;		/* the last answers, the newest first */
	NSArray<UILabel *>   *_pieceNames, *_pieceTimes, *_pieceTexts;
	NSArray<PartsView *> *_pieceBars;

	UILabel     *_questions, *_byModel, *_byLearned, *_answerText;
	UIStackView *_answerRows;
	long         _counted;		/* questions, when that was last written for a test */

	UIStackView *_chip, *_phone;
	UILabel     *_chipText;
	NSString    *_chipLoops;		/* what that text says the model is computed with */
	NSString    *_free;			/* room on this iPhone, asked for now and then */
	int          _ticks;
	UISwitch    *_background;
	UILabel     *_backgroundText;
	UILabel     *_roomText;
	UIStackView *_roomRows;
	UIButton    *_roomTest;
}

- (instancetype)initWithMachine:(Machine *)machine model:(ModelDownload *)model
{
	self = [super initWithMachine:machine];
	if (!self) return nil;
	_model   = model;
	_counted = -1;
	self.sub = @"Gemma 4 E2B, by Google";
	MemoryTest.shared.ended = ^{ keep_awake(machine); };	/* the phone may sleep again */
	return self;
}

- (instancetype)initWithMachine:(Machine *)machine
{
	return [self initWithMachine:machine model:nil];
}

- (NSString *)name    { return @"Model"; }
- (NSString *)symbol  { return @"sparkles"; }
- (NSString *)heading { return @"Language model"; }
- (NSArray<NSString *> *)views { return @[@"Model", [@"This " stringByAppendingString:UIDevice.currentDevice.model]]; }

- (NSArray<UIView *> *)cards:(NSUInteger)view
{
	return view ? self.phoneCards : self.modelCards;
}

/* ---- the model ------------------------------------------------------ */

- (NSArray<UIView *> *)modelCards
{
	_modelState = label(15, UIFontWeightRegular, quiet_colour());
	_reads      = label(26, UIFontWeightSemibold, text_colour());
	_writes     = label(26, UIFontWeightSemibold, text_colour());
	_speeds     = hideable(tiles(@[tile(@"Reads, tokens a second", _reads),
	                               tile(@"Writes, tokens a second", _writes)]));
	_modelText  = note(@"");
	_totals     = down(8, @[]);
	_fetch      = button(@"", self, @selector(fetchPressed));
	UIView *model = card(@[line(title(@"Language model"), _modelState), _speeds, _modelText, _totals, _fetch]);

	/* What each of the last answers cost: a bar as long as the model computed, in two parts. */
	UILabel *reading = label(13, UIFontWeightRegular, quiet_colour());
	UILabel *writing = label(13, UIFontWeightRegular, quiet_colour());
	reading.attributedText = legend(accent_colour(), NO, @"Reading", nil);
	writing.attributedText = legend(second_colour(), NO, @"Writing", nil);
	NSMutableArray<UIView *> *pieces = [NSMutableArray array];
	NSMutableArray<UILabel *> *names = [NSMutableArray array], *times = [NSMutableArray array];
	NSMutableArray<UILabel *> *texts = [NSMutableArray array];
	NSMutableArray<PartsView *> *bars = [NSMutableArray array];
	for (int i = 0; i < MODEL_LAST; i++) {
		UILabel *n = label(15, UIFontWeightRegular, text_colour());
		UILabel *t = label(15, UIFontWeightRegular, quiet_colour());
		UILabel *about = label(13, UIFontWeightRegular, quiet_colour());
		PartsView *bar = [[PartsView alloc] initWithFrame:CGRectZero];
		bar.bare = YES;
		[bar.heightAnchor constraintEqualToConstant:8 * screen_scale()].active = YES;
		[names addObject:n];
		[times addObject:t];
		[texts addObject:about];
		[bars addObject:bar];
		[pieces addObject:hideable(down(6, @[line(n, t), bar, about]))];
	}
	_pieces     = pieces;
	_pieceNames = names;
	_pieceTimes = times;
	_pieceTexts = texts;
	_pieceBars  = bars;
	_lastText   = note(@"No answer yet since kappara started.  Ask tellme something.");
	_lastCard   = card(@[title(@"The last answers"),
	                     stack(UILayoutConstraintAxisHorizontal, 14, @[reading, writing, [UIView new]]),
	                     down(14, pieces), _lastText]);

	/* What became of the questions to tellme.  kappara counts that (/proc/tellme).  Every
	 * question goes with kappara's texts (ADR-0029), so the second tile stays at 0. */
	_questions  = label(15, UIFontWeightRegular, quiet_colour());
	_byModel    = label(26, UIFontWeightSemibold, text_colour());
	_byLearned  = label(26, UIFontWeightSemibold, text_colour());
	_answerRows = down(8, @[]);
	_answerText = note(@"");
	UIView *answers = card(@[line(title(@"Answers of tellme"), _questions),
	                         tiles(@[tile(@"With kappara's texts", _byModel),
	                                 tile(@"From what it learned", _byLearned)]),
	                         _answerRows, _answerText]);
	[self showNothing];
	[self showModel];
	[self showLast];
	return @[model, _lastCard, answers];
}

static void show_speed(UILabel *l, double speed)
{
	l.text = speed > 0 ? [NSString stringWithFormat:speed < 10 ? @"%.1f" : @"%.0f", speed] : @"–";
}

static NSString *lasted(double seconds)
{
	const long s = (long)seconds;
	if (s < 60) return [NSString stringWithFormat:@"%.0f s", seconds];
	if (s < 3600) return [NSString stringWithFormat:@"%ld min %ld s", s / 60, s % 60];
	return [NSString stringWithFormat:@"%ld h %ld min", s / 3600, s / 60 % 60];
}

- (void)showModel
{
	Machine *machine = self.machine;
	const struct model_now now = machine.model;
	const struct model_work work = machine.modelWork;
	const BOOL here = machine.hasModel;
	show_speed(_reads, now.reads);
	show_speed(_writes, now.writes);
	_speeds.hidden = _totals.hidden = !here;
	_fetch.hidden  = here || !_model;
	_modelState.text = !here ? @"Not there" : !machine.isOn ? @"Off" : now.does == ModelReads ? @"Reads"
	                 : now.does == ModelWrites ? @"Writes" : @"Ready";
	if (here) {
		_modelText.text = now.reads > 0 ? @"A token is a short word or a part of one."
		                                : @"Ask tellme something to see its speed.";
		fill(_totals, @[
			@[@"Read, since kappara started", [NSString stringWithFormat:@"%.0f tokens", work.read]],
			@[@"Written", [NSString stringWithFormat:@"%.0f tokens", work.wrote]],
			@[@"Time it computed", lasted(work.seconds)],
		]);
		return;
	}
	fill(_totals, @[]);		/* hidden now: no row in it may ask for room */
	const long have = (long)(_model.have / 1000000), all = (long)(_model.size / 1000000);
	_modelText.text = @"Without it tellme cannot answer.  The manual is there all the same: man.";
	switch (_model.state) {
	case ModelMissing:
		name_button(_fetch, @"Get it: 3 GB, over Wi-Fi");
		break;
	case ModelComing:
		name_button(_fetch, [NSString stringWithFormat:@"%ld of %ld MB.  Tap to stop", have, all]);
		break;
	case ModelChecking:
		name_button(_fetch, @"Checking...");
		break;
	case ModelHere:
		_modelText.text = @"It is here.  kappara sees it after a restart.";
		name_button(_fetch, @"Restart now");
		break;
	case ModelFailed:
		_modelText.text = _model.problem;
		name_button(_fetch, @"Try again");
		break;
	}
}

- (void)fetchPressed
{
	if (_model.state == ModelHere) [self.machine restart];
	else if (_model.state == ModelComing) [_model stop];
	else if (_model.state != ModelChecking) [_model start];
	[self showModel];
}

/* The whole width of a bar is ten seconds, or as long as the longest of these answers took. */
- (void)showLast
{
	const struct model_work work = self.machine.modelWork;
	double most = 10;
	for (int i = 0; i < MODEL_LAST && i < work.pieces; i++)
		most = MAX(most, work.last[i].read_s + work.last[i].write_s);
	for (int i = 0; i < MODEL_LAST; i++) {
		_pieces[i].hidden = i >= work.pieces;
		if (_pieces[i].hidden) continue;
		const double read_s = work.last[i].read_s, write_s = work.last[i].write_s;
		_pieceNames[i].text = [NSString stringWithFormat:@"Answer %d", work.pieces - i];
		_pieceTimes[i].text = [NSString stringWithFormat:@"%.1f s", read_s + write_s];
		_pieceTexts[i].text = [NSString stringWithFormat:@"%d tokens read in %.1f s, %d written in %.1f s",
		                       work.last[i].read, read_s, work.last[i].wrote, write_s];
		[_pieceBars[i] show:@[@(read_s / most), @(write_s / most)]
		            colours:@[accent_colour(), second_colour()]];
	}
	_lastText.hidden = work.pieces > 0;
	_lastCard.hidden = !self.machine.hasModel;
}

static NSString *percent(long n, long of)
{
	return of > 0 ? [NSString stringWithFormat:@"%.0f%%", 100.0 * n / of] : @"–";
}

/* tools/test-app.sh waits for this line, whichever screen is on the display. */
- (void)keep:(const struct status *)s changed:(const struct status_change *)c
{
	const struct status_answers *a = &s->answers;
	if (a->questions == _counted) return;
	_counted = a->questions;
	fprintf(stderr, "\nanswers: %ld questions, %ld with texts, %ld learned, %ld without a model\n",
	        a->questions, a->model, a->learned, a->without);
}

/* What became of the questions to tellme.  kappara counts them since it started, as its network
 * card counts bytes; nothing is stored here. */
- (void)show:(const struct status *)s changed:(const struct status_change *)c
{
	const struct status_answers a = s->answers;
	_questions.text = a.questions == 1 ? @"1 question"
	                : [NSString stringWithFormat:@"%ld questions", a.questions];
	_byModel.text   = percent(a.model, a.questions);
	_byLearned.text = percent(a.learned, a.questions);
	NSMutableArray<NSArray<NSString *> *> *rows = [NSMutableArray array];
	void (^row)(NSString *, long) = ^(NSString *what, long n) {
		if (n) [rows addObject:@[what, [NSString stringWithFormat:@"%ld", n]]];
	};
	row(@"Model, with kappara's texts", a.model);
	row(@"Model, from what it learned", a.learned);
	row(@"Without a model", a.without);
	row(@"tellme -m, the model alone", a.alone);
	fill(_answerRows, rows);
	_answerRows.hidden = !rows.count;
	_answerText.text = !a.questions && !a.alone
		? @"No question since kappara started.  Ask tellme something."
		: @"Since kappara started.  For every question the nearest pieces of kappara's "
		   "documents and source code are put in front of it, and the model answers.";
}

- (void)showNothing
{
	_questions.text = _byModel.text = _byLearned.text = @"–";
	_answerText.text = @"kappara counts these while it is on.";
	fill(_answerRows, @[]);
	_answerRows.hidden = YES;
}

/* ---- this iPhone ---------------------------------------------------- */

- (NSArray<UIView *> *)phoneCards
{
	/* The chip of this iPhone, and what of it is used.  kappara's programs run in the
	 * emulator and see its processor; only the model is computed by the chip itself. */
	_chip     = down(8, @[]);
	_chipText = note(@"");
	UIView *chipCard = card(@[title([NSString stringWithFormat:@"This %@'s chip", UIDevice.currentDevice.model]), _chip, _chipText]);

	_phone = down(8, @[]);
	UIDevice.currentDevice.batteryMonitoringEnabled = YES;
	UIView *phoneCard = card(@[title([NSString stringWithFormat:@"This %@ now", UIDevice.currentDevice.model]), _phone,
	                           note([NSString stringWithFormat:@"A hot %@, and Low Power Mode, make the model slower.", phone()])]);

	_background = [UISwitch new];
	_background.onTintColor = accent_colour();
	_background.accessibilityLabel = @"In the background";
	[_background addTarget:self action:@selector(backgroundChanged) forControlEvents:UIControlEventValueChanged];
	[_background setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
	UIStackView *top = across(@[title(@"In the background"), _background]);
	top.alignment = UIStackViewAlignmentCenter;
	_backgroundText = note(@"");
	UIView *backgroundCard = card(@[top, _backgroundText]);

	/* How big a model fits into this phone's memory.  It answered that before Gemma 4 was
	 * chosen (ADR-0014), and can answer it again before a bigger one. */
	_roomText = note(@"");
	_roomRows = down(8, @[]);
	_roomTest = button(@"", self, @selector(roomPressed));
	UIView *roomCard = card(@[title(@"Memory test"), _roomText, _roomRows, _roomTest]);
	[self showChip];
	[self showPhone];
	[self showBackground];
	[self showRoom];
	/* The build for the App Store has no such switch. */
	return BackgroundSwitch.shared ? @[chipCard, phoneCard, backgroundCard, roomCard]
	                               : @[chipCard, phoneCard, roomCard];
}

/* What iOS says about the chip; -1: it has no such name, as for a feature that no iPhone has. */
static long chip_says(const char *name)
{
	int64_t v = 0;
	size_t n = sizeof v;
	return sysctlbyname(name, &v, &n, NULL, 0) ? -1 : (long)v;
}

static NSString *has(const char *name) { return chip_says(name) > 0 ? @"yes" : @"no"; }

- (void)showChip
{
	Machine *machine = self.machine;
	NSString *loops = machine.modelLoops ?: @"no model here";
	if ([loops isEqualToString:_chipLoops]) return;		/* the rest never changes */
	_chipLoops = loops;
	const long fast = chip_says("hw.perflevel0.physicalcpu"), slow = chip_says("hw.perflevel1.physicalcpu");
	struct utsname u;
	uname(&u);
	fill(_chip, @[
		@[@"Device", @(u.machine)],
		@[@"Cores", fast > 0 && slow > 0
			? [NSString stringWithFormat:@"%ld: %ld fast, %ld slow", fast + slow, fast, slow]
			: [NSString stringWithFormat:@"%lu", (unsigned long)NSProcessInfo.processInfo.processorCount]],
		@[@"NEON (vectors of 128 bits)", chip_says("hw.optional.AdvSIMD") > 0 ? @"yes" : has("hw.optional.neon")],
		@[@"Dot product of bytes (SDOT)", has("hw.optional.arm.FEAT_DotProd")],
		@[@"Matrix of bytes (I8MM)", has("hw.optional.arm.FEAT_I8MM")],
		@[@"SVE (longer vectors)", has("hw.optional.arm.FEAT_SVE")],
		@[@"SME (matrices)", has("hw.optional.arm.FEAT_SME")],
	]);
	_chipText.text = [NSString stringWithFormat:@"%@  All other programs of kappara run in the "
		"emulator, which shows them a processor of its own: %@.",
		machine.modelLoops
			? [NSString stringWithFormat:@"In use: this chip itself computes the language model, "
			   "with %@.", machine.modelLoops]
			: @"There is no language model here yet.  This chip itself would compute it.",
		machine.processor];
}

static NSString *battery(void)
{
	UIDevice *phone = UIDevice.currentDevice;
	const double level = phone.batteryLevel;
	if (level < 0) return @"not known";		/* a simulator has none */
	NSString *full = [NSString stringWithFormat:@"%.0f%%", 100 * level];
	switch (phone.batteryState) {
	case UIDeviceBatteryStateCharging: return [full stringByAppendingString:@", charging"];
	case UIDeviceBatteryStateFull:     return [full stringByAppendingString:@", on power"];
	default:                           return full;
	}
}

static NSString *heat(void)
{
	switch (NSProcessInfo.processInfo.thermalState) {
	case NSProcessInfoThermalStateNominal:  return @"normal";
	case NSProcessInfoThermalStateFair:     return @"warm";
	case NSProcessInfoThermalStateSerious:  return @"hot";
	case NSProcessInfoThermalStateCritical: return @"too hot";
	default:                                return @"not known";
	}
}

/* The memory that iOS counts against this app.  The model's file is not in it: iOS holds its
 * pages as a file that it can read again, and takes them away when it needs the room. */
static NSString *app_memory(void)
{
	task_vm_info_data_t info;
	mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
	if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &n) != KERN_SUCCESS) return @"not known";
	return size((long)(info.phys_footprint / 1024));
}

static NSString *free_space(void)
{
	NSURL *home = [NSURL fileURLWithPath:NSHomeDirectory()];
	NSNumber *room = [home resourceValuesForKeys:@[NSURLVolumeAvailableCapacityForImportantUsageKey]
	                                       error:nil][NSURLVolumeAvailableCapacityForImportantUsageKey];
	return room ? size((long)(room.longLongValue / 1024)) : @"not known";
}

- (void)showPhone
{
	if (!_free || _ticks % 10 == 0) _free = free_space();	/* iOS takes its time for this one */
	NSMutableArray<NSArray<NSString *> *> *rows = [NSMutableArray arrayWithArray:@[
		@[@"Battery", battery()],
		@[@"Heat", heat()],
		@[@"Low Power Mode", NSProcessInfo.processInfo.lowPowerModeEnabled ? @"on" : @"off"],
	]];
	if (self.machine.hasModel)
		[rows addObject:@[@"Memory that this app uses", app_memory(), @"without the model, which iOS holds as a file"]];
	else
		[rows addObject:@[@"Memory that this app uses", app_memory()]];
	[rows addObject:@[@"Free space for files", _free]];
	fill(_phone, rows);
}

- (void)showBackground
{
	BackgroundSwitch *background = BackgroundSwitch.shared;
	_background.on = background.chosen;
	_backgroundText.text = !background.chosen
		? [NSString stringWithFormat:
		  @"Off.  iOS stops an app that is not on the screen, and kappara with it.  When this is on, "
		   "kappara asks iOS for this %@'s location, only so that iOS lets it go on.  It does not "
		   "look at the place and keeps nothing.  iOS shows its location mark meanwhile, and the "
		   "battery empties faster.", UIDevice.currentDevice.model]
		: background.refused
		? @"iOS does not let kappara use the location, so kappara still stops when it leaves the "
		   "screen.  Allow it in Settings, under Privacy & Security, Location Services, kappara."
		: @"On.  kappara goes on while another app is on the screen.  It does not look at the place "
		   "that iOS gives it and keeps nothing.";
}

- (void)backgroundChanged
{
	[BackgroundSwitch.shared choose:_background.on];
	[self showBackground];
}

- (void)showRoom
{
	MemoryTest *test = MemoryTest.shared;
	_roomText.text = test.works
		? @"Please keep the app open until it is done."
		: test.result ?: [NSString stringWithFormat:
		  @"How big a model fits into this %@'s memory?  A model is quick only if all "
		  "of it fits.  This tries it with files of 0.9 to 1.5 GB, which it deletes, and counts how "
		  "often a second the %@ can read them.  A model is read once for each token.", phone(), phone()];
	_roomText.textColor = test.result && !test.works ? text_colour() : quiet_colour();
	fill(_roomRows, test.rows);
	_roomRows.hidden = !test.rows.count;
	name_button(_roomTest, test.works ? [NSString stringWithFormat:@"Testing, %d%%", test.percent]
	                     : test.result ? @"Test again" : @"Test it: about a minute");
	keep_awake(self.machine);
}

- (void)roomPressed
{
	[MemoryTest.shared start];
	[self showRoom];
}

- (void)tick
{
	_ticks++;
	[self showModel];
	[self showLast];
	[self showChip];
	[self showPhone];
	[self showBackground];
	[self showRoom];
}

@end
