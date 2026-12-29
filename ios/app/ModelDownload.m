/*
 * ios/app/ModelDownload.m -- fetch the big model, once
 */
#import "ModelDownload.h"

#import <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <unistd.h>

static NSString *const address = @"https://github.com/teoleg/kappara/releases/download/phone/";
/* The model comes in two files, since GitHub takes 2 GB for one (tools/model-parts.sh): the table,
 * and what has to be in memory.  They come at the same time, and the machine wants both
 * (Machine.m).  The sums are those of models/gemma4/sha256: tools/test-app.sh compares them. */
enum { PARTS = 2 };
static const struct part {
	const char *name, *sha256;
	int64_t     size;
} parts[PARTS] = {
	{ "gemma4.model.2", "bbc4d1a1e6c16653d95c1905bc85c9661b49dea3c80660395f2b58b062df7189", 1779433472 },
	{ "gemma4.model",   "a49ea942a80d6a5d75e5f10fbc04462d94a94978f578649e0c162a734020c66b", 1183944704 },
};

static BOOL has_sum(const char *path, const char *sha256)
{
	enum { PIECE = 1 << 20 };
	uint8_t *b = malloc(PIECE), sum[CC_SHA256_DIGEST_LENGTH];
	char hex[2 * CC_SHA256_DIGEST_LENGTH + 1];
	int fd = open(path, O_RDONLY);
	ssize_t n = -1;
	CC_SHA256_CTX c;
	CC_SHA256_Init(&c);
	while (b && fd >= 0 && (n = read(fd, b, PIECE)) > 0) CC_SHA256_Update(&c, b, (CC_LONG)n);
	CC_SHA256_Final(sum, &c);
	if (fd >= 0) close(fd);
	free(b);
	for (int i = 0; i < CC_SHA256_DIGEST_LENGTH; i++) snprintf(hex + 2 * i, 3, "%02x", sum[i]);
	return n == 0 && !strcmp(hex, sha256);
}

/* Which part a download is, or -1: one that an older version of the app started. */
static int part_of(NSURLSessionTask *task)
{
	const char *name = task.originalRequest.URL.lastPathComponent.UTF8String;
	for (int i = 0; name && i < PARTS; i++)
		if (!strcmp(name, parts[i].name)) return i;
	return -1;
}

@interface ModelDownload () <NSURLSessionDownloadDelegate>
@end

@implementation ModelDownload {
	NSString                 *_folder;
	NSURLSession             *_session;
	NSURLSessionDownloadTask *_task[PARTS];	/* nil: this part is not on its way */
	NSData                   *_rest[PARTS];	/* what iOS needs to go on where it stopped */
	int64_t                   _got[PARTS];
	BOOL                      _here[PARTS], _checked[PARTS];
	BOOL                      _background;
}

- (NSString *)file:(int)i
{
	return [_folder stringByAppendingPathComponent:@(parts[i].name)];
}

- (instancetype)initWithFile:(NSString *)path
{
	if (!(self = [super init])) return nil;
	_folder = path.stringByDeletingLastPathComponent;
	NSFileManager *files = NSFileManager.defaultManager;
	/* The model of the versions before 0.15: nothing reads it any more. */
	[files removeItemAtPath:[_folder stringByAppendingPathComponent:@"smollm2.model"] error:NULL];
	for (int i = 0; i < PARTS; i++) {
		_here[i] = [files fileExistsAtPath:[self file:i]];
		_size += parts[i].size;
	}
	[self openSession:YES];
	/* It may have been going on without us. */
	[_session getTasksWithCompletionHandler:^(NSArray *data, NSArray *up, NSArray *down) {
		(void)data; (void)up;
		dispatch_async(dispatch_get_main_queue(), ^{
			for (NSURLSessionDownloadTask *task in down) {
				const int i = part_of(task);
				if (i < 0 || self->_task[i] || self->_here[i]) [task cancel];
				else self->_task[i] = task;
			}
			[self look];
		});
	}];
	[self look];
	return self;
}

/* In the background it goes on without the app.  If iOS refuses that, the app has to stay open. */
- (void)openSession:(BOOL)background
{
	NSURLSessionConfiguration *how = background
		? [NSURLSessionConfiguration
			backgroundSessionConfigurationWithIdentifier:@"org.kappara.app.model"]
		: NSURLSessionConfiguration.defaultSessionConfiguration;
	how.allowsCellularAccess = NO;
	_background = background;
	_session = [NSURLSession sessionWithConfiguration:how delegate:self
	                                    delegateQueue:NSOperationQueue.mainQueue];
}

