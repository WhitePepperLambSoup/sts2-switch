# Draws every canvas shader of the game once, in every way the 2D renderer can
# draw, so that Godot and Mesa compile it and leave it in their caches. Run by
# warm.sh on the PC; the caches go to the console (docs/V0115_NOTES.md).
#
# A pipeline is compiled when something is first drawn with it, per kind of draw:
# textured rectangle, nine-patch, triangles (meshes, polygons, Spine, CPU
# particles) and primitives. The game has no 2D lights, so there is no lit variant.
extends SceneTree

const LIST = "/switch/sts2_nx/save/warm.json"

var queue: Array = []      # [name, Material]
var items: Array[RID] = []
var current: Material
var wait := 0
var done := 0
var files: Array = []
var tex: ImageTexture
var seen := {}

func _initialize() -> void:
	var img := Image.create(8, 8, false, Image.FORMAT_RGBA8)
	img.fill(Color.WHITE)
	tex = ImageTexture.create_from_image(img)
	queue.append(["(no material)", null])
	for blend in 5:
		for light in 3:
			for anim in 2:
				var m := CanvasItemMaterial.new()
				m.blend_mode = blend
				m.light_mode = light
				m.particles_animation = anim == 1
				queue.append(["CanvasItemMaterial %d %d %d" % [blend, light, anim], m])

	var list: Dictionary = JSON.parse_string(FileAccess.get_file_as_string(LIST))
	for e in list["code"]:
		var s := Shader.new()
		s.code = e[1]
		add_shader(e[0], s)
	# Loaded one at a time, when their turn comes.
	files.append_array(list["paths"])
	files.append_array(list["holders"])
	print("WARM: start, ", queue.size(), " materials and ", files.size(), " files")

func add_shader(where: String, s: Shader) -> void:
	if s == null:
		print("WARM: cannot load ", where)
		return
	if s.get_mode() != Shader.MODE_CANVAS_ITEM or seen.has(s.code):
		return
	seen[s.code] = true
	var m := ShaderMaterial.new()
	m.shader = s
	queue.append([where, m])

func walk(where: String, v: Variant, depth: int) -> void:
	if depth > 12:
		return
	if v is Array:
		for x in v:
			walk(where, x, depth + 1)
		return
	if not (v is Resource):
		return
	if v is Shader:
		add_shader(where, v)
		return
	if seen.has(v):
		return
	seen[v] = true
	if v is PackedScene:
		var st: SceneState = v.get_state()
		for n in st.get_node_count():
			for p in st.get_node_property_count(n):
				walk(where, st.get_node_property_value(n, p), depth + 1)
		return
	if v is Texture2D and not (v is ViewportTexture):
		return
	for p in v.get_property_list():
		if p.usage & PROPERTY_USAGE_STORAGE:
			walk(where, v.get(p.name), depth + 1)

func _process(_dt: float) -> bool:
	if wait > 0:
		wait -= 1
		return false
	for i in items:
		RenderingServer.free_rid(i)
	items.clear()
	current = null
	if queue.is_empty() and not files.is_empty():
		var f: String = files.pop_front()
		walk(f, load(f), 0)
		return false
	if queue.is_empty():
		print("WARM: done")
		quit()
		return false
	var e: Array = queue.pop_front()
	current = e[1]
	done += 1
	print("WARM: ", done, " (", files.size(), " files left) ", e[0])
	var canvas := root.world_2d.canvas
	for kind in 4:
		var it := RenderingServer.canvas_item_create()
		RenderingServer.canvas_item_set_parent(it, canvas)
		if current:
			RenderingServer.canvas_item_set_material(it, current.get_rid())
		var r := Rect2(100 + 120 * kind, 100, 100, 100)
		var pts := PackedVector2Array([r.position, r.position + Vector2(100, 0), r.end])
		var cols := PackedColorArray([Color.WHITE, Color.WHITE, Color.WHITE])
		var uvs := PackedVector2Array([Vector2.ZERO, Vector2(1, 0), Vector2.ONE])
		match kind:
			0: RenderingServer.canvas_item_add_texture_rect(it, r, tex.get_rid())
			1: RenderingServer.canvas_item_add_nine_patch(it, r, Rect2(0, 0, 8, 8), tex.get_rid(), Vector2(2, 2), Vector2(2, 2))
			2: RenderingServer.canvas_item_add_triangle_array(it, PackedInt32Array([0, 1, 2]), pts, cols, uvs, PackedInt32Array(), PackedFloat32Array(), tex.get_rid())
			3: RenderingServer.canvas_item_add_primitive(it, pts, cols, uvs, tex.get_rid())
		items.append(it)
	wait = 2
	return false