# TotK-VR
Full VR for The Legend of Zelda: Tears of the Kingdom (1.4.3) on the Lichii emulator. True stereo 3D, head tracking, Link's body in first person, motion controls with real sword swings, and the BetterVR control layout for OpenXR headsets. Bring your own game.

## About

**Why I built it:** BetterVR showed how good Breath of the Wild can be in VR, but Tears of the Kingdom had nothing like it. I wanted to explore Hyrule, the sky islands and the Depths from Link's own eyes, so I set out to bring the same kind of experience to TotK.

**How it works:** TotK VR has three parts that work together:

- **A modified emulator** (based on Lichii) that renders the game a second time for your right eye, so both eyes get their own true view.
- **A code module inside the game** that hooks the game's camera, Link's body and his actions: per-eye cameras, crouch and riding height, climbing, held items and sword swings.
- **A VR layer** that sends the picture to your headset through OpenXR, tracks your head and hands, and maps your controllers. The control scheme follows BetterVR's.

Everything ships together in one download: unzip it, add your own game and keys, and play.

**Still in active development:** TotK VR is a work in progress. I play it constantly and fix bugs as I find them, so expect regular updates. If you run into something, please open an issue with what happened and where.

## Getting started

1. Download the latest `.zip` from [Releases](../../releases) and unzip it anywhere.
2. Put your own `prod.keys` and `title.keys` (from your own Switch) in `totk-lite\user\keys`.
3. Start your headset's PC connection (for example Virtual Desktop) so your OpenXR runtime is running.
4. Double-click `TotKVR_Launcher.exe` (or `Start TotK lite.cmd`, which does the same).
5. In Lichii, add the folder with your copy of Tears of the Kingdom, make sure it's updated to version 1.4.3, and start the game.

The first launch builds the shader cache, so expect some stutter for the first few minutes.

## Controls

<a href="docs/controls.svg"><img src="docs/controls.svg" width="720" alt="TotK VR controls: left hand, right hand, body and motion gestures, and menu controls"></a>

Click the image for the full-size version.

- **Left hand:** move and crouch with the stick, use abilities with **Y** (hold for the ability wheel), hold **X** to rotate in Ultrahand or throw a carried object, **trigger** to lock on or raise your shield.
- **Right hand:** turn with the stick (click for the inventory, hold for the map), **A** to talk, interact and pick up (hold to run), **B** to jump, **trigger** to attack, shoot or throw.
- **Grips:** grab and interact. Reach over a shoulder and squeeze to draw or put away a weapon (right shoulder) or bow (left shoulder). Hold the grip there for that quick menu.
- **Motion:** swing your right hand to hit, raise your left hand to chest height to guard with a shield (push forward to parry), and put both hands to your mouth while squeezing both grips to whistle.
- **Automatic:** your view lowers when you crouch or ride, and stays off the wall while you climb.
- **Fuse to the weapon in your hand:** activate the Fuse ability (left Y), then draw the weapon from your back (right shoulder + grip).
- **Throw an item from the item quick menu:** with a weapon equipped, hold the grip behind your right shoulder. While your hand is still there, press d-pad up (thumb rest + left stick up), pick your item, then let go. This is temporary and will be simpler in an update.
- **Menus, talk and shops:** A selects, B goes back, the triggers switch tabs and the right stick click closes the inventory or map.

## Performance

TotK VR was built and tested on an **NVIDIA RTX 4060** with a **13th-gen Intel Core i5**.

Tears of the Kingdom is heavy on both the CPU and the GPU under emulation, and VR adds to that. On that setup it holds a steady **60 fps nearly everywhere** even with upscaling. The exceptions are big towns such as **Lookout Landing** and **Kakariko Village**, where it dips around 47-50. A faster CPU helps most there.

## Credits

- **[BetterVR](https://github.com/Crementif/BotW-BetterVR)** by Crementif and contributors: the control layout, body slots, gestures and much of the camera and controls code are ported from it (MIT).
- **[Lichii](https://github.com/zortos293/Lichii)** by zortos293, built on the Eden and yuzu emulators: the bundled emulator, modified for TotK VR (GPL-3.0). The changes are listed in [`emulator/TOTKVR_CHANGES.md`](emulator/TOTKVR_CHANGES.md).
- **[totk-60fps-1.4.3](https://github.com/flabanabba8/totk-60fps-1.4.3)** by flabanabba8: the dynamic frame-rate timing (MIT).

Full licence texts are in [`totk-lite/licenses`](totk-lite/licenses), including Microsoft's DirectX Shader Compiler, Qt and the emulator's other components.

## License

TotK VR is licensed under the [GNU General Public License v3.0](LICENSE).

## Disclaimer

This project is not affiliated with, endorsed by or sponsored by Nintendo. The Legend of Zelda: Tears of the Kingdom is a trademark of Nintendo. No Nintendo files are included: no game files, keys, firmware, saves or shader caches. You need your own copy of the game (version 1.4.3) and your own keys from your own Switch.
