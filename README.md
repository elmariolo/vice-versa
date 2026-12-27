<p align="center"><img src="cover.png" alt="Vice-Versa" width="100%"></p>

# Vice-Versa

**Your real Android phone inside the game, and the game's phone inside your real Android phone.**

Vice-Versa is a mod for the game that joins the in-game phone and your real Android phone,
in both directions. It is based on [vice-real-phone](https://github.com/bwcon/vice-real-phone) by
**bwcon**, and grows it into a two-way link: everything the original did, plus the game's own phone
on your Android.

> Vice-Versa is a fork of bwcon's work. All the credit for the original idea, the phone link and
> the in-game phone screen goes to bwcon: see [Credits](#credits).

[Features](#features) · [What you need](#what-you-need) · [Install](#install) ·
[Connect your phone](#connect-your-phone) · [Keys](#keys) · [Questions](#questions) ·
[Build](#build) · [Credits](#credits)

---

## Features

- **Notifications of your real Android phone in the game.** Calls and messages of your phone show
  as cards in the game, with sound. You can answer, decline or silence a call without leaving it.
- **See and use your real phone in the game.** Take out the game's phone and hold **T**: it shows
  your Android's screen, live. Give it the mouse to tap, swipe and scroll.
- **NEW: see and use the game's phone on your real Android phone.** While the game's phone is out,
  the Vice-Versa app shows the game's phone menu on your Android. Move in it from there with
  swipes, taps and the volume keys.
- **NEW: get the game's calls and notifications on your real Android phone.** When someone calls
  you in the game, your Android rings. Messages and alerts of the game's phone come in as Android
  notifications, with their sender and text.
- **NEW in 1.2: the game's own ringtones and pictures.** Your Android rings with the ringtone you
  chose in the game's phone, at the same moment as the game (a ringtone of an NPC's phone does not
  ring it). A ringtone you try in the game's Settings plays on your Android too. Notifications and
  calls show the game's contact pictures and app icons. Vice-Versa reads them from the game's own
  files when the game starts (`audio.rpf` and `data\ttdb\ui\ttdb_ui.ttpf`): none of them is in
  this package.
- **NEW in 1.2: the app comes up by itself** when you take out the game's phone (with Android's
  "Display over other apps", which Vice-Versa allows for it).
- **No ReShade required.** Vice-Versa is one DLL that the game runner loads from its `mods`
  folder. It draws in the game by itself.
- **In-game menu (F11) to link your phone.** See the state of the link, and pair a new phone with
  a QR code, with a 6-digit code, or over USB, without leaving the game.
- **No complicated connections, no firewall ports.** Everything goes through adb, over USB or
  Wireless debugging on your own network. No port has to be opened on the PC, and nothing goes to
  the internet.
- **It cleans up after itself.** When the game closes, Vice-Versa ends adb and everything it
  started. `Vice-Versa-watch.exe` waits for the game to end, however it ends (a crash too), and
  then ends every `adb.exe` still running, including another program's.

## What you need

| | |
|---|---|
| Game | tested with Vodka and with larp-more-better (with or without VISE), but should work with any launcher that loads DLLs from its `mods` folder. |
| Phone | **Android 11 or later**, with Developer options turned on. iPhone is not supported. |
| adb | Google's adb. If it is missing, Vice-Versa downloads it from Google's platform-tools the first time. |
| Not needed | ReShade, root, ViceHook. |

## Install

1. Copy `mods\Vice-Versa.dll` and the folder `mods\Vice-Versa\` from this package into the `mods`
   folder of your game runner.
2. Put the Vice-Versa app in that folder as `mods\Vice-Versa\Vice-Versa.apk` (build it as shown in
   [Build the app](#build-the-app)). Vice-Versa installs it on your phone, and updates it, by itself.
3. Start the game.

`mods\Vice-Versa\` then holds:

| File | What |
|---|---|
| `Vice-Versa.ini` | The keys. Made with the normal keys if it is missing. |
| `Vice-Versa.log` | What Vice-Versa did, for when something goes wrong. |
| `Vice-Versa.apk` | The Android app that Vice-Versa installs on your phone. |
| `Vice-Versa-watch.exe` | Ends adb when the game ends, even after a crash. |
| `scrcpy-server-v5.1` | The unchanged scrcpy server, which sends your phone's screen. |
| `adb.exe`, `AdbWinApi.dll`, `AdbWinUsbApi.dll` | Google's adb (downloaded if missing). |
| `last-phone.txt` | The last phone, to connect again by itself. |

## Connect your phone

First, on your phone: **Settings > About phone**, tap **Build number** seven times to turn on
Developer options.

**Wi-Fi (Wireless debugging)**

1. The PC and the phone must be on the same network.
2. On the phone: **Developer options > Wireless debugging**, turn it on.
3. In the game, press **F11** and choose to pair with a QR code, then scan it from **Wireless
   debugging > Pair device with QR code**. Or choose the 6-digit code, and type the code and port
   that **Pair device with pairing code** shows.

**USB**

1. On the phone: **Developer options > USB debugging**, turn it on.
2. Connect the cable, and allow the PC on the phone when it asks.
3. On Samsung phones, **Auto Blocker** can stop USB debugging: turn it off while you use the mod.

After the first time, Vice-Versa connects by itself: the last phone, a phone on USB, or a paired
phone with Wireless debugging on. Vice-Versa gives the app what it needs on the phone by itself,
through adb: its notifications, "Display over other apps", and no battery saving for it (so that
Android does not stop its link while the phone sleeps). Some phones (Xiaomi, Samsung) have a
battery saver of their own: if the app still disconnects, turn it off there for Vice-Versa.

## Use it in the game

- **Your phone in the game:** take out the game's phone and hold **T**. The game's phone now shows
  your Android. Press **Home** to give the mouse to your phone (tap, swipe, scroll), and again to
  give it back to the game. Hold **T** again to go back to the game's phone.
- **The game's phone on your Android:** with the game's phone out, open the Vice-Versa app on your
  phone (Vice-Versa also brings it up by itself). Swipe and tap to move in the game's phone menu.
  Leave the app, and the game's phone shows your Android; come back to it, and the game's menu is
  there again.
- **Calls and messages:** a call of your phone shows as a card in the game. Hold the keys on the
  card to answer, decline or silence it. A call of the game rings on your Android.
- **Hide everything:** press **End** to hide Vice-Versa and its cards, for example when you record
  or stream.

## Keys

| What | Key | In `Vice-Versa.ini` |
|---|---|---|
| Vice-Versa menu (link and pairing) | F11 | `[Menu] Key` (F1 to F24) |
| Your phone on the game's phone (hold) | T | `[Keyboard] Phone` |
| Mouse to your phone / to the game | Home | `[Keyboard] Mouse` |
| Hide Vice-Versa | End | `[Keyboard] Hide` |
| Answer / Decline / Silence a call (hold) | Page Up / Page Down / Delete | `[Keyboard] Answer`, `Decline`, `Dismiss` |
| The keys the app presses in the game's phone menu | Arrows, Enter, Backspace | `[App] Up`, `Down`, `Left`, `Right`, `Accept`, `Back` |

`Debug=true` in `[Menu]` (not in the file as it comes) adds a Debug part to the F11 menu, with the
log on the screen.

Put a `+` between keys that are held together, such as `Ctrl+H`. Key names: A to Z, 0 to 9,
F1 to F24, Num 0 to Num 9, Ctrl, Shift, Alt, Insert, Delete, Home, End, PgUp, PgDn, Up, Down,
Left, Right, Space, Tab, Enter, Backspace, Caps Lock, Pause. The game uses a change as soon as the
file is saved.

## Calls and messages

- The cards in the game show the app and who it is from, never the text of your messages.
- The voice of a real call goes through your real phone, not through the game.
- Do not use the mod for emergency calls: use your phone.

## Privacy and safety

- The link runs only while the game is open.
- Nothing is uploaded, and Vice-Versa keeps no pictures, messages or names of your phone. The only
  thing it keeps is the address of the last phone, to connect again.
- If you record or stream while your phone is on the game's phone, your phone's screen is in the
  recording. Press **End** to hide it.
- Turn off USB debugging and Wireless debugging when you are done.

## Questions

**The game's phone does not show my phone.** Press **F11**: the menu shows the state of the link
and what is missing. `mods\Vice-Versa\Vice-Versa.log` says more.

**Pairing does not work.** The PC and the phone must be on the same network. Codes expire after a
short time: start pairing again from **F11**.

**The app says "Waiting for the game".** The game is not running, or the link is not up yet. Look
at **F11**.

**The game's calls and messages do not show on my phone.** Allow the Vice-Versa app's
notifications in the phone's settings.

**The app's keys do nothing in the game.** The game's window needs the focus.

**Does it work with an iPhone?** No: it needs adb, which only Android has.

**How do I remove it?** Delete `mods\Vice-Versa.dll` and `mods\Vice-Versa\`, and uninstall the
Vice-Versa app from your phone.

## How it works

- **Your phone in the game:** adb starts the unchanged scrcpy server on the phone. It sends the
  screen as H.264 video, and takes the touches and keys from the mouse. Vice-Versa paints the
  picture on the game's phone screen, in Direct3D 12.
- **The game's phone on your Android:** Vice-Versa copies the game's phone screen in Direct3D 12
  and sends it to the Vice-Versa app. The app sends its gestures back as keys for the game.
- **Calls and messages of the game:** Vice-Versa follows the game's phone (its call screen, its
  notifications and its ringtone) and tells the app, which shows them as Android notifications.
- The app reaches the PC through `adb reverse`: a connection that the PC opens to the phone, so no
  port is opened on the PC.
- Vice-Versa does not change any game file.

## Build

### Build the DLL

On Windows with Visual Studio 2022 Build Tools (or Visual Studio) and the C++ workload:

    cd source\dll
    build.cmd

Output: `build\Vice-Versa.dll`, `build\Vice-Versa-watch.exe` (it goes in `mods\Vice-Versa\`) and
`build\Vice-Versa.ini`. It finds the Build Tools by itself, or
runs from an "x64 Native Tools Command Prompt".

It can also be cross-built on Linux with zig (`pip install ziglang`): `build_vrp.sh` is the script
used for the builds in `mods/` (its paths are those of the machine it was made on).

### Build the app

Open `source/android` in Android Studio and build the release (**Build > Generate App Bundles or
APKs > APK**, or `gradlew assembleRelease`). The APK is
`app/build/outputs/apk/release/Vice-Versa-release.apk`: copy it to `mods\Vice-Versa\Vice-Versa.apk`.
The release is signed with the debug key, so it installs without making a key. `versionCode` in
`app/build.gradle` must match `kAppVersion` in `source/dll/src/menu_protocol.h`: Vice-Versa updates
the app on the phone when they differ.

## Credits

**Vice-Versa is built on [vice-real-phone](https://github.com/bwcon/vice-real-phone) by
[bwcon](https://github.com/bwcon).** The idea, the link to the phone with adb and scrcpy, the real
phone on the in-game phone, the call and message cards and the keys all come from bwcon's mod.
Thank you, bwcon, for making it and for sharing it as free software. More of bwcon's mods:
[bwcon.github.io/vcmods](https://bwcon.github.io/vcmods).

Vice-Versa also thanks the people that the original mod thanks, and the projects it uses:

- [scrcpy](https://github.com/Genymobile/scrcpy) by Romain Vimont and Genymobile: the server that
  sends the phone's screen (Apache 2.0).
- The Android Open Source Project, for adb.
- [Dear ImGui](https://github.com/ocornut/imgui) by Omar Cornut: the in-game menu (MIT).
- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu: the hooks (BSD 2-clause).
- [QR Code generator](https://www.nayuki.io/page/qr-code-generator-library) by Project Nayuki:
  the pairing QR code (MIT).
- [stb_image and stb_image_write](https://github.com/nothings/stb) by Sean Barrett: zlib and PNG
  for the game's pictures (MIT or public domain).
- [bcdec](https://github.com/iOrange/bcdec) by Sergii Kudlai: the BC7 and BC1-3 decoder for the
  game's pictures (MIT or public domain).
- [SixNG](https://github.com/holdmysocks/SixNG) by holdmysocks: its notes on the game's texture
  stores showed how `ttdb_ui.ttpf` is made (no code of it is used).
- Saira Condensed font by Omnibus-Type (SIL Open Font License).
- ReShade by Patrick Mours (crosire), which the original mod was built on.
- FruitBowl by lethaltoast, which inspired the original mod.
- The developers of the open-source game runners.

## License

Vice-Versa is free software under the **GNU General Public License v3.0**, like the original
vice-real-phone (see `LICENSE`). The licenses of the third-party parts are in
`source/dll/third_party` (qrcodegen's is at the top of its source files); scrcpy's is also in
`mods/Vice-Versa/scrcpy-LICENSE.txt`.

This is a fan project. It is not made by, or connected with, the makers of the game, Google or
Samsung, and it contains no game files.
