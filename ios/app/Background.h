/*
 * ios/app/Background.h -- kappara goes on while another app is on the screen, if the person wants it
 *
 * iOS stops an app that is not on the screen, and kappara with it: a connection from another
 * computer breaks, a long program stands still.  iOS lets an app go on that follows the phone's
 * location.  So, only when the person switched it on, the app asks iOS for the location, at the
 * coarsest that there is, and does not look at what comes: it is not read, not kept, and it
 * leaves the phone in no way.  iOS shows its location mark meanwhile, and the battery empties
 * faster.  iSH and other terminals in the App Store do the same.
 *
 * There is one.  The choice is kept between starts of the app; at first it is off, and nothing
 * here asks iOS for anything until it is on.
 *
 * The build for the App Store has no such switch: `shared` is nil there (docs/APPSTORE.md).
 */
#import <Foundation/Foundation.h>

@interface BackgroundSwitch : NSObject
@property (class, nonatomic, readonly) BackgroundSwitch *shared;
@property (nonatomic, readonly) BOOL chosen;		/* the person switched it on */
@property (nonatomic, readonly) BOOL refused;		/* and iOS does not allow the location */
- (void)choose:(BOOL)on;
- (void)beginIfChosen;					/* when the app starts */
@end
