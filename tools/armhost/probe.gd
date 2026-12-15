# Looks into the running game: --script user://probe.gd (copy it into the save folder).
# Put one command a line into user://cmd.txt; the answers go to the log as "[probe] ...".
#
#   ls [text]        visible controls that take the mouse, where they are on the
#                    console's 1280x720 panel, and their text
#   mouse            the control under the mouse
#   get PATH NAME    a property of a node
#   call PATH NAME [TEXT]  a method, with the rest of the line as its argument
#   find TEXT        nodes whose name contains TEXT
#   quit
extends SceneTree

func _initialize() -> void:
	change_scene_to_file(ProjectSettings.get_setting("application/run/main_scene"))
	print("[probe] ready")

func _process(_delta: float) -> bool:
	if FileAccess.file_exists("user://cmd.txt"):
		var lines := FileAccess.get_file_as_string("user://cmd.txt").split("\n", false)
		DirAccess.remove_absolute("user://cmd.txt")
		for line in lines:
			run(line.strip_edges())
		print("[probe] done")
	return false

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
		"quit":
			quit()

func panel(p: Vector2) -> Vector2i:
	return Vector2i(p * 1280.0 / root.size.x)

func where(c: Control) -> Rect2:
	var t := root.get_final_transform() * c.get_global_transform_with_canvas()
	return t * Rect2(Vector2.ZERO, c.size)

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
		if c is Control and (c.get_script() and c.mouse_filter == Control.MOUSE_FILTER_STOP or String(c.name).ends_with("Button")):
			var r := where(c)
			var line := "%s %s [%s] %s" % [panel(r.get_center()), panel(r.size), text_of(c), c.get_path()]
			if Rect2(Vector2.ZERO, root.size).intersects(r) and (filter == "" or line.contains(filter)):
				print("[probe] ", line)
		controls(c, filter)

func find(n: Node, part: String) -> void:
	for c in n.get_children():
		if String(c.name).contains(part):
			print("[probe] ", c.get_path(), " (", c.get_class(), ")", " visible" if c is CanvasItem and c.is_visible_in_tree() else "")
		find(c, part)