# kappara in the App Store

What is different in a build for the App Store, what the owner does at
[App Store Connect](https://appstoreconnect.apple.com), and the texts for the store page, ready to
copy.  Apple's rules are those that its pages gave on 29 December 2026.

## The build

`ios/store` holds the version for the App Store.  A push with a new number there sends the build to
TestFlight after every test has passed: the jobs `emulator-on-arm` and `app-on-mac`, and `make test` on a PC, for
which `kernel-tests` waits (`.github/workflows/iphone.yml`).  A test version waits for none of them
([`APP.md`](APP.md), "Sending it to the phone").  There the owner can try what Apple will review.  It does not go into the store by itself: that takes
*Submit for Review*, which only the owner can press.

Three things differ from a test version:

- **The number.**  The first was 2.0, because 1.0 on GitHub is the code of 0.24, and the second is 2.1.  Once
  Apple has approved a version it takes only higher numbers, for TestFlight too.  So a test version after 2.1
  has a number such as 2.1.69, and the next one for the store is 2.2.
- **No switch "In the background".**  It asks iOS for the location, and Apple allows that only for
  something that the app does with it.  `tools/store-build.py` leaves the two entries for it out of
  `Info.plist`, and `KAPPARA_STORE` leaves out the code.  Before a version for the store
  `tools/test-app.sh` builds the app both ways and looks whether the one for the store can ask for the location.
- **It may leave the team.**  A test version is marked for the owner's own testers.

Before it is sent, the test on the Mac also starts this build on a simulated iPad.  The app is for both
(ADR-0073).  Once a version for the iPad has been in the App Store, the iPad cannot be taken out again, as
[developers report](https://developer.apple.com/forums/thread/36520).

When the app begins to send, keep or ask for anything new, [`PRIVACY.md`](PRIVACY.md) and the answers
under *App Privacy* change first.

## Once, in App Store Connect

1. *App Information*: category Developer Tools, second category Education.  Content rights: yes, the
   app has content of others, and it has the rights (the Gemma model, and the mathematics in
   `lib/libm`).  Regulated medical device: no.
2. *Age rating*: answer "Infrequent" for Profanity or Crude Humor, for Alcohol, Tobacco, or Drug Use
   or References, for Medical or Treatment Information, for Mature or Suggestive Themes, and for Guns
   or Other Weapons.  All else: no, or none.  The reason is the model, which writes about what it is
   asked.  This gives 13+.
3. *App Privacy*: the link is `https://github.com/teoleg/kappara/blob/main/docs/PRIVACY.md`.  Then
   *Get Started*, "No, we do not collect data from this app", *Save*, *Publish*.
4. *Pricing and Availability*: free, and all countries except China mainland.  A chat with an AI
   model needs a registration there.
5. *Business*, *Agreements*, and next to Digital Services Act *Complete Compliance Requirements*: is
   the owner a trader in the sense of the EU?  Only the owner can judge that.  Signs for it are money
   from the app, advertising, and an app that belongs to one's business.  "This is not a trader
   account" shows nothing.  A trader's address, phone number and e-mail address are public in the EU.

## For each version

1. On the page of the version, *Version* gets the number that is in `ios/store`.
2. Pictures, 1 to 10 for a size.  A phone with the large display, such as an iPhone 12 Pro Max, makes
   them as Apple wants them (1284 × 2778).  Good ones: an answer of `tellme`, the dashboard's
   Overview, CPU and Streams, and a file of `/usr/src` in `vi`.  If the page also asks for the size of
   a phone with Dynamic Island: the test on the Mac makes pictures of 1206 × 2622.  They are at the
   bottom of the run of [iPhone app](https://github.com/teoleg/kappara/actions/workflows/iphone.yml)
   that sent this version, and of each that was started by hand, as `pictures`, for 14 days.
   Because the app is for the iPad too, Apple also wants
   [at least one picture of a 13-inch iPad](https://developer.apple.com/help/app-store-connect/reference/app-information/screenshot-specifications/).
   No test makes one yet.
3. Copy the texts below into their fields.
4. *Build*: the plus sign, and the build with this number.
5. *App Review Information*: name, phone number and e-mail address of the owner, "Sign-in required"
   off, and the notes below.
6. *App Store Version Release*: "Manually release this version".
7. *Save*, *Add for Review*, and then *Submit for Review*.
8. When Apple has approved it: *Release this version*.

If Apple wants a change in the app, the repaired build gets the next number, in `ios/store` and on
the page of the version.

## The texts

Subtitle:

```
An operating system with an AI
```

Promotional text:

```
A whole operating system on your iPhone, written from scratch, with a language model inside. Ask it how it works. The answer is made on your iPhone.
```

Description:

```
kappara is my own operating system, built from scratch. This app runs it on your iPhone. It has its own kernel, shell, files, network and programs.

It also has a language model inside. Type tellme and your question, and it answers in its own words. Ask how kappara works, what a command does, or what a hash table is. The model runs on your iPhone, and your questions never leave it.

What can you do in it? Work in a real shell. Write files with vi. Run programs in the background and bring them back. Look at processes, memory and connections in /proc. Push a module on a stream and see it on the dashboard a second later. Read the whole source code of the system in /usr/src.

The dashboard shows what the system does right now. You see the load of each processor, memory, disk, network, the open streams and the work of the model.

The ideas come from the whole history of Unix systems, from Research Unix and BSD to System V. I took from each what I think is the best answer.

Please read this before you get it. kappara is for people who like to look inside a system. You type commands, there are no windows. The language model is a download of 3 GB over Wi-Fi, and it starts only when you tap on it. Everything else works without it. For the model I recommend an iPhone with 6 GB of memory or more, such as an iPhone 12 Pro or an iPhone 14. A language model can be wrong, so check what matters.

No account. No ads. No tracking.
```

Keywords:

```
kernel,shell,terminal,command line,emulator,LLM,language model,source code,computer science,editor
```

Support URL (writing there needs a GitHub account; if Apple wants more, use a page with an e-mail
address that may be public):

```
https://github.com/teoleg/kappara/issues
```

Copyright: `2026` and the owner's name.

Notes for the review:

```
kappara is my own operating system. It runs in my own emulator. Both are in the app. No account is needed.

HOW TO TRY IT
1. Open the app. After a few seconds you see the prompt kappara:/#
2. Type ls /bin and Enter. Then cat /proc/meminfo, and man ls.
3. Tap the key with the wheel. This is the dashboard, with a screen for each part of the system.
4. The language model is optional and needs Wi-Fi. On the dashboard open Model and tap "Get it: 3 GB, over Wi-Fi". When it is there, tap "Restart now". Then type: tellme what is a hash table

PROGRAMS
The emulator reads each instruction and computes it in C. It makes no machine code at run time. All programs of kappara come with the app, and the app downloads no code. A person can write files and copy own programs into the emulated computer. They run only inside it and cannot change the app. The source code of the system is in the app and can be read there, in /usr/src.

THE DOWNLOAD
The only download is the file of the language model, from the releases of my repository on GitHub. It is data, not code. The app says how big it is and starts it only after a tap. The model is Gemma 4 E2B by Google, under the Apache License 2.0. Google filtered its training data and tested it for safety. It runs on the iPhone. Questions and answers stay there. A bad answer can be reported on the support page.

THE NETWORK
Commands such as ping and nc open connections, so iOS may ask for access to the local network. The switch "Let other computers in" on the screen Network is off at every start of the app. While it is on, computers in the same Wi-Fi can use the shell with telnet and copy files with FTP. The app says so next to the switch.

PRIVACY
The app collects no data.
```
