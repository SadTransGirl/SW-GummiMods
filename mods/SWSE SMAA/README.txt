SWSE SMAA 1.2 - anti-aliasing for Stranger's Wrath HD
Needs SWSE 1.1 or later and the Steam version of the game.

SETUP
 In the game open the console and type:  features smaa on
 Nothing to change in the launcher. While SMAA works, the mod switches the game's own
 FXAA off (in memory only) and hands back to it in menus and when SMAA is off.
 With supersampling (antialiasing=2 or more) SMAA stays out of the way.

COMMANDS
 smaa           is it working, and what it costs on your graphics card
 smaa half      only the right half of the picture, to compare. Again: all of it
 smaa edges     shows the edges it found. Again: back to the picture
 smaa high      smaa ultra      quality, for this session; smaa.txt keeps it
 smaa again     starts it again after it switched itself off

SAFETY
 After three frames of nearly a second or longer within half a minute SMAA switches
 itself off for the session and writes what took so long to swse_log.txt.

WHAT IT DOES
 The game's FXAA runs over the finished picture, HUD and texts included. SMAA runs
 before the HUD is drawn, so texts stay sharp, and it only touches pixels along edges.
 Like FXAA it works on one frame at a time: it cannot stop thin things in the distance
 from shimmering while you move. Only supersampling does that here.

SMAA is by Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego
Gutierrez; see SMAA-LICENSE.txt.