/* The state follows from the parts. */
- (void)look
{
	int coming = 0, checked = 0, here = 0;
	_have = 0;
	for (int i = 0; i < PARTS; i++) {
		coming  += _task[i] != nil;
		checked += _checked[i];
		here    += _here[i];
		_have   += _here[i] || _checked[i] ? parts[i].size : _got[i];
	}
	_state = here == PARTS ? ModelHere : coming ? ModelComing : checked ? ModelChecking
	       : _problem ? ModelFailed : ModelMissing;
	if (self.changed) self.changed();
}

- (void)fail:(NSString *)problem
{
	_problem = problem;
	[self look];
}

- (void)start
{
	_problem = nil;
	for (int i = 0; i < PARTS; i++) {
		if (_here[i] || _checked[i] || _task[i]) continue;
		NSURL *from = [NSURL URLWithString:[address stringByAppendingString:@(parts[i].name)]];
		_task[i] = _rest[i] ? [_session downloadTaskWithResumeData:_rest[i]]
		                    : [_session downloadTaskWithURL:from];
		if (!_rest[i]) _got[i] = 0;
		_rest[i] = nil;
		[_task[i] resume];
	}
	[self look];
}

- (void)stop
{
	_problem = nil;
	for (int i = 0; i < PARTS; i++) {
		NSURLSessionDownloadTask *task = _task[i];
		if (!task) continue;
		_task[i] = nil;
		[task cancelByProducingResumeData:^(NSData *rest) {
			dispatch_async(dispatch_get_main_queue(), ^{ self->_rest[i] = rest; });
		}];
	}
	[self look];
}

- (void)URLSession:(NSURLSession *)session downloadTask:(NSURLSessionDownloadTask *)task
      didWriteData:(int64_t)bytes totalBytesWritten:(int64_t)have
      totalBytesExpectedToWrite:(int64_t)all
{
	(void)session; (void)bytes; (void)all;
	const int i = part_of(task);
	if (i < 0 || task != _task[i]) return;
	_got[i] = have;
	[self look];
}

/* The file is gone when this returns, so it is moved at once and checked afterwards. */
- (void)URLSession:(NSURLSession *)session downloadTask:(NSURLSessionDownloadTask *)task
      didFinishDownloadingToURL:(NSURL *)where
{
	(void)session;
	const int i = part_of(task);
	if (i < 0 || task != _task[i]) return;
	NSHTTPURLResponse *answer = (NSHTTPURLResponse *)task.response;
	_task[i] = nil;
	if ([answer isKindOfClass:NSHTTPURLResponse.class]
	 && answer.statusCode != 200 && answer.statusCode != 206) {
		[self fail:[NSString stringWithFormat:@"the server says %ld", (long)answer.statusCode]];
		return;
	}
	NSError *wrong = nil;
	NSFileManager *files = NSFileManager.defaultManager;
	NSString *fresh = [[self file:i] stringByAppendingString:@".new"];
	[files removeItemAtPath:fresh error:NULL];
	if (![files moveItemAtPath:where.path toPath:fresh error:&wrong]) {
		[self fail:wrong.localizedDescription];
		return;
	}
	_checked[i] = YES;
	[self look];
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		BOOL good = has_sum(fresh.fileSystemRepresentation, parts[i].sha256);
		dispatch_async(dispatch_get_main_queue(), ^{ [self keep:good part:i from:fresh]; });
	});
}

- (void)keep:(BOOL)good part:(int)i from:(NSString *)fresh
{
	NSString *file = [self file:i];
	_checked[i] = NO;
	if (!good || rename(fresh.fileSystemRepresentation, file.fileSystemRepresentation) < 0) {
		[NSFileManager.defaultManager removeItemAtPath:fresh error:NULL];
		_got[i] = 0;
		[self fail:@"the file is damaged"];
		return;
	}
	/* It can be fetched again: it need not fill the backup. */
	[[NSURL fileURLWithPath:file] setResourceValue:@YES
	                                        forKey:NSURLIsExcludedFromBackupKey error:NULL];
	_here[i] = YES;
	[self look];
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task
      didCompleteWithError:(NSError *)error
{
	(void)session;
	const int i = part_of(task);
	if (!error || i < 0 || task != _task[i]) return;	/* done, or stopped by us */
	_task[i] = nil;
	_rest[i] = error.userInfo[NSURLSessionDownloadTaskResumeData];
	fprintf(stderr, "\nmodel: %s %ld, %s\n", error.domain.UTF8String, (long)error.code,
	        _background ? "in the background" : "with the app open");
	[self fail:error.localizedDescription];
	if (!_background || _have) return;
	/* Nothing came at all: iOS does not let this app fetch in the background. */
	for (int j = 0; j < PARTS; j++) {
		[_task[j] cancel];
		_task[j] = nil;
	}
	[self openSession:NO];
	[self start];
}

@end
