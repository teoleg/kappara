# Privacy

This page is about the kappara app for iPhone.

**kappara collects nothing about you.**  There is no account, no advertising and no tracking.

## What stays on your iPhone

What you type, your files in `/home`, your questions to `tellme` and its answers.  The language
model runs on the iPhone itself.

Your files are in the app's folder, which you can open in the Files app.  They are in the backup of
your iPhone, as those of other apps are.  When you delete the app, they are gone.

## What goes over the network

- **The language model**, when you tap on its download.  It comes from GitHub.  GitHub sees the
  address of your connection, as with every download, and counts the downloads
  ([GitHub's privacy statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement)).
- **What time it is.**  At every start, and then about every 17 minutes, kappara asks a time server how
  far off its clock is.  It is `time.cloudflare.com`, of the company Cloudflare.  Cloudflare sees the
  address of your connection, and what kappara's clock shows.  You can write another server into
  `/etc/ntp.conf`, or none: then kappara asks nobody.
- **What your own commands do.**  `ping` or `nc` reach the computer that you name.  Your iPhone
  looks up its name as it does for every app.
- **Other computers in your Wi-Fi**, only while the switch "Let other computers in" is on.  Then
  anyone in the same Wi-Fi can use the shell and the files in `/home`, without a password.  The
  switch is off at every start of the app.

## What Apple tells me

Apple tells every developer how often an app was downloaded.  It also passes on reports about
crashes and use, from people who allow that in the settings of their iPhone.  What you type in the
app is not in them.

## The test version

The version in TestFlight has one more switch, "In the background".  iOS lets the app go on in the
background only while it asks for the location, so the switch does that.  The app does not look at
the location, does not keep it and does not send it.  TestFlight itself tells me who tests, and
when the app crashes.

## Questions

Ask me on [GitHub](https://github.com/teoleg/kappara/issues).  Everyone can read what is written
there, so please leave out what is private.

December 2026
