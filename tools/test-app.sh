#!/bin/bash
# tools/test-app.sh -- the iPhone app in the simulated iPhone, on a Mac (docs/APP.md)
#
#     tools/test-app.sh OUT [MODEL [terminal | dashboard | ask] [store]]
#     tools/test-app.sh boot
#
# Builds the app around build/kernel.img, starts it, types commands, and leaves what kappara
# wrote in the folder OUT, and pictures of what is new.  Starts it more than once: files in /home
# have to be there again.
#
# MODEL says where the app's model comes from:
#     app        the app fetches it itself, as on a phone.  That is the test of
#                ios/app/ModelDownload.m, and takes some 10 minutes.  It is so without MODEL.
#     release    curl fetches the two published parts into the app's folder, and their sums are
#                checked: some 10 minutes too.
#     a folder   the two parts are in it already, fetched and checked by tools/model-parts.sh
#                parts (GitHub keeps such a folder from run to run).  They are moved into the
#                app's folder.  A folder without them is the same as release.
#     a file     the whole model, build/gemma4.model, which is cut into the two parts.
#
# `terminal` and `dashboard` are the two halves of the test.  GitHub runs them at the same time, on two
# Macs.  Without one of these words both run, one after the other.
#
# `ask` is a test of its own: the key tellme, one question, and the model's answer, and nothing
# else.  In the simulated iPhone on GitHub's Mac that takes about 10 minutes.  So the test that
# a version has to pass before TestFlight asks nothing, and this one is started by hand.
#
# `store` adds the start of the App Store's own build, on a simulated iPad, to `terminal`.
#
# `boot` starts the simulated iPhone and does nothing else.  That takes 5 to 10 minutes on GitHub's Mac, so
# the job does it while it waits for the kernel.
set -eu

