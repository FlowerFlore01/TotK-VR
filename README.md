# TotK-VR
Full VR for The Legend of Zelda: Tears of the Kingdom (1.4.3) on the Lichii emulator. True stereo 3D, head tracking, Link's body in first person, motion controls with real sword swings, and the BetterVR control layout for OpenXR headsets. Bring your own game.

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
