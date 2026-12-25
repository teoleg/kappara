/*
 * ios/app/ModelDownload.m -- fetch the big model, once
 */
#import "ModelDownload.h"

#import <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <unistd.h>

static NSString *const address =
	@"https://github.com/teoleg/kappara/releases/download/phone/smollm2.model";
/* The same as models/smollm2/sha256: tools/test-app.sh compares them. */
static const int64_t model_size = 926961664;
static const char model_sha256[] =
	"453f1099f7a2aa186b485938c334f6c2ea4f136fc32978b47500c2db03af059b";

static BOOL is_the_model(const char *path)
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
	return n == 0 && !strcmp(hex, model_sha256);
}

@interface ModelDownload () <NSURLSessionDownloadDelegate>
@end

@implementation ModelDownload {
	NSString                 *_file, *_new;
	NSURLSession             *_session;
	NSURLSessionDownloadTask *_task;
	NSData                   *_rest;	/* what iOS needs to go on where it stopped */
	BOOL                      _background;
}

- (instancetype)initWithFile:(NSString *)path
{
	if (!(self = [super init])) return nil;
	_file = path;
	_new  = [path stringByAppendingString:@".new"];
	_size = model_size;
	[self openSession:YES];
	/* It may have been going on without us. */
	[_session getTasksWithCompletionHandler:^(NSArray *data, NSArray *up, NSArray *down) {
		(void)data; (void)up;
		dispatch_async(dispatch_get_main_queue(), ^{
			if (self->_task || !down.count) return;
			self->_task = down.firstObject;
			[self become:ModelComing];
		});
	}];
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

- (void)become:(ModelState)state
{
	_state = state;
	if (self.changed) self.changed();
}

- (void)fail:(NSString *)problem
{
	_problem = problem;
	[self become:ModelFailed];
}

- (void)start
{
	if (_state == ModelComing || _state == ModelChecking || _state == ModelHere) return;
	_task = _rest ? [_session downloadTaskWithResumeData:_rest]
	              : [_session downloadTaskWithURL:[NSURL URLWithString:address]];
	_rest = nil;
	[_task resume];
	[self become:ModelComing];
}

- (void)stop
{
	NSURLSessionDownloadTask *task = _task;
	_task = nil;
	[self become:ModelMissing];
	[task cancelByProducingResumeData:^(NSData *rest) {
		dispatch_async(dispatch_get_main_queue(), ^{ self->_rest = rest; });
	}];
}

- (void)URLSession:(NSURLSession *)session downloadTask:(NSURLSessionDownloadTask *)task
      didWriteData:(int64_t)bytes totalBytesWritten:(int64_t)have
      totalBytesExpectedToWrite:(int64_t)all
{
	(void)session; (void)bytes; (void)all;
	if (task != _task) return;
	_have = have;
	if (self.changed) self.changed();
}

/* The file is gone when this returns, so it is moved at once and checked afterwards. */
- (void)URLSession:(NSURLSession *)session downloadTask:(NSURLSessionDownloadTask *)task
      didFinishDownloadingToURL:(NSURL *)where
{
	(void)session;
	NSHTTPURLResponse *answer = (NSHTTPURLResponse *)task.response;
	_task = nil;
	if ([answer isKindOfClass:NSHTTPURLResponse.class]
	 && answer.statusCode != 200 && answer.statusCode != 206) {
		[self fail:[NSString stringWithFormat:@"the server says %ld", (long)answer.statusCode]];
		return;
	}
	NSError *wrong = nil;
	NSFileManager *files = NSFileManager.defaultManager;
	[files removeItemAtPath:_new error:NULL];
	if (![files moveItemAtPath:where.path toPath:_new error:&wrong]) {
		[self fail:wrong.localizedDescription];
		return;
	}
	[self become:ModelChecking];
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		BOOL good = is_the_model(self->_new.fileSystemRepresentation);
		dispatch_async(dispatch_get_main_queue(), ^{ [self keep:good]; });
	});
}

- (void)keep:(BOOL)good
{
	if (!good || rename(_new.fileSystemRepresentation, _file.fileSystemRepresentation) < 0) {
		[NSFileManager.defaultManager removeItemAtPath:_new error:NULL];
		[self fail:@"the file is damaged"];
		return;
	}
	/* It can be fetched again: it need not fill the backup. */
	[[NSURL fileURLWithPath:_file] setResourceValue:@YES
	                                         forKey:NSURLIsExcludedFromBackupKey error:NULL];
	[self become:ModelHere];
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task
      didCompleteWithError:(NSError *)error
{
	(void)session;
	if (!error || task != _task) return;	/* done, or stopped by us */
	_task = nil;
	_rest = error.userInfo[NSURLSessionDownloadTaskResumeData];
	fprintf(stderr, "\nmodel: %s %ld, %s\n", error.domain.UTF8String, (long)error.code,
	        _background ? "in the background" : "with the app open");
	[self fail:error.localizedDescription];
	if (_background && !_have) {
		[self openSession:NO];
		[self start];
	}
}

@end
