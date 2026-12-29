#!/usr/bin/env python3
"""tools/store-build.py -- what makes a build of the app the one for the App Store

    tools/store-build.py PLIST

Apple allows an app to ask for the location only for something that the app does with it.  The
switch "In the background" does nothing with it, so the store's build has no such switch
(docs/APPSTORE.md).  This writes ios/Info.plist without the two entries for it to the file PLIST,
and prints the settings that xcodebuild needs.  tools/send-app.sh and tools/test-app.sh use both.
"""
import os
import plistlib
import sys

with open('ios/Info.plist', 'rb') as f:
    info = plistlib.load(f)
if info.pop('UIBackgroundModes') != ['location']:
    sys.exit('store-build: the app does more in the background now: say here what of it goes to the store')
del info['NSLocationWhenInUseUsageDescription']
with open(sys.argv[1], 'wb') as f:
    plistlib.dump(info, f)
print('INFOPLIST_FILE=' + os.path.abspath(sys.argv[1]), 'GCC_PREPROCESSOR_DEFINITIONS=KAPPARA_STORE=1')
