Fleet: Ocarina of Time and Majora's Mask in one randomizer

Full guide, Archipelago included: GUIDE.md in this folder, or
  https://github.com/skijer/FleetShip/releases/latest
Trailer: https://youtu.be/1HjUWtOB-K0

You need your own legally dumped ROMs. None are included.
  Ocarina of Time: N64 NTSC 1.0, 1.1 or 1.2
  Majora's Mask: N64 US or GameCube US

First launch
  1. Run fleet.exe on Windows, or fleet on Linux and macOS.
  2. Choose your Ocarina of Time ROM, then your Majora's Mask ROM, when Fleet asks.
     Fleet opens each game by itself to build its files, and closes it again. It takes a few minutes.
  3. Choose Combo (OoT + MM).

Fleet remembers where your ROMs are, so after an update it rebuilds the files without asking again.
If something fails, Fleet says which game and where its log is.

Windows needs the Microsoft Visual C++ 2015-2022 x64 runtime.
Linux needs the OpenGL library libOpenGL.so.0 (Ubuntu and Debian: sudo apt install libopengl0) and zenity or
kdialog for the file pickers. If Fleet does not open, run ./fleet from a terminal in this folder: the
terminal and logs/Fleet.log say why.

Keep this folder together: Fleet loads the games from Ship\ and 2Ship\, and its own mods from mods\.
Saves are kept in saves\ beside Fleet.
