Shadow Hearts: Covenant - PC port, beta 1
=========================================

An unofficial fan project. Not made or approved by the owners of Shadow Hearts.
You need your own two discs of the USA version (SLUS-21041). The program holds code
of the game translated for the PC, so it is only for people who own the discs:
please do not pass it on or upload it.


START
-----
1. Unpack the whole folder to a place where you may write, for example
   C:\Games\SHC. Not into "Program Files". Use plain letters in the folder name.
2. Make an ISO image of each of your discs (ImgBurn: "Create image file from disc").
3. Start SHC-Launcher.exe and pick the two images. The launcher copies a few MB
   from each. Keep the images: the game reads from them all the time.
4. Click "Play disc 1".

Windows may warn about an unknown program, because the launcher is not signed.


WHAT YOU NEED
-------------
- Windows 10 (version 1703 or later) or Windows 11, 64-bit.
- A processor with AVX2 and at least 6 fast cores. 8 cores are better. With 4
  cores the game runs, but fights slow down often.
  Measured on a Ryzen 7 5800H, of 60 pictures per second: 8 cores 60, 6 cores
  58 to 59, 4 cores about 57 on average with dips to about 40.
- 8 GB of memory, about 9 GB of disk space including the two disc images.
- A graphics driver with Vulkan. Any normal driver from AMD, Intel or NVIDIA has
  it. An AMD chip is used to help with the drawing; others are not needed for it.
- The Microsoft Visual C++ runtime 2015-2022 (x64). Most PCs have it. The
  launcher tells you when it is missing; get it from Microsoft then:
  https://aka.ms/vs/17/release/vc_redist.x64.exe


KEYS
----
A controller is the best way to play (Xbox, DualShock 4, DualSense).

  Keyboard            PlayStation button
  X or Space          Cross (confirm)
  C or Esc            Circle (back)
  Z                   Square
  V                   Triangle (menu)
  Arrows or W A S D   Direction buttons
  Q / E               L1 / R1
  Left / right Shift  L2 / R2
  Enter               Start
  Tab                 Select

The keyboard works only while no controller is connected.

  F11                 Full screen on and off
  Ctrl+F7             Change the disc, when the game asks for it
  F9                  Save a picture capture for a bug report

Close the window to quit. Esc does not quit.


CHANGING DISCS
--------------
At the end of disc 1 the game asks for disc 2. Press Ctrl+F7, then confirm.
To go on with a save from disc 2 later, start with "Play disc 2".


SAVES
-----
Your saves are in the folder "saves". Copy that folder now and then: it is your
memory card. Save often and in more than one slot; this is a beta.


KNOWN PROBLEMS
--------------
- The heaviest boss moves slow the game down for some seconds. The music is
  stretched meanwhile.
- Vibration of the DualShock 4 is not confirmed.
- Voices in cutscenes may be a little late. Please report the scene.
- Side quests and shops have been played less than the main story.


SOMETHING WENT WRONG?
---------------------
1. If the picture is wrong, press F9 right away.
2. If the game hangs, wait 30 seconds before you close it.
3. In the launcher click "Make report file". It makes one zip in the folder "logs"
   with the logs and your settings, without your user name.
4. Send the zip and write: where you were in the game, what you did, what
   happened, whether it happens again, and your processor and graphics card.
   A phone photo of the screen helps too.

F9 captures (folder "captures") hold pictures and memory of the game. Send one
only when you are asked for it.


LICENCES
--------
See THIRD-PARTY-NOTICES.txt. This software uses code of FFmpeg, licensed under the
LGPLv2.1, and is based in part on the work of the Independent JPEG Group. The port
is built on PS2Recomp (GPL-3.0).
