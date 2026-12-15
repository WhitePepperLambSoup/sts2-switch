# The steps of tools/make_glyphs.py that need the engine. Run with
#   --script tools/glyphs.gd -- <step> <work folder>
extends SceneTree

const FONTS := {
	"NotoSansMonoCJKsc-Regular": "res://themes/fonts/zhs/noto_sans_mono_cjksc_regular_shared.tres",
	"SourceHanSerifSC-Bold": "res://themes/fonts/zhs/source_han_serif_sc_bold_shared.tres",
	"SourceHanSerifSC-Medium": "res://themes/fonts/zhs/source_han_serif_sc_medium_shared.tres",
}
# What the player reads first, so characters that appear together lie together in the file.
const FIRST := ["main_menu_ui.json", "card_keywords.json", "cards.json", "powers.json", "relics.json", "potions.json", "monsters.json", "intents.json", "gameplay_ui.json", "map.json", "events.json"]

var work := ""
var step := ""

func _initialize() -> void:
	var a := OS.get_cmdline_user_args()
	step = a[0]
	work = a[1]
	match step:
		"extract": extract()
		"build": build()
		"bake": bake()
	quit()

func collect(v: Variant, out: Dictionary) -> void:
	if v is Dictionary:
		for k in v: collect(v[k], out)
	elif v is Array:
		for x in v: collect(x, out)
	elif v is String:
		for i in v.length():
			if v.unicode_at(i) >= 32: out[v[i]] = true

func extract() -> void:
	var chars := {}
	for lang in ["zhs", "eng"]:
		var dir: String = "res://localization/" + lang + "/"
		var names := Array(DirAccess.get_files_at(dir)).filter(func(n): return n.ends_with(".json"))
		names.sort_custom(func(x, y):
			var i := FIRST.find(x) if x in FIRST else 99
			var j := FIRST.find(y) if y in FIRST else 99
			return i < j if i != j else x < y)
		for n in names:
			collect(JSON.parse_string(FileAccess.get_file_as_string(dir + n)), chars)
	for c in range(33, 127): chars[String.chr(c)] = true
	var f := FileAccess.open(work + "/chars.txt", FileAccess.WRITE)
	f.store_string("".join(chars.keys()))
	for n in FONTS:
		var v: FontVariation = load(FONTS[n])
		f = FileAccess.open(work + "/" + n + ".otf", FileAccess.WRITE)
		f.store_buffer((v.base_font as FontFile).data)
	print("GLYPHS: ", chars.size(), " characters, ", FONTS.size(), " fonts")

func metrics(f: Font) -> Array:
	return [f.get_height(48), f.get_ascent(48), f.get_descent(48), f.get_underline_position(48), f.get_underline_thickness(48), f.get_string_size("打出一张攻击牌，造成12点伤害。Ay", 0, -1, 48)]

func build() -> void:
	var p := PCKPacker.new()
	p.pck_start(work + "/sts2_fonts.pck", 32)
	for n in FONTS:
		var v: FontVariation = load(FONTS[n])
		var f: FontFile = v.base_font
		var before := metrics(v)
		f.clear_cache()
		f.data = FileAccess.get_file_as_bytes(work + "/" + n + ".sub.otf")
		var after := metrics(v)
		f.clear_cache()
		ResourceSaver.save(f, work + "/" + n + ".res")
		var imp := ConfigFile.new()
		imp.load(f.resource_path + ".import")
		var target: String = imp.get_value("remap", "path")
		p.add_file(target, work + "/" + n + ".res")
		print("GLYPHS: ", target, " metrics ", "unchanged" if str(before) == str(after) else "CHANGED %s -> %s" % [before, after])
	p.flush()

# Every character in every font, as records of 12 integers (font hash, glyph, size,
# range, transform, w, h, 0) and w * h * 4 bytes.
func bake() -> void:
	if not ProjectSettings.load_resource_pack(work + "/sts2_fonts.pck"):
		print("GLYPHS: cannot load the font pack")
		return
	var chars := FileAccess.get_file_as_string(work + "/chars.txt")
	var out := FileAccess.open(work + "/glyphs.raw", FileAccess.WRITE)
	for n in FONTS:
		var v: FontVariation = load(FONTS[n])
		var f: FontFile = v.base_font
		for i in range(0, chars.length(), 32): v.get_string_size(chars.substr(i, 32), 0, -1, 24)
		var id := hash(f.data)
		var size := Vector2i(f.msdf_size, 0)
		for c in f.get_cache_count():
			if f.get_transform(c) != v.variation_transform or f.get_embolden(c) != 0.0: continue
			var pages: Array[Image] = []
			for i in f.get_texture_count(c, size): pages.append(f.get_texture_image(c, size, i))
			var tf := f.get_transform(c)
			var count := 0
			for g in f.get_glyph_list(c, size):
				var t := f.get_glyph_texture_idx(c, size, g)
				if t < 0: continue
				var r := Rect2i(f.get_glyph_uv_rect(c, size, g)).grow(-1)
				for x in [id, g & 0xffffff, f.msdf_size * 64, f.msdf_pixel_range, int(tf.x.x * 65536), int(tf.x.y * 65536), int(tf.y.x * 65536), int(tf.y.y * 65536), r.size.x, r.size.y, 0, 0]: out.store_32(x)
				out.store_buffer(pages[t].get_region(r).get_data())
				count += 1
			print("GLYPHS: ", n, " cache ", c, ": ", count, " glyphs, ", f.data.size(), " bytes, hash ", id)
			break
	print("GLYPHS: done")