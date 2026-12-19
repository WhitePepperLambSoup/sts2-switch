# Looks into the running game: --script user://probe.gd (copy it into the save folder).
# Put one command a line into cmd.txt beside this file; the answers go to the log as
# "[probe] ...". On a phone, Android/data/io.github.sts2switch/files has room for both,
# and arguments.txt there with the two lines "--script" and the path of this file.
#
#   ls [text]        visible controls that take the mouse, where they are on the
#                    console's 1280x720 panel, and their text
#   mouse            the control under the mouse
#   get PATH NAME    a property of a node
#   call PATH NAME [TEXT]  a method, with the rest of the line as its argument
#   find TEXT        nodes whose name contains TEXT
#   click TEXT       press the first control "ls TEXT" would print, with the mouse
#   type TEXT        type into the text field that has the focus
#   tap TEXT         touch the first control "ls TEXT" would print with a finger, as the
#                    screen of a phone or a tablet does (for IosTouch.cs: STS2_TOUCH_MOUSE=1)
#   hold TEXT        the same, half a second long
#   tap2 TEXT        a finger, then a second one beside it: a right click
#   watch on|off     print the mouse events the game gets
#   bot on|off       play on its own, with the mouse: events, map, fights, rewards.
#                    The game's own --autoslay only knows runs for one player
#   shaders          load every scene and material of the game once, which compiles all
#                    their shaders into user://shader_cache; from the main menu, minutes
#   shot FILE        save the picture as FILE beside this one (not with --headless)
#   quit
extends SceneTree

func _initialize() -> void:
	change_scene_to_file(ProjectSettings.get_setting("application/run/main_scene"))
	root.window_input.connect(seen)
	print("[probe] ready")

# Events still to send, one a frame (null: a frame without one): the game hovers before
# it clicks.
var events: Array[InputEvent] = []
var watching := false

func _process(_delta: float) -> bool:
	if not events.is_empty():
		var e: InputEvent = events.pop_front()
		if e:
			Input.parse_input_event(e)
		return false
	if FileAccess.file_exists(here("cmd.txt")):
		var lines := FileAccess.get_file_as_string(here("cmd.txt")).split("\n", false)
		DirAccess.remove_absolute(here("cmd.txt"))
		for line in lines:
			run(line.strip_edges())
		print("[probe] done")
	if not to_load.is_empty():
		load_next()
	if bot and Time.get_ticks_msec() >= next_move:
		next_move = Time.get_ticks_msec() + 400
		move()
	return false

func here(name: String) -> String:
	return get_script().resource_path.get_base_dir().path_join(name)

func run(line: String) -> void:
	var a := line.split(" ", false)
	if a.is_empty():
		return
	match a[0]:
		"ls":
			controls(root, a[1] if a.size() > 1 else "")
		"mouse":
			var h := root.gui_get_hovered_control()
			print("[probe] mouse at ", panel(root.get_final_transform() * root.get_mouse_position()), " over ", h.get_path() if h else "nothing")
		"get", "call":
			var n := root.get_node_or_null(a[1]) if a.size() > 2 else null
			if n == null:
				print("[probe] no node: ", line)
			elif a[0] == "get":
				print("[probe] ", a[2], " = ", n.get(a[2]))
			else:
				print("[probe] ", a[2], "() = ", n.callv(a[2], [" ".join(a.slice(3))] if a.size() > 3 else []))
		"find":
			find(root, a[1])
		"click":
			click(line.substr(6))
		"type":
			for c in line.substr(5):
				for down in [true, false]:
					var k := InputEventKey.new()
					k.unicode = c.unicode_at(0)
					k.pressed = down
					events.append(k)
		"tap", "hold", "tap2":
			var c := first(root, line.substr(a[0].length() + 1))
			if c == null:
				print("[probe] nothing to touch: ", line)
				return
			var at := where(c).get_center()
			print("[probe] ", a[0], " ", panel(at), " ", c.get_path())
			touch(0, at, true)
			if a[0] == "tap2":
				events.append(null)
				events.append(null)
				touch(1, at + Vector2(80, 0), true)
				events.append(null)
				events.append(null)
				touch(1, at + Vector2(80, 0), false)
			else:
				for i in (30 if a[0] == "hold" else 2):
					events.append(null)
			touch(0, at, false)
		"watch":
			watching = a[1] == "on"
		"bot":
			bot = a[1] == "on"
		"shaders":
			materials("res://")
			print("[probe] ", to_load.size(), " files to load")
		"shot":
			root.get_texture().get_image().save_png(here(a[1]))
		"quit":
			quit()

# ---- shaders ----------------------------------------------------------------

var to_load: PackedStringArray
# A particle material makes its shader in a later frame than the one it is loaded in.
var loaded: Array[Resource] = []

func materials(dir: String) -> void:
	for f in ResourceLoader.list_directory(dir):
		if f.ends_with("/"):
			materials(dir + f)
		elif f.get_extension() in ["tscn", "tres", "res", "material", "gdshader"]:
			to_load.append(dir + f)

func load_next() -> void:
	var f := to_load[-1]
	to_load.resize(to_load.size() - 1)
	loaded.append(load(f))
	if loaded.size() > 5:
		loaded.pop_front()
	if to_load.size() % 250 == 0:
		print("[probe] ", to_load.size(), " files left")

func panel(p: Vector2) -> Vector2i:
	return Vector2i(p * 1280.0 / root.size.x)

func where(c: Control) -> Rect2:
	var t := root.get_final_transform() * c.get_global_transform_with_canvas()
	return t * Rect2(Vector2.ZERO, c.size)

func click(filter: String) -> void:
	var c := first(root, filter)
	if c == null:
		print("[probe] nothing to click: ", filter)
		return
	print("[probe] click ", panel(where(c).get_center()), " ", c.get_path())
	press(where(c).get_center())

func press(at: Vector2) -> void:
	for i in 4:
		var m := InputEventMouseMotion.new()
		m.position = at + Vector2(i, 0)
		m.global_position = m.position
		events.append(m)
	for down in [true, false]:
		var b := InputEventMouseButton.new()
		b.position = at
		b.global_position = at
		b.button_index = MOUSE_BUTTON_LEFT
		b.button_mask = MOUSE_BUTTON_MASK_LEFT if down else 0
		b.pressed = down
		events.append(b)

func touch(finger: int, at: Vector2, down: bool) -> void:
	var t := InputEventScreenTouch.new()
	t.index = finger
	t.position = at
	t.pressed = down
	events.append(t)

func seen(e: InputEvent) -> void:
	if not watching:
		return
	if e is InputEventMouseButton:
		print("[probe] mouse button %d %s at %s, buttons %d" % [e.button_index, "down" if e.pressed else "up", panel(e.position), e.button_mask])
	elif e is InputEventMouseMotion:
		print("[probe] mouse motion to %s, buttons %d" % [panel(e.position), e.button_mask])
	elif e is InputEventScreenTouch:
		print("[probe] finger %d %s at %s" % [e.index, "down" if e.pressed else "up", panel(e.position)])

func describe(c: Control) -> String:
	var r := where(c)
	return "%s %s [%s] %s" % [panel(r.get_center()), panel(r.size), text_of(c), c.get_path()]

func takes_mouse(c: Control) -> bool:
	return c.get_script() and c.mouse_filter == Control.MOUSE_FILTER_STOP or String(c.name).ends_with("Button")

func first(n: Node, filter: String) -> Control:
	for c in n.get_children():
		if c is CanvasItem and not c.visible:
			continue
		if c is Control and takes_mouse(c) and Rect2(Vector2.ZERO, root.size).has_point(where(c).get_center()) and describe(c).contains(filter):
			return c
		var f := first(c, filter)
		if f:
			return f
	return null

