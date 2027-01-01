SWSE Foliage Fix 2.0 - plants sway about their roots, and nothing else moves
Needs SWSE 1.1 or later and its foliage feature.

SWITCH IT ON
 In the console:  features foliagefix on
                  features foliage on

WHAT IT DOES
 SWSE's foliage feature makes plants sway by adding lines to the game's vertex
 programs. SWSE 1.1.1 puts them behind the first line that reads the position:
  - often that line computes something else, and points are lost for a frame (holes);
  - on NVIDIA cards the sway goes in before the model's offset, so plants bend about
    the middle of their box, and the push by the player is never added;
  - particles, beams, sky and screen programs get the lines too.
 This mod takes SWSE's lines out of every program and puts them where the model's
 position is complete. Programs without one are left exactly as the game made them.

NEW ON NVIDIA CARDS
 Grass now parts around the player, as SWSE meant it to. `wind push 0` switches that off.

COMMAND
 foliagefix     how many programs sway, how many were left alone, and why

It changes one pointer in SWSE's memory while the game runs, never a file.
