SWSE Framecap 1.0 - a working frame rate limit for Stranger's Wrath HD (Steam)
Needs SWSE 1.1 or later.

WHY
 The launcher's "max fps" is saved, but the game never uses it. Far above 60 fps
 Stranger can stick to the ground until he jumps, and may not start running.

SETUP
 In the game's console (~) type:  features framecap on

COMMANDS
 framecap         the limit, and how steady the last 600 frames were
 framecap 72      try another limit
 framecap off     no limit for this session
 framecap reload  re-read framecap.txt

REMOVE
 features framecap off, then delete this folder.
