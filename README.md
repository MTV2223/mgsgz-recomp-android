# MGS Ground Zeroes Recomp for Android

Metal Gear Solid V: Ground Zeroes for Xbox 360, recompiled to run natively on Android. Not an emulator: the
game's program is translated to ARM code ahead of time, with the
[ReXGlue](https://github.com/rexglue/rexglue-sdk) recompiler. **Early test version.**

**[Download the app](https://github.com/MTV2223/mgsgz-recomp-android/releases)** ·
**[Report a bug](https://github.com/MTV2223/mgsgz-recomp-android/issues/new/choose)**

| Game | Status |
| --- | --- |
| Metal Gear Solid V: Ground Zeroes | Early test version, here |
| [Metal Gear Solid 2: Sons of Liberty](https://github.com/MTV2223/mgs2-hd-recomp-android) | Early test version |
| [Metal Gear Solid 3: Snake Eater](https://github.com/MTV2223/mgs3-hd-recomp-android) | Early test version |
| [Metal Gear Solid: Peace Walker](https://github.com/MTV2223/mgspw-hd-recomp-android) | Early test version |

**The app has no game files and no game code.** It reads your own disc and builds the game on your device,
once. It is a fan project, not made or supported by Konami. Please do not ask for or share disc images.

## What to expect

- Tested on one device so far: Retroid Pocket 6 (Snapdragon 8 Gen 2), at 720p. The main mission and its cutscenes run
  at a steady 30 FPS there. The other missions are not tested yet. That is where you come in.
- This game asks a lot more of a phone than the HD Collection. A slower chip than the Snapdragon 8 Gen 2 will
  most likely not hold 30 FPS yet. Reports from other devices help a lot, also when it runs badly.
- Needs Android 13 or newer, 64 bit, and a device with 8 GB of memory or more. Snapdragon with an Adreno 7xx GPU is
  recommended, because the app includes the Turnip driver by Mr_Purple_666 for it. Other GPUs are untested.
- In the first minutes some objects appear a moment late, while the app prepares their shaders. They are kept, so this
  gets better each time you play.
- Best with a gamepad, built in or connected. Without one, touch controls show on the screen.
- Online features and the companion app of the time do not work.

## What you need

- Your own dump of **Metal Gear Solid V: Ground Zeroes** for Xbox 360, as an ISO. It must be the version with title
  4B4E085C, version 0.0.0.15. The app checks this first.
- At least 1.2 GB of free space on the device while the game is built, besides the ISO.

## Install and play

1. Download `MGSGZ-Recomp-App-v0.14.apk` from the [releases](https://github.com/MTV2223/mgsgz-recomp-android/releases)
   and install it.
2. Copy your ISO to the device. Open the app and tap **Choose your disc**.
3. Tap **Build the game** and wait until it says **Play**. This happens once and takes roughly 5 to 10
   minutes on a Snapdragon 8 Gen 2, longer on slower chips. All cores are busy, so the device gets warm.
4. In the game, **Back** opens the quick menu, with the settings below and Quit.

Keep the ISO on the device, the game reads its data from there.

**Steady 30 FPS:** on at first. The frames come at an even pace. Switch it off in the quick menu to let the game run as
fast as it can.

**Gyro aiming:** press **Back** in the game and turn on **Gyro aiming**. Move the device while you aim over the shoulder,
in first person or with the binoculars, also together with the stick. It gets finer with the zoom by itself. **Gyro
sensitivity** goes from 50% to 300%. It is off at first.

**Touch controls:** an Xbox gamepad on the screen. It shows by itself when no gamepad is connected. Set it to **Always**
or **Off** on the start screen or in the quick menu. The left stick starts where your thumb lands on the left half, the
right stick on the right half. **MENU** opens the quick menu. Touch controls work together with gyro aiming.

**Free up space:** this row on the start screen makes a smaller copy of your disc image, without the parts that the game
does not need. When the copy is checked, the game uses it, and you can delete the full image from the device. The game does
not have to be built again. On a PC, `python tools/trim_disc.py mgsgz gz.iso "Ground Zeroes only.iso"` does the same.

**Updating:** install the new version over the old one. Your saves and the built game stay, and most updates take
only seconds.

## Report a bug

1. In the app, leave **Test log** on Basic and play until it happens.
2. Go back to the start screen and choose **Share logs**. The ZIP is also saved in Download. It has your
   device model, Android version, driver, the name of your disc file and performance numbers.
3. Open an issue here with the ZIP, where in the game it happened, and a picture or video if you can.

If the game looks wrong, also try with **Fast graphics** off and tell us whether that changes it.

## Known problems

- Short hitches the first time an area or an effect is seen.
- 720p and 30 FPS for now.

## More native ports

Looking for more games that run natively on Android handhelds? See [Recompa](https://recompa.app/), a free and
open source launcher and catalog of ports. This project is not in its catalog yet.

## Credits

[ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) by Tom Clay, built on the work of the
[Xenia](https://xenia.jp) project. Turnip is part of [Mesa](https://mesa3d.org), built by Mr_Purple_666.
[libadrenotools](https://github.com/bylaws/libadrenotools) by Billy Laws. All licenses:
`common/android/assets/licenses.txt`.

The compiler in the app is the Clang of [Zig](https://ziglang.org), unchanged.

## The source

`mgsgz/` has the fixes for this game, `common/` the app and what all the games share, `tools/app/` the scripts that
pack the app. The SDK is ReXGlue 0.16.0 with the changes in `patches/`: apply them to the v0.16.0 source, the sdl3 one
in `thirdparty/sdl3`.