func text_of(n: Node) -> String:
	var t := ""
	if n is Label or n is RichTextLabel:
		t = n.get_parsed_text() if n is RichTextLabel else n.text
		return t.strip_edges().replace("\n", " ").left(40)
	for c in n.get_children():
		t = text_of(c)
		if t != "":
			return t
	return ""

func controls(n: Node, filter: String) -> void:
	for c in n.get_children():
		if c is CanvasItem and not c.visible:
			continue
		if c is Control and takes_mouse(c):
			var line := describe(c)
			if Rect2(Vector2.ZERO, root.size).intersects(where(c)) and (filter == "" or line.contains(filter)):
				print("[probe] ", line)
		controls(c, filter)

func find(n: Node, part: String) -> void:
	for c in n.get_children():
		if String(c.name).contains(part):
			print("[probe] ", c.get_path(), " (", c.get_class(), ")", " visible" if c is CanvasItem and c.is_visible_in_tree() else "")
		find(c, part)

# ---- the bot ----------------------------------------------------------------

const FIRST := ["NPopupYesNoButton", "NFtueConfirmButton", "NDisclaimerProceedButton"]
const THEN := ["NConfirmButton", "NMiscConfirmButton", "NChoiceSelectionSkipButton", "NProceedButton", "NRewardButton",
	"NGridCardHolder", "NCardHolderHitbox", "NEventOptionButton", "NRestSiteButton", "NTreasureButton",
	"NTreasureRoomRelicHolder", "NAncientDialogueHitbox", "NCardRewardAlternativeButton", "NRelicBasicHolder",
	"NNormalMapPoint", "NAncientMapPoint", "NBossMapPoint", "NGameOverContinueButton", "NReturnToMainMenuButton",
	"NUnlockConfirmButton"]

var bot := false
var next_move := 0
var idle := 0

func kind(n: Node) -> String:
	var sc: Script = n.get_script()
	return sc.resource_path.get_file().get_basename() if sc else ""

func collect(n: Node, into: Dictionary) -> void:
	for c in n.get_children():
		if c is CanvasItem and not c.visible:
			continue
		if c is Control and Rect2(Vector2.ZERO, root.size).has_point(where(c).get_center()):
			var k := kind(c)
			if k == "" and c.name == "Hitbox" and kind(c.get_parent()) == "NCreature":
				k = "creature"
			# With others, the button that ended the turn takes it back until all have.
			if k == "NEndTurnButton" and (text_of(c).contains("取消") or text_of(c).contains("Cancel")):
				k = "waiting"
			if k != "" and c.get("_isEnabled") != false:
				if not k.ends_with("MapPoint") or c.get("IsTravelable"):
					into.get_or_add(k, []).append(c)
		collect(c, into)

func move() -> void:
	var all := {}
	collect(root, all)
	for k in FIRST:
		if all.has(k):
			return choose(k, all[k][0])
	# The second half of playing a card: where it should go.
	if all.has("NEndTurnButton") and all.has("NHandCardHolder") and all.has("creature"):
		if randf() < 0.15:
			return choose("end turn", all["NEndTurnButton"][0])
		var card: Control = all["NHandCardHolder"].pick_random()
		print("[bot] card ", text_of(card))
		press(where(card).get_center())
		press(where(all["creature"].pick_random()).get_center())
		return
	if all.has("waiting"):
		return
	var options := []
	for k in THEN:
		if all.has(k):
			options.append_array(all[k])
	if options.is_empty() and all.has("NEndTurnButton"):
		return choose("end turn", all["NEndTurnButton"][0])
	if options.is_empty():
		idle += 1
		if idle % 50 == 0:
			print("[bot] nothing to do; on screen: ", all.keys())
		return
	idle = 0
	var c: Control = options.pick_random()
	choose(kind(c), c)

func choose(what: String, c: Control) -> void:
	print("[bot] ", what, " ", text_of(c))
	press(where(c).get_center())
