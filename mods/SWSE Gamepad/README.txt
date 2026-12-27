SWSE Gamepad 0.8 - controller support for Stranger's Wrath HD
Needs SWSE 1.1 or later.

SETUP
 1. In the game's launcher set Controls to "Keyboard + Mouse". This matters: with a
    controller profile the game's own pad code runs too, constant firing included.
 2. In the game open the console (the ` / ~ key), type:  features gamepad on
    SWSE remembers it.
 3. Close the console. The mod is silent while the console is open.

COMMANDS
 pad            what it found: pads, Steam Input, keys
 pad test       shows what each button does and which way the gyro turns, 15 seconds
 pad rumble     tries both vibration motors
 pad gyro 3     tries another gyro speed; also: pad gyro off / first / always / hold
 pad icons xbox changes the button pictures: xbox, playstation, steam or auto
 pad sens 2200  tries another camera speed
 pad keys       the key behind every action
 pad steam      opens Steam's layout screen
 pad reload     re-reads gamepad.txt and the game's config.txt

HOW IT WORKS
 Movement goes into the game as a real analog stick. Buttons and camera go in as
 keyboard and mouse input. In menus, use the d-pad and A.
 Tutorials name your controller's buttons (prompts = off in gamepad.txt for keys).
 With the game in English they are drawn as icons, in the style icon_style picks. The
 PlayStation set, the green A and the red B are the game's own, read from your game
 files; the others are in the icons folder (icons\steam for the black Steam
 Controller buttons) and can be replaced (32-bit TGA, square,
 16 to 512 pixels, a power of two).
 If the camera speed feels uneven, switch off "Enhance pointer precision" in Windows.

VIBRATION
 The game still works out its original Xbox vibration, but the PC version never
 sends it to a controller. This mod does, and adds a jolt when Stranger is hurt.

GYRO AND TRACKPAD (Steam Input controllers)
 The right trackpad moves the camera. Turning the controller does too, in first
 person. Hold LB and click the right stick to switch gyro off or on: a strong tick
 means on, a light one off. R4 does the same in the Steam layout. The "Gyro on / off
 (while held)" action pauses gyro while you put your hands back; bind it to a grip or
 a stick touch with `pad steam`. In third person that button switches gyro on.
 Do not also set up a gyro in Steam's layout: both would turn the camera. If the view
 drifts, calibrate the gyro in Steam's settings.

REMOVE
 features gamepad off, then delete this folder.
