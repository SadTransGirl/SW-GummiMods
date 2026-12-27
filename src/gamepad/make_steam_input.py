"""Writes ../../mods/SWSE Gamepad/steam_input/: the action manifest and one default layout per pad type."""
import os
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "mods", "SWSE Gamepad", "steam_input")
BUTTONS = [("jump", "Jump / menu select"), ("camera_mode", "First / third person"), ("bounty", "Action / capture bounty"),
  ("punch", "Punch"), ("shake", "Shake off / heal"), ("reload", "Reload"), ("pause", "Pause"),
  ("inventory", "Inventory"), ("zoom", "Zoom"), ("fire_left", "Fire left / spin attack"),
  ("fire_right", "Fire right / headbutt"), ("fine_aim", "Fine aim (hold)"), ("ammo_up", "Menu / ammo up"),
  ("ammo_down", "Menu / ammo down"), ("ammo_left", "Menu / ammo left"), ("ammo_right", "Menu / ammo right"),
  ("quicksave", "Quick save"), ("quickload", "Quick load"), ("gyro_button", "Gyro on / off (while held)"),
  ("gyro_toggle", "Gyro on / off (switch)")]
TYPES = {"controller_triton": "steam_controller_2026", "controller_xboxone": "xboxone", "controller_xbox360": "xbox360", "controller_xboxelite": "xboxelite",
  "controller_ps4": "ps4", "controller_ps5": "ps5", "controller_ps5_edge": "ps5_edge",
  "controller_switch_pro": "switch_pro", "controller_neptune": "steamdeck", "controller_generic": "generic"}

def kv(node, d=0):
    t, s = "\t" * d, ""
    for k, v in node:
        s += f'{t}"{k}"\t\t"{v}"\n' if isinstance(v, str) else f'{t}"{k}"\n{t}{{\n{kv(v, d + 1)}{t}}}\n'
    return s

ACTIONS = [("gameplay", [("title", "Stranger"), ("legacy_set", "0"),
  ("StickPadGyro", [
    ("move", [("title", "#move"), ("input_mode", "joystick_move")]),
    ("look", [("title", "#look"), ("input_mode", "joystick_move")]),
    ("look_mouse", [("title", "#look_mouse"), ("input_mode", "absolute_mouse")])]),
  ("Button", [(n, "#" + n) for n, _ in BUTTONS])])]
LOC = [("english", [("title", "Stranger's Wrath HD - SWSE Gamepad"),
  ("description", "In-game actions from the SWSE Gamepad mod, on the original Xbox layout."),
  ("move", "Move"), ("look", "Camera (stick)"), ("look_mouse", "Camera (trackpad)")] + BUTTONS)]

def press(a):
    return [("activators", [("Full_Press", [("bindings", [("binding", f"game_action gameplay {a}")])])])]
def group(i, mode, inputs, analog=None):
    g = [("id", str(i)), ("mode", mode), ("inputs", [(k, press(a)) for k, a in inputs])]
    if analog: g.append(("gameactions", [("gameplay", analog)]))
    return ("group", g)

GROUPS = [
  ("button_diamond", "four_buttons", [("button_a", "jump"), ("button_b", "reload"), ("button_x", "bounty"), ("button_y", "shake")], None),
  ("dpad", "dpad", [("dpad_north", "ammo_up"), ("dpad_south", "ammo_down"), ("dpad_east", "ammo_right"), ("dpad_west", "ammo_left")], None),
  ("joystick", "joystick_move", [("click", "punch")], "move"),
  ("right_joystick", "joystick_move", [("click", "camera_mode")], "look"),
  ("left_trigger", "trigger", [("edge", "fire_left")], None),
  ("right_trigger", "trigger", [("edge", "fire_right")], None),
  ("switch", "switches", [("button_escape", "pause"), ("button_menu", "inventory"), ("left_bumper", "fine_aim"), ("right_bumper", "zoom")], None)]

# Pads with trackpads: the right one aims like a mouse, beside the right stick.
PAD_GROUPS = [("right_trackpad", "absolute_mouse", [], "look_mouse")]
# ... and an upper grip button: R4 switches the gyro.
GRIPS = [("button_back_right_upper", "gyro_toggle")]

def layout(ctype):
    groups = GROUPS
    if ctype in ("controller_triton", "controller_neptune"):
        groups = [(s, m, i + GRIPS if s == "switch" else i, a) for s, m, i, a in GROUPS] + PAD_GROUPS
    body = [("version", "3"), ("revision", "2"), ("title", "#title"), ("description", "#description"),
            ("controller_type", ctype), ("major_revision", "0"), ("minor_revision", "2"),
            ("actions", ACTIONS), ("action_layers", []), ("localization", LOC)]
    body += [group(i, m, inp, an) for i, (_, m, inp, an) in enumerate(groups)]
    body.append(("preset", [("id", "0"), ("name", "gameplay"),
                 ("group_source_bindings", [(str(i), src + " active") for i, (src, *_) in enumerate(groups)])]))
    return [("controller_mappings", body + [("settings", [])])]

def write(name, node):
    with open(os.path.join(OUT, name), "w", newline="\r\n") as f: f.write(kv(node))
os.makedirs(OUT, exist_ok=True)
for t, f in TYPES.items(): write(f + ".vdf", layout(t))
write("manifest.vdf", [("Action Manifest", [
  ("configurations", [(t, [("0", [("path", f + ".vdf")])]) for t, f in TYPES.items()]),
  ("actions", ACTIONS), ("action_layers", []), ("localization", LOC)])])
