#!/bin/bash
# tools/send-app.sh -- build the iPhone app and send it to Apple, on a Mac (docs/APP.md)
#
#     tools/send-app.sh BUILD-NUMBER           a test version, for TestFlight only
#     tools/send-app.sh BUILD-NUMBER store     the version in ios/store, which can go to the
#                                              App Store (docs/APPSTORE.md)
#
# Needs in the environment: ASC_KEY, the text of an App Store Connect key with the role Admin;
# ASC_KEY_ID; ASC_ISSUER_ID; APPLE_TEAM_ID.  Apple keeps the certificate and signs with it, so no
# other secret is needed.
set -eu
number=$1
# ios/store is the newest version for the App Store, such as 2.0.  Before the first one there is
# no such file.  Once Apple has approved a version it takes only higher numbers, for TestFlight
# too.  So a test version is 0.32 before the first, and 2.0.32 from then on.
version=$(cat ios/store 2> /dev/null || echo 0).$(cat ios/release)
internal=true store=
for v in ASC_KEY ASC_KEY_ID ASC_ISSUER_ID APPLE_TEAM_ID; do
	[ -n "${!v:-}" ] || { echo "send-app: the secret $v is missing"; exit 1; }
done
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
(umask 077; printf '%s\n' "$ASC_KEY" > "$dir/key.p8")
if [ "${2:-}" = store ]; then
	version=$(cat ios/store) internal=false
	store=$(tools/store-build.py "$dir/Info.plist")		# two settings, without blanks in them
fi

# Unsigned: to sign here a phone would have to be registered.  The export signs it.
xcodebuild -project ios/kappara.xcodeproj -scheme kappara -configuration Release \
    -destination generic/platform=iOS -archivePath "$dir/kappara.xcarchive" \
    -derivedDataPath build/app CODE_SIGNING_ALLOWED=NO \
    MARKETING_VERSION="$version" CURRENT_PROJECT_VERSION="$number" DEVELOPMENT_TEAM="$APPLE_TEAM_ID" \
    $store archive > "$dir/log" 2>&1 || { grep -E '(error|warning): ' "$dir/log"; tail -5 "$dir/log"; exit 1; }

cat > "$dir/options.plist" <<END
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
	<key>method</key><string>app-store-connect</string>
	<key>destination</key><string>upload</string>
	<key>signingStyle</key><string>automatic</string>
	<key>teamID</key><string>$APPLE_TEAM_ID</string>
	<key>testFlightInternalTestingOnly</key><$internal/>
	<key>manageAppVersionAndBuildNumber</key><false/>
</dict></plist>
END
xcodebuild -exportArchive -archivePath "$dir/kappara.xcarchive" -exportPath "$dir/out" \
    -exportOptionsPlist "$dir/options.plist" -allowProvisioningUpdates \
    -authenticationKeyPath "$dir/key.p8" -authenticationKeyID "$ASC_KEY_ID" \
    -authenticationKeyIssuerID "$ASC_ISSUER_ID" 2>&1 | grep -vE '^ {4}|^$' | tail -40
[ "${PIPESTATUS[0]}" = 0 ] || { echo "send-app: Apple did not take it"; exit 1; }
echo "send-app: version $version, build $number, is on its way to Apple${store:+, for the App Store}"
