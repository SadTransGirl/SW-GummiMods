SWSE NoBlur 1.1 - no distance blur or glow trails in Stranger's Wrath HD
=========================================================

Needs SWSE 1.1 or later and the Steam version of the game.

SWITCH IT ON
  Copy the "SWSE NoBlur" folder into  <game>\SWSEMods\ , then in the console:
      mods reload
      features noblur on
  `noblur` shows whether the blur is off.
  `features noblur off` puts it back.

WHAT IT DOES
  Distance blur: things away from the focus point are softened, and the
  softness moves as you look around. This turns it off while you play and in
  cutscenes. An area change or a cutscene cut can show it for a frame or two.

  Glow trails: lamps, signs and other bright things drag fading copies of
  themselves behind them when you turn, because the game mixes the glow of
  earlier frames into each new one. This wipes the old glow. Lamps glow as
  before when you stand still.

  SWSE's own graphics add-on softens the distance too, unless graphics.txt
  says not to. This mod adds  dof_enable 0  to graphics.txt for you.
  `features noblur off` sets it to 1, which is SWSE's normal setting. If you
  delete this mod instead, change that line yourself.

WHAT IT LEAVES ALONE
  - The blurred background behind menus.
  - The sky. The game always softens it a little, and that is fixed in its code.
  - Edge smoothing (antialiasing), which softens the picture slightly. It is
    in the game's launcher.

It changes values in memory while the game runs, never the game's files.
