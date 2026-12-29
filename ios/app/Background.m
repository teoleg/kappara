/*
 * ios/app/Background.m -- kappara goes on while another app is on the screen, if the person wants it
 */
#import "Background.h"

#ifdef KAPPARA_STORE	/* the build for the App Store: no switch, and nothing in it that asks for a location */

@implementation BackgroundSwitch
+ (BackgroundSwitch *)shared { return nil; }
- (BOOL)chosen               { return NO; }
- (BOOL)refused              { return NO; }
- (void)choose:(BOOL)on      { }
- (void)beginIfChosen        { }
@end

#else

#import <CoreLocation/CoreLocation.h>

static NSString *const CHOICE = @"background";		/* in the app's settings: YES or nothing */

@interface BackgroundSwitch () <CLLocationManagerDelegate>
@end

@implementation BackgroundSwitch {
	CLLocationManager *_asks;		/* nil while the choice is off */
}

+ (BackgroundSwitch *)shared
{
	static BackgroundSwitch *it;			/* only the main thread asks */
	if (!it) it = [BackgroundSwitch new];
	return it;
}

- (BOOL)chosen { return [NSUserDefaults.standardUserDefaults boolForKey:CHOICE]; }

- (void)choose:(BOOL)on
{
	[NSUserDefaults.standardUserDefaults setBool:on forKey:CHOICE];
	if (on) {
		[self beginIfChosen];
	} else {
		[_asks stopUpdatingLocation];
		_asks.delegate = nil;
		_asks = nil;
		_refused = NO;
	}
}

/* iOS answers at once with what the person allowed, in locationManagerDidChangeAuthorization. */
- (void)beginIfChosen
{
	if (!self.chosen || _asks) return;
	_asks = [CLLocationManager new];
	_asks.desiredAccuracy = kCLLocationAccuracyThreeKilometers;	/* the cheapest for the battery */
	_asks.pausesLocationUpdatesAutomatically = NO;			/* or iOS stops it, and the app */
	_asks.delegate = self;
}

- (void)locationManagerDidChangeAuthorization:(CLLocationManager *)manager
{
	if (manager != _asks) return;
	switch (manager.authorizationStatus) {
	case kCLAuthorizationStatusNotDetermined:	/* iOS asks the person, and tells us here */
		[manager requestWhenInUseAuthorization];
		return;
	case kCLAuthorizationStatusAuthorizedWhenInUse:
	case kCLAuthorizationStatusAuthorizedAlways:
		_refused = NO;
		/* These two say that it goes on when the app leaves the screen, and that iOS
		 * shows it.  The first needs the word "location" in UIBackgroundModes
		 * (Info.plist); without it iOS ends the app right here. */
		manager.allowsBackgroundLocationUpdates = YES;
		manager.showsBackgroundLocationIndicator = YES;
		[manager startUpdatingLocation];
		break;
	default:					/* the person said no, or may not decide */
		_refused = YES;
		[manager stopUpdatingLocation];
		break;
	}
}

/* Where the phone is: nobody here looks at it. */
- (void)locationManager:(CLLocationManager *)manager didUpdateLocations:(NSArray<CLLocation *> *)locations
{
}

/* "Not known yet" passes by itself; a no comes through locationManagerDidChangeAuthorization. */
- (void)locationManager:(CLLocationManager *)manager didFailWithError:(NSError *)error
{
}

@end

#endif