# find_phone KIND: the simulated iPhone, or iPad, for this test
find_phone() {
	phone=$(xcrun simctl list devices available -j | python3 -c '
import json, re, sys
# The newest iOS that has one.  A key ends in the version, "iOS-27-0"; Xcode 27 also has
# keys with a word after ".iOS-", so only the two numbers are taken, and other keys are left out.
every = [(tuple(map(int, m.groups())), k, d) for k, l in json.load(sys.stdin)["devices"].items()
         for m in [re.search(r"\.iOS-(\d+)-(\d+)", k)] if m
         for d in l if d["name"].startswith(sys.argv[1])]
new = max((v, k) for v, k, d in every)
names = [d for v, k, d in every if (v, k) == new]
print(next((d for d in names if d["name"].endswith(" Pro")), names[0])["udid"])' "$1")
}
if [ "$1" = boot ]; then
	find_phone iPhone
	exec xcrun simctl boot "$phone"
fi

out=$1 model=${2:-app} words=" ${*:3} "
has() { [[ "$words" == *" $1 "* ]]; }
# runs HALF: is this half of the test wanted?
runs() { has "$1" || ! { has terminal || has dashboard; }; }
# Pictures are for people: no test looks at one, and GitHub's Mac needs 15 seconds for each, sometimes a
# minute.  So these are all that it takes.  Whoever changes a screen writes the names of its pictures here,
# in the place of the ones that are here now.  With `ask` and `store` it takes every picture.  Only pictures
# are left out: every start of the app runs, and every screen is opened and compared, in each run.
pictures="scheduler replay mini-scheduler"
if has ask || has store; then pictures=all; fi
id=org.kappara.app
mkdir -p "$out"
for sum in $(cut -d' ' -f1 models/gemma4/sha256); do
	grep -q "\"$sum\"" ios/app/ModelDownload.m ||
	    { echo "test-app: the app wants another model than models/gemma4/sha256"; exit 1; }
done

# on KIND: the simulated iPhone, or iPad, is on.  It starts alone, and the builds come after it: its start
# takes all processors of GitHub's Mac, and beside it the two builds took 12 minutes, which take 2 to 4.
on() {
	find_phone "$1"
	xcrun simctl boot "$phone" || true	# it is on already, or on its way, after `boot`
	xcrun simctl bootstatus "$phone" > /dev/null
	# The keyboard explains itself to new users, over the terminal.
	xcrun simctl spawn "$phone" defaults write com.apple.keyboard.preferences \
	    DidShowContinuousPathIntroduction -bool true
	echo "$1 is on: $phone"
}
phone=
trap 'xcrun simctl shutdown "$phone" || true' EXIT
on iPhone

xcodebuild -version
# build SDK ARCH SETTINGS: the simulated iPhone needs no certificate, but some signature for
# downloads in the background
build() {
	xcodebuild -project ios/kappara.xcodeproj -scheme kappara -configuration Release \
	    -sdk "$1" -derivedDataPath build/app ARCHS="$2" "${@:3}" \
	    -IDEBuildingContinueBuildingAfterErrors=YES \
	    build > "$out/build-$1.log" 2>&1 && { echo "built for $1"; return; }
	grep -E '(error|warning): ' "$out/build-$1.log" | sort -u | head -40
	tail -5 "$out/build-$1.log"
	exit 1
}
# asks APP: can this app ask for the location?
asks() { grep -aqE 'CoreLocation|NSLocation|UIBackgroundModes' "$1/kappara" "$1/Info.plist"; }

# For a real iPhone it is built as for the App Store, for the simulated one as for TestFlight, so
# both are compiled (docs/APPSTORE.md).  Only the test version may ask for the location.
products=build/app/Build/Products
if runs terminal && ! has ask; then
	build iphoneos arm64 CODE_SIGNING_ALLOWED=NO $(tools/store-build.py "$out/Info.plist")
	real=$products/Release-iphoneos/kappara.app
	[ -s $real/kappara ] && [ -s $real/Info.plist ] && ! asks $real ||
	    { echo "test-app: the build for the App Store can ask for the location"; exit 1; }
fi
build iphonesimulator "$(uname -m)" CODE_SIGN_IDENTITY=-
app=$products/Release-iphonesimulator/kappara.app
asks "$app" || { echo "test-app: the test version cannot ask for the location"; exit 1; }
echo "the app: $(du -sh "$app" | cut -f1)"
# What the app uses of iOS and why: Apple wants that in every app.  The app works without it.
plutil -lint "$app/PrivacyInfo.xcprivacy" || echo "test-app: NOTE: the app has no PrivacyInfo.xcprivacy"

# install: the simulated iPhone, or iPad, gets the app
install() {
	xcrun simctl install "$phone" "$app"
	# The app's folder, as this Mac sees it: for the model's parts, and for the notes of `tour`.
	files=$(xcrun simctl get_app_container "$phone" $id data)/Documents
	mkdir -p "$files"
}
install
if [ "$model" != app ]; then
	if [ -d "$model" ] && [ -s "$model/gemma4.model" ] && [ -s "$model/gemma4.model.2" ]; then
		mv "$model/gemma4.model" "$model/gemma4.model.2" "$files"/
	elif [ "$model" = release ] || [ -d "$model" ]; then tools/model-parts.sh parts "$files"
	else tools/model-parts.sh split "$model" "$files"; fi
	echo "the model: $(du -sh "$files" | cut -f1) in the app's folder, from $model"
fi

# wants NAME: shall there be a picture of that name?
wants() { [ "$pictures" = all ] || [[ " $pictures " == *" $1 "* ]]; }

# picture NAME [ANYWAY]: what the phone shows now, if somebody wants it, or in any case.  Small, in the log
# too: whoever can read that sees the picture without a download.
picture() {
	wants "$1" || [ "${2:-}" ] || return 0
	sleep 2				# what kappara wrote last has to be on the display
	xcrun simctl io "$phone" screenshot "$out/$1.png" > /dev/null 2>&1
	sips -Z 1400 -s format jpeg -s formatOptions 60 "$out/$1.png" --out "$out/$1.jpg" > /dev/null
	echo "picture $1 $(base64 < "$out/$1.jpg" | tr -d '\n')"
}

# start NAME SECONDS WHAT COMMANDS [ARGUMENTS]: until kappara has written WHAT, then its picture.  SECONDS
# is only there to end a test that hangs.  One of GitHub's Macs needed three times as long as another.
start() {
	local late=
	xcrun simctl launch --console --terminate-running-process "$phone" $id \
	    -log YES -type "$4" "${@:5}" > "$out/$1.txt" 2>&1 &
	for _ in $(seq "$2"); do
		grep -aq "$3" "$out/$1.txt" && break
		sleep 1
	done
	# Not there in time: is the app stuck, and where?  What its queues do, the main thread's first, and a
	# picture in any case.
	grep -aq "$3" "$out/$1.txt" || {
		late=yes
		sample kappara 2 2>/dev/null | grep -A40 'DispatchQueue_' | cut -c1-200 | head -160 || true
	}
	picture "$1" $late
	grep -aq "$3" "$out/$1.txt" ||
	    { echo "test-app: $1: no '$3'"; tail -30 "$out/$1.txt"; exit 1; }
	! grep -a '^app: ' "$out/$1.txt" || { echo "test-app: $1: see above"; exit 1; }
}

# tour NAME SECONDS COMMANDS SCREENS: for COMMANDS that end in @tour.  The dashboard then shows
# each of its screens and writes "screen: 5 Memory, Kernel" when one is ready: its picture is
# NAME-5.  A picture takes 15 seconds on GitHub's Mac, so the app keeps the screen until the
# file pictured-5 is in its folder, and at least for some looks at kappara, which `shows` compares
# (ios/app/main.m, tourWaits).  When the screens changed by the clock, every 7 seconds, the
# pictures showed a later screen than their names said.
tour() {
	rm -f "$files"/pictured-*
	xcrun simctl launch --console --terminate-running-process "$phone" $id \
	    -log YES -texts YES -type "$3" > "$out/$1.txt" 2>&1 &
	local seen=0 n
	for _ in $(seq "$2"); do
		n=$(grep -ac '^screen: ' "$out/$1.txt" || true)
		if [ "$n" -gt "$seen" ]; then
			seen=$n
			picture "$1-$((n - 1))"
			touch "$files/pictured-$((n - 1))"
		fi
		grep -aq '^toured' "$out/$1.txt" && break
		sleep 1
	done
	rm -f "$files"/pictured-*
	grep -a '^screen: ' "$out/$1.txt" | tr -d '\r' | tr '\n' ';'
	echo
	[ "$(grep -ac '^screen: ' "$out/$1.txt")" = "$4" ] && grep -aq '^toured' "$out/$1.txt" ||
	    { echo "test-app: $1: the tour of the dashboard did not end"; picture "$1" anyway; tail -30 "$out/$1.txt"; exit 1; }
	! grep -a '^app: ' "$out/$1.txt" || { echo "test-app: $1: see above"; exit 1; }
}

# shows NAME [SCREEN...], after a start with -texts YES: do the screens show what kappara said?  With that
# the app writes what kappara answered, and every text on the screen, into the file texts in its folder.
# If they do not, all of it goes into this log, and the test fails at its end: what comes after this is
# tried first, so that one run says everything.
wrong=
shows() {
	cp "$files/texts" "$out/$1.texts"
	python3 tools/check-screens.py "$out/$1.texts" "${@:2}" ||
	    { echo "texts $1 $(gzip -9c "$out/$1.texts" | base64 | tr -d '\n')"; wrong="$wrong $1"; }
}

save="cp /etc/motd /home/kept"
if [ "$model" = app ]; then
	start fetch 1500 '^model: The model is here' "$save" -fetch YES
	save="ls /home"			# not uptime: its answer is what the next start waits for at its end
fi
if has ask; then
	# The key tellme types the word, so only the question follows.  The model reads the
	# nearest pieces of kappara's texts with it, and answers (ADR-0029).  An answer is as long
	# as the model makes it, and a long one takes many minutes here, so the question asks for
	# one word.  tellme tells kappara what became of the question (/proc/tellme), and the
	# dashboard shows it, on the screen of the model (13).
	start key 1500 '^answers: 1 questions, 1 with texts, 0 learned' "uptime;@tellme;say only the word yes;@dashboard 13"
	grep -a '^answers: ' "$out/key.txt" | tail -1
	grep -aq 'read for this' "$out/key.txt" || { echo "test-app: the key tellme"; tail -30 "$out/key.txt"; exit 1; }
	echo "test-app: PASS"
	exit 0
fi
if runs terminal; then
	# The terminal, and a file in /home that the last start has to find again.  The first start of
	# an app in a new simulated iPhone can take a minute or more.  kappara has the driver weights
	# when the app found the model and handed it over.
	start prompt 300 '[ap]m  up [0-9]' "$save;strsetup -c;uptime"
	grep -aq '^weights ' "$out/prompt.txt" || { echo "test-app: kappara got no model"; tail -50 "$out/prompt.txt"; exit 1; }
	# The size of the letters.  kappara knows how many fit in a row, a key changes that, and the app
	# keeps it until the next start.
	columns() { grep -a '^rows [0-9]*; columns [0-9]*' "$out/$1.txt" | sed 's/.*columns //' | tr -d '\r' | tr '\n' ' '; }
	start bigger 120 '[ap]m  up [0-9]' "stty;@bigger;stty;uptime"
	read -r usual big <<< "$(columns bigger)"
	start smaller 120 '[ap]m  up [0-9]' "stty;@smaller;stty;uptime"
	read -r kept back <<< "$(columns smaller)"
	echo "letters in a row: $usual, bigger $big, after a new start $kept, smaller again $back"
	[ "$usual" -ge 44 ] && [ "$usual" -le 48 ] && [ "$big" -lt "$usual" ] && [ "$kept" = "$big" ] && [ "$back" = "$usual" ] ||
	    { echo "test-app: the size of the letters"; tail -20 "$out/bigger.txt" "$out/smaller.txt"; exit 1; }
fi
if runs dashboard; then
	# The dashboard, after kappara was switched off and on inside the app: all its screens, while
	# kappara sends data to itself, so that they have something to show.  Two programs do it, with 53
	# threads and 25 connections, which makes long lists.
	tour dashboard 430 "@restart;load -q -t 400 -j 15 net send &;load -q -t 400 -j 10 net send &;@tour" 15
	grep -aq '^dashboard: 4 cores' "$out/dashboard.txt" && [ "$(grep -ac 'pages free' "$out/dashboard.txt")" = 2 ] ||
	    { echo "test-app: no restart, or no answer of kappara"; tail -30 "$out/dashboard.txt"; exit 1; }
	shows dashboard
	# The scheduler.  First who runs and who waits now, with nothing to do.  Then `load sched nap`: eight threads
	# that compute on four cores, and one that naps.  A snapshot of one second with what each of them got,
	# and its replay in slow motion, with threads in the queues, on the cores and on their way.  The same once
	# more, but there all programs get the scheduler EEVDF while they run, and every text is compared under
	# both schedulers, also where the screen shows the one that does not run.  That one is grey, and has a
	# picture of its own.  Then four threads that write files, which is mostly system
	# calls.  The replay is held (the second @play) for its picture, with the lines Part and Speed over the keys:
	# with four busy cores GitHub's Mac needed more than a minute for one.
	start calm 120 '^scheduler: now' "uptime;@dashboard 3"
	start scheduler 120 '^scheduler: [0-9]* steps' "load sched nap -t 120;@dashboard 3;@snapshot"
	start replay 120 '^scheduler: plays' "load sched nap -t 120;@dashboard 3;@snapshot;@play;@play"
	start eevdf 180 '^scheduler: plays' \
	    "load sched nap -t 120;@dashboard 3;@snapshot;@tab;@tab;@eevdf;@snapshot;@tab;@tab;@play;@play" -texts YES
	shows eevdf Scheduler "Scheduler, EEVDF" "Scheduler, not running"
	start grey 120 '^scheduler: System V does not run' "load sched nap -t 60;@eevdf;@dashboard 3;@tab"
	# The same with Bold Text, a setting of the iPhone under which every word is wider: the owner has it on, and
	# there "kernel" was cut (ADR-0040).  The app gets the setting when it starts.  This is a picture to look at.
	bold() {
		xcrun simctl spawn "$phone" defaults write com.apple.Accessibility EnhancedTextLegibilityEnabled -bool "$1" ||
		    echo "test-app: this Mac cannot switch Bold Text"
	}
	bold true
	start bold 120 '^scheduler: now' "load sched nap -t 60;@eevdf;@dashboard 3"
	bold false
	start files 120 '^scheduler: plays' "dispadmin -d TS;load fs write -j 4 -t 60;@dashboard 3;@snapshot;@play;@play"
	grep -ah '^scheduler: ' "$out"/{calm,scheduler,replay,eevdf,files}.txt | tr -d '\r'
	# One read() from top to bottom and back.  A program reads files that are too big for the buffers, so each block
	# comes from the disk.  One tap records, the next one ends the record, and with three more the driver is at work.
	start calls 120 '^files: step 4' "load fs read -t 120;@dashboard 7;@record;@play;@play;@play;@play" -texts YES
	grep -a '^files: ' "$out/calls.txt" | tr -d '\r'
	shows calls "Files, Flow"
fi
if runs terminal; then
	# The keys at the end of Overview.  Scheduler has the name of the one that runs, and asks first.
	start overview 120 '^dashboard: the last card' "uptime;@dashboard 0;@down"
	start switch 120 '^dashboard: asks' "uptime;@eevdf;@dashboard 0;@down;@switch" -texts YES
	shows switch Overview
	# Opening the dashboard again and again: its layout depends on the numbers, and once it never ended.
	looks=$(printf '@look;%.0s' $(seq 12))
	start looks 240 '^last' "@restart;${looks}uptime;touch /home/last;ls /home"
	[ "$(grep -ac '^looked' "$out/looks.txt")" = 12 ] || { echo "test-app: looks"; exit 1; }
	# The network: a name, this Mac's own address, and a server on it.  The app asks this Mac for the name
	# (ios/emu/net.c), so it is one that the Mac knows without the internet, which GitHub's Mac did not have once.
	python3 tools/echo-server.py 7007 & echo=$!
	start net 120 '^HELLO' "ping $(ipconfig getifaddr en0) 2;host localhost;tcpconnect 10.0.2.2 7007;hello"
	kill $echo
	grep -aq '^2 transmitted, 2 received' "$out/net.txt" && grep -aqE '^([0-9]+[.]){3}[0-9]+.?$' "$out/net.txt" ||
	    { echo "test-app: network"; tail -30 "$out/net.txt"; exit 1; }
	# Others come in: this Mac uses the shell (nc shows its lines itself, so an answer follows the
	# prompt) and puts a file there.  And the buttons /proc and /dev.
	start guests 120 '^dashboard: 4 cores' "@open;@proc;@dev;@dashboard 12"
	phone_ip=$(sed -n 's/^guests: //p' "$out/guests.txt" | tr -d '\r')
	echo "the app's address for others: $phone_ip"
	( sleep 1; echo uptime; sleep 1; echo "ps -"; sleep 2 ) | nc -w 5 "$phone_ip" 2323 > "$out/nc.txt" || true
	echo "from this Mac" > "$out/guest"
	curl -sS -m 20 -T "$out/guest" "ftp://anonymous:x@$phone_ip:2121/" || true
	grep -aq '[ap]m  up [0-9]' "$out/nc.txt" && grep -aq telnetd "$out/nc.txt" && [ "$(curl -sS -m 20 "ftp://anonymous:x@$phone_ip:2121/guest")" = "from this Mac" ] ||
	    { echo "test-app: guests"; cat "$out/nc.txt"; tail -30 "$out/guests.txt"; exit 1; }
	grep -aq ' cpuload' "$out/guests.txt" && grep -aq ' ksyms' "$out/guests.txt" ||
	    { echo "test-app: /proc, /dev"; tail -60 "$out/guests.txt"; exit 1; }
	# The green look of the terminal.  kappara does not notice it: as many letters fit in both.  The app says how
	# long a picture of the terminal took, here of the same text in both looks.  It keeps the look, so the next
	# start is green: kc, with its frames.  After that the test of vi goes back.
	start green 120 '[ap]m  up [0-9]' "cat - /proc/ps;stty;@green;stty;@green;@green;uptime"
	start green-kc 120 'Quit' "kc"
	grep -ah '^terminal: ' "$out"/{green,green-kc}.txt | tr -d '\r' | tr '\n' ';'
	echo
	[ "$(grep -ac '^rows ' "$out/green.txt")" = 2 ] && [ "$(grep -a '^rows ' "$out/green.txt" | sort -u | grep -c '')" = 1 ] &&
	    [ "$(grep -ac '^terminal: green' "$out/green.txt")" = 2 ] && grep -aq '^terminal: green' "$out/green-kc.txt" ||
	    { echo "test-app: the green look"; tail -30 "$out/green.txt" "$out/green-kc.txt"; exit 1; }
	# Does a bigger model fit into the memory?  The numbers are this Mac's; here it only has to end.
	start room 200 '^room: ' "uptime;@room"
	grep -a '^memory: \|^room: ' "$out/room.txt"
	[ "$(grep -ac '^memory: ' "$out/room.txt")" = 4 ] || { echo "test-app: room"; exit 1; }
	start vi 120 'motd *1:1' "@green;cat /home/kept;cat /home/guest;cat /etc/scheduler.conf;vi /etc/motd"
	# The key on Overview chose EEVDF, some starts ago.
	grep -aq '^DEFAULT_SCHEDULER=EEVDF' "$out/vi.txt" || { echo "test-app: the scheduler was not kept"; tail -30 "$out/vi.txt"; exit 1; }
	grep -aq '^from this Mac' "$out/vi.txt" || { echo "test-app: no /home/guest"; exit 1; }
	grep -aq '^no soup for you' "$out/vi.txt" || { echo "test-app: /home was lost"; tail -30 "$out/vi.txt"; exit 1; }
fi
# The same build on an iPad.  There the app fills the display, and everything on the dashboard is bigger (ADR-0073).
# The terminal has to have 80 columns; the rest are pictures to look at: a replay that is held, and a file with its
# blocks.  The model stays in the iPhone.
if runs dashboard; then
	xcrun simctl shutdown "$phone"
	on "iPad mini"
	install
	start mini 300 '^rows [0-9]*; columns 80' "cat /proc/ps;stty"
	start mini-scheduler 120 '^scheduler: plays' "load sched nap -t 120;@dashboard 3;@snapshot;@play;@play"
	start mini-files 120 '[ap]m  up [0-9]' "cat /etc/TIMEZONE;@dashboard 8;uptime"
fi
# The build for the App Store, and an iPad: Apple's reviewers often try iPhone apps on one.  It
# has no model there, as for everyone who starts the app for the first time.  Screen 13 is the
# one without the switch.
if runs terminal && has store; then
	xcrun simctl shutdown "$phone"
	build iphonesimulator "$(uname -m)" CODE_SIGN_IDENTITY=- $(tools/store-build.py "$out/Info.plist")
	! asks "$app" || { echo "test-app: this is not the build for the App Store"; exit 1; }
	on iPad
	install
	start pad 300 '[ap]m  up [0-9]' "uptime"
	start pad-overview 120 '^dashboard: 4 cores' "@dashboard 0"
	start pad-model 120 '^dashboard: 4 cores' "@dashboard 14"
fi
[ -z "$wrong" ] || { echo "test-app: wrong texts on the screens, see above:$wrong"; exit 1; }
echo "test-app: PASS"
