"""Apply the Switch port's source edits to a stock Godot checkout before building.

usage: python tools/apply_engine_patches.py <godot source dir>

Called by scripts/build-native-from-source.ps1. Each edit replaces one exact,
unique snippet; an edit already present is skipped, and a snippet that is
neither in its original nor its edited form stops the build (a different
Godot version needs the edit re-checked, not guessed).

Edits
-----
gd_mono.cpp, GDMono::initialize -- load the NativeAOT library on Android when
the pack has no assemblies directory.

  Stock 4.5 on Android sets api_assemblies_dir to res://.godot/mono/publish/<arch>
  (godotsharp_dirs.cpp) and refuses to go on unless that directory exists in
  the pack. Slay the Spire 2's pack is the Windows export: its assemblies are
  NativeAOT-compiled into libsts2.so, so there is no such directory, and the
  engine stopped with ".NET: Assemblies not found" before ever trying
  try_load_native_aot_library -- which on Android dlopen()s "lib<assembly>.so"
  by bare name and needs no directory at all. The StS2Launcher's custom engine
  pointed the check at a data path instead; this does the equivalent without
  touching anything else: if the directory is missing on Android, load the
  NativeAOT library; if that also fails, report it. The hostfxr/CoreCLR probes
  are skipped once NativeAOT is loaded, since they can only fail (no JIT on
  Switch) and the CoreCLR one would dlopen a library that is not there.

particles_storage.cpp -- with STS2_GPU_PARTICLES=0 in the environment (config.txt
gpu_particles 0, the default), GPU particles cost nothing at all.

  They cannot run on this console (the compute dispatch hangs the GPU), so the
  wrapper drops the dispatches. But Godot still compiled a compute shader and a
  pipeline for every particle material the moment it was loaded, on the main
  thread and without a placeholder: 2.7 s each on the console. The first attack
  card with a new effect stopped the game for 5 s, the first fight for 19 s, all
  of it for programs that never run. With the switch off they are not compiled,
  their buffers are not allocated, and the canvas skips them as inactive. The one
  default shader Godot needs to describe its layouts is still built.

text_server_adv.cpp -- glyphs come out of a file (STS2_GLYPHS) instead of being
computed.

  The game's fonts are multichannel distance fields, and one Chinese character
  takes tens of milliseconds to turn into one on this console. The fonts ship with
  the common ones done, but more than a thousand characters of the text are not
  among them, so a card, a tooltip or a dialogue with new characters stopped the
  game for each of them. tools/make_glyphs.py computes every character beforehand.
  A glyph is found by its number, a hash of the font file and the size and shape it
  is wanted in; whatever the file does not know is simply computed as before.

main.cpp -- the fonts come from STS2_FONTS_PCK when both it and STS2_GLYPHS exist.

  The same fonts cut down to the characters the game can show, without the 150 MB
  of finished glyph pictures that the glyph file replaces. The numbers in the glyph
  file belong to these fonts, not to the shipped ones.

android_input_handler.cpp -- a second mouse button while the first stays down.

  Stock Godot releases the first one before it presses the second, and a cancelled
  button is never released at all. source/nx_input.c needs "right click with the
  left button held" for a second finger on the touchscreen.

error_macros.cpp -- no script stack traces in engine messages, unless STS2_TRACES is
set (config.txt engine_verbose 1).

  Every engine error or warning collected the C# stack for the log. The first one
  has to sort a table of every method in the game, the others still walk the stack
  by hand: one harmless message was a visible stutter.

renderer_canvas_render_rd.cpp -- do not free what is already gone.

  A canvas texture remembers the uniform sets made with it and frees them when it
  changes or goes away. If a texture in such a set was deleted first, the set went
  with it, and the second free is an error message ("Attempted to free invalid ID"),
  several after every fight.

main_utilities.mm, app_delegate_service.mm -- the iOS app (ios/Shell.mm) has a say.

  The app adds its own command line (sts2_ios_arguments): the game data and the log
  in the app's Documents folder, the renderer, and the environment the game code reads.
  Before the engine starts, the app may first ask for the game data (sts2_ios_hold):
  the engine then starts when it is there, and the lifecycle calls that come before
  that leave the engine alone. Apps built with the iOS 27 SDK start only with the
  scene lifecycle, which Godot 4.5 does not have: GDTSts2Scene gets the window
  that the app delegate used to make and passes the scene's activity on to it.
  Without a scene manifest in the Info.plist everything is as before.
"""
import sys
from pathlib import Path

T = "\t"
PARTICLES = "servers/rendering/renderer_rd/storage_rd/particles_storage.cpp"
TEXT = "modules/text_server_adv/text_server_adv.cpp"

TEXT_H = "modules/text_server_adv/text_server_adv.h"

GLYPHS = r'''#include "core/io/compression.h"

// sts2_nx: see tools/apply_engine_patches.py. The file is "STS2GLY1", a count, the
// keys in ascending order, one Entry per key, then the pixels, zstd-compressed.
namespace {
struct Sts2nxGlyphs {
	struct Entry {
		uint64_t offset;
		uint32_t size;
		uint16_t w, h;
	};
	Mutex lock;
	FILE *f = nullptr;
	LocalVector<uint64_t> keys;
	LocalVector<Entry> entries;

	Sts2nxGlyphs() {
		const char *path = getenv("STS2_GLYPHS");
		if (path && *path && (f = fopen(path, "rb"))) {
			char magic[8];
			uint64_t count = 0;
			if (fread(magic, 1, 8, f) == 8 && memcmp(magic, "STS2GLY1", 8) == 0 && fread(&count, 8, 1, f) == 1 && count > 0 && count < 1000000) {
				keys.resize(count);
				entries.resize(count);
				if (fread(keys.ptr(), 8, count, f) != count || fread(entries.ptr(), sizeof(Entry), count, f) != count) {
					keys.clear();
				}
			}
			print_line(vformat("sts2_nx: %d glyphs ready in %s", keys.size(), path));
		}
	}

	// The font, the glyph, and everything else that decides what it looks like.
	// tools/make_glyphs.py computes the same number.
	template <typename F, typename S>
	uint64_t key(F *p_font, S *p_size, int p_range) {
		const uint32_t glyph = p_size->face->glyph->glyph_index;
		if (keys.is_empty() || p_font->embolden != 0.f || glyph > 0xffff) {
			return 0;
		}
		if (!p_font->sts2nx_hash) {
			p_font->sts2nx_hash = hash_murmur3_buffer(p_font->data_ptr, p_font->data_size);
		}
		uint32_t how = hash_murmur3_one_32((uint32_t)p_range, hash_murmur3_one_32((uint32_t)p_size->size.x));
		for (int i = 0; i < 4; i++) {
			how = hash_murmur3_one_32((uint32_t)(int32_t)(p_font->transform[i / 2][i % 2] * 65536), how);
		}
		return (uint64_t)p_font->sts2nx_hash << 32 | (hash_fmix32(how) & 0xffff) << 16 | glyph;
	}
	bool load(uint64_t p_key, int p_w, int p_h, Vector<uint8_t> &r_px) {
		if (keys.is_empty()) {
			return false;
		}
		uint32_t lo = 0, hi = keys.size();
		while (lo < hi) {
			const uint32_t mid = (lo + hi) / 2;
			if (keys[mid] < p_key) {
				lo = mid + 1;
			} else {
				hi = mid;
			}
		}
		if (lo == keys.size() || keys[lo] != p_key || entries[lo].w != p_w || entries[lo].h != p_h) {
			return false;
		}
		Vector<uint8_t> packed;
		packed.resize(entries[lo].size);
		{
			MutexLock guard(lock);
			if (fseek(f, (long)entries[lo].offset, SEEK_SET) != 0 || fread(packed.ptrw(), 1, packed.size(), f) != (size_t)packed.size()) {
				return false;
			}
		}
		r_px.resize(p_w * p_h * 4);
		return Compression::decompress(r_px.ptrw(), r_px.size(), packed.ptr(), packed.size(), Compression::MODE_ZSTD) == r_px.size();
	}
};

Sts2nxGlyphs &sts2nx_glyphs() {
	static Sts2nxGlyphs g;
	return g;
}
} // namespace
'''

IOS_ARGS = "drivers/apple_embedded/main_utilities.mm"
IOS_APP = "drivers/apple_embedded/app_delegate_service.mm"

IOS_SCENE = r'''
// sts2_nx: see tools/apply_engine_patches.py. The one scene gets the window and tells
// the app delegate what happens to it.
@interface GDTSts2Scene : UIResponder <UIWindowSceneDelegate>
@property(strong, nonatomic) UIWindow *window;
@end

@implementation GDTSts2Scene

- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)connectionOptions {
	if (![scene isKindOfClass:[UIWindowScene class]] || sts2nx_service == nil || sts2nx_service.window != nil) {
		return;
	}
	self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)scene];
	sts2nx_service.window = self.window;
	[sts2nx_service sts2nxOpen];
}

- (void)sceneWillResignActive:(UIScene *)scene {
	[sts2nx_service applicationWillResignActive:[UIApplication sharedApplication]];
}

- (void)sceneDidBecomeActive:(UIScene *)scene {
	[sts2nx_service applicationDidBecomeActive:[UIApplication sharedApplication]];
}

- (void)sceneDidEnterBackground:(UIScene *)scene {
	[sts2nx_service applicationDidEnterBackground:[UIApplication sharedApplication]];
}

- (void)sceneWillEnterForeground:(UIScene *)scene {
	[sts2nx_service applicationWillEnterForeground:[UIApplication sharedApplication]];
}

@end
'''

EDITS = [
    (
        IOS_ARGS,
        "int process_args(int p_argc, char **p_args, char **r_args) {\n",
        "// sts2_nx: from the app (ios/Shell.mm); see tools/apply_engine_patches.py.\n"
        "extern \"C\" int sts2_ios_arguments(int p_argc, char **r_args, int p_room);\n\n"
        "int process_args(int p_argc, char **p_args, char **r_args) {\n",
    ),
    (
        IOS_ARGS,
        "\tp_argc = add_cmdline(p_argc, r_args);\n\treturn p_argc;\n",
        "\tp_argc = add_cmdline(p_argc, r_args);\n"
        "\tp_argc = sts2_ios_arguments(p_argc, r_args, 63); // fargv[64] in apple_embedded_main()\n"
        "\tr_args[p_argc] = nullptr;\n"
        "\treturn p_argc;\n",
    ),
    (
        IOS_APP,
        "extern void apple_embedded_finish();\n",
        "extern void apple_embedded_finish();\n\n"
        "// sts2_nx: see tools/apply_engine_patches.py. The app (ios/Shell.mm) shows its own\n"
        "// page and returns true when it wants something first; it calls p_start once it has it.\n"
        "extern \"C\" bool sts2_ios_hold(UIWindow *p_window, void (^p_start)(void));\n"
        "static bool sts2nx_started = false;\n"
        "static GDTAppDelegateService *sts2nx_service = nil;\n\n"
        "@interface GDTAppDelegateService ()\n"
        "- (void)sts2nxOpen;\n"
        "@end\n",
    ),
    (
        IOS_APP,
        "\t// DummyViewController(Splash/LoadingViewController) -> setup -> GodotViewController\n\n",
        "\t// DummyViewController(Splash/LoadingViewController) -> setup -> GodotViewController\n\n"
        "\tsts2nx_service = self;\n"
        "\tif ([[NSBundle mainBundle] objectForInfoDictionaryKey:@\"UIApplicationSceneManifest\"]) {\n"
        "\t\treturn YES; // sts2_nx: the window comes with the scene, see GDTSts2Scene\n"
        "\t}\n\n",
    ),
    (
        IOS_APP,
        "#endif\n\n\tint err = apple_embedded_main(gargc, gargv);\n\n"
        "\tif (err != 0) {\n"
        "\t\t// bail, things did not go very well for us, should probably output a message on screen with our error code...\n"
        "\t\texit(0);\n"
        "\t\treturn NO;\n"
        "\t}\n",
        "#endif\n\n"
        "\t[self sts2nxOpen];\n"
        "\treturn YES;\n"
        "}\n\n"
        "- (void)sts2nxOpen {\n"
        "\tif (sts2_ios_hold(self.window, ^{\n"
        "\t\t\t[self sts2nxStart];\n"
        "\t\t})) {\n"
        "\t\treturn;\n"
        "\t}\n"
        "\t[self sts2nxStart];\n"
        "}\n\n"
        "- (void)sts2nxStart {\n"
        "\tif (sts2nx_started) {\n"
        "\t\treturn;\n"
        "\t}\n"
        "\tint err = apple_embedded_main(gargc, gargv);\n\n"
        "\tif (err != 0) {\n"
        "\t\t// bail, things did not go very well for us, should probably output a message on screen with our error code...\n"
        "\t\texit(0);\n"
        "\t\treturn;\n"
        "\t}\n",
    ),
    (
        IOS_APP,
        "\t[[AVAudioSession sharedInstance] setCategory:category withOptions:options error:nil];\n\n\treturn YES;\n}\n",
        "\t[[AVAudioSession sharedInstance] setCategory:category withOptions:options error:nil];\n\n"
        "\tsts2nx_started = true;\n"
        "\t// Started after the app became active: nothing else will say so.\n"
        "\tif ([UIApplication sharedApplication].applicationState == UIApplicationStateActive) {\n"
        "\t\tOS_AppleEmbedded::get_singleton()->on_focus_in();\n"
        "\t}\n"
        "}\n",
    ),
    (
        IOS_APP,
        "- (void)applicationDidReceiveMemoryWarning:(UIApplication *)application {\n\tif (OS::get_singleton()->get_main_loop()) {\n",
        "- (void)applicationDidReceiveMemoryWarning:(UIApplication *)application {\n\tif (sts2nx_started && OS::get_singleton()->get_main_loop()) {\n",
    ),
    (
        IOS_APP,
        "- (void)applicationWillTerminate:(UIApplication *)application {\n\tapple_embedded_finish();\n}\n",
        "- (void)applicationWillTerminate:(UIApplication *)application {\n\tif (sts2nx_started) {\n\t\tapple_embedded_finish();\n\t}\n}\n",
    ),
    (
        IOS_APP,
        "- (void)applicationWillResignActive:(UIApplication *)application {\n\tOS_AppleEmbedded::get_singleton()->on_focus_out();\n}\n",
        "- (void)applicationWillResignActive:(UIApplication *)application {\n\tif (sts2nx_started) {\n\t\tOS_AppleEmbedded::get_singleton()->on_focus_out();\n\t}\n}\n",
    ),
    (
        IOS_APP,
        "- (void)applicationDidBecomeActive:(UIApplication *)application {\n\tOS_AppleEmbedded::get_singleton()->on_focus_in();\n}\n",
        "- (void)applicationDidBecomeActive:(UIApplication *)application {\n\tif (sts2nx_started) {\n\t\tOS_AppleEmbedded::get_singleton()->on_focus_in();\n\t}\n}\n",
    ),
    (
        IOS_APP,
        "- (void)applicationDidEnterBackground:(UIApplication *)application {\n\tOS_AppleEmbedded::get_singleton()->on_enter_background();\n}\n",
        "- (void)applicationDidEnterBackground:(UIApplication *)application {\n\tif (sts2nx_started) {\n\t\tOS_AppleEmbedded::get_singleton()->on_enter_background();\n\t}\n}\n",
    ),
    (
        IOS_APP,
        "- (void)applicationWillEnterForeground:(UIApplication *)application {\n\tOS_AppleEmbedded::get_singleton()->on_exit_background();\n}\n",
        "- (void)applicationWillEnterForeground:(UIApplication *)application {\n\tif (sts2nx_started) {\n\t\tOS_AppleEmbedded::get_singleton()->on_exit_background();\n\t}\n}\n",
    ),
    (
        IOS_APP,
        "- (void)dealloc {\n\tself.window = nil;\n}\n\n@end\n",
        "- (void)dealloc {\n\tself.window = nil;\n}\n\n@end\n" + IOS_SCENE,
    ),
    (
        "platform/android/android_input_handler.cpp",
        "\t\tcase AMOTION_EVENT_ACTION_BUTTON_PRESS: {\n\t\t\t// Release any remaining touches or mouse event\n",
        "\t\tcase AMOTION_EVENT_ACTION_BUTTON_PRESS: {\n"
        "\t\t\tif (p_event_action == AMOTION_EVENT_ACTION_BUTTON_PRESS && mouse_event_info.valid) {\n"
        "\t\t\t\t// sts2_nx: another button, the ones that are down stay down.\n"
        "\t\t\t\tmouse_event_info.pos = p_event_pos;\n"
        "\t\t\t\t_parse_mouse_event_info(event_buttons_mask, true, false, p_double_click, p_source_mouse_relative);\n"
        "\t\t\t\tbreak;\n"
        "\t\t\t}\n"
        "\t\t\t// Release any remaining touches or mouse event\n",
    ),
    (
        "platform/android/android_input_handler.cpp",
        "\t\tcase AMOTION_EVENT_ACTION_BUTTON_RELEASE: {\n\t\t\t_release_mouse_event_info(p_source_mouse_relative);\n",
        "\t\tcase AMOTION_EVENT_ACTION_BUTTON_RELEASE: {\n"
        "\t\t\tif (p_event_action == AMOTION_EVENT_ACTION_BUTTON_RELEASE && !event_buttons_mask.is_empty()) {\n"
        "\t\t\t\t_parse_mouse_event_info(event_buttons_mask, false, false, false, p_source_mouse_relative); // sts2_nx\n"
        "\t\t\t\tbreak;\n"
        "\t\t\t}\n"
        "\t\t\t_release_mouse_event_info(p_source_mouse_relative);\n",
    ),
    (
        "core/error/error_macros.cpp",
        "\tis_printing_error = true;\n\n\tif (OS::get_singleton()) {\n\t\tOS::get_singleton()->print_error(p_function, p_file, p_line, p_error, p_message,",
        "\tis_printing_error = true;\n\n\tstatic const bool sts2nx_traces = getenv(\"STS2_TRACES\") != nullptr;\n"
        "\tif (OS::get_singleton()) {\n\t\tOS::get_singleton()->print_error(p_function, p_file, p_line, p_error, p_message,",
    ),
    (
        "main/main.cpp",
        "\tif (globals->setup(project_path, main_pack, upwards, editor) == OK) {\n",
        "\tif (globals->setup(project_path, main_pack, upwards, editor) == OK) {\n"
        "\t\tconst char *sts2nx_fonts = getenv(\"STS2_FONTS_PCK\");\n"
        "\t\tconst char *sts2nx_glyphs = getenv(\"STS2_GLYPHS\");\n"
        "\t\tif (sts2nx_fonts && sts2nx_glyphs && FileAccess::exists(sts2nx_fonts) && FileAccess::exists(sts2nx_glyphs)) {\n"
        "\t\t\tconst bool sts2nx_ok = packed_data->add_pack(sts2nx_fonts, true, 0) == OK;\n"
        "\t\t\tprint_line(vformat(\"sts2_nx: small fonts %s: %s\", sts2nx_fonts, sts2nx_ok ? \"loaded\" : \"FAILED, the shipped ones are used\"));\n"
        "\t\t}\n",
    ),
    (
        "core/error/error_macros.cpp",
        "(Logger::ErrorType)p_type, ScriptServer::capture_script_backtraces(false));\n\t} else {\n\t\t// Fallback if errors happen before OS init",
        "(Logger::ErrorType)p_type, sts2nx_traces ? ScriptServer::capture_script_backtraces(false) : Vector<Ref<ScriptBacktrace>>());\n\t} else {\n\t\t// Fallback if errors happen before OS init",
    ),
    (
        "servers/rendering/renderer_rd/renderer_canvas_render_rd.cpp",
        "\t\t// The invalidation callback will also take care of clearing rid_set_to_uniform_set cache.\n\t\trd->free(rid);\n",
        "\t\t// The invalidation callback will also take care of clearing rid_set_to_uniform_set cache.\n"
        "\t\t// A set goes away by itself when one of its textures does.\n"
        "\t\tif (rd->uniform_set_is_valid(rid)) {\n\t\t\trd->free(rid);\n\t\t}\n",
    ),
    (
        "modules/mono/mono_gd/gd_mono.cpp",
        # original
        f"{T}if (!DirAccess::exists(GodotSharpDirs::get_api_assemblies_dir())) {{\n"
        f"{T}{T}OS::get_singleton()->alert(vformat(RTR(\"Unable to find the .NET assemblies directory.\\nMake sure the '%s' directory exists and contains the .NET assemblies.\"), GodotSharpDirs::get_api_assemblies_dir()), RTR(\".NET assemblies not found\"));\n"
        f"{T}{T}ERR_FAIL_MSG(\".NET: Assemblies not found\");\n"
        f"{T}}}\n",
        # edited
        f"{T}if (!DirAccess::exists(GodotSharpDirs::get_api_assemblies_dir())) {{\n"
        f"#if defined(ANDROID_ENABLED) && !defined(TOOLS_ENABLED)\n"
        f"{T}{T}// sts2_nx: a NativeAOT game ships lib<assembly>.so and no assemblies directory.\n"
        f"{T}{T}void *aot_dll_handle = nullptr;\n"
        f"{T}{T}godot_plugins_initialize = try_load_native_aot_library(aot_dll_handle);\n"
        f"{T}{T}ERR_FAIL_NULL_MSG(godot_plugins_initialize, \".NET: Assemblies not found, and no NativeAOT library could be loaded\");\n"
        f"{T}{T}runtime_initialized = true;\n"
        f"{T}{T}print_verbose(\".NET: NativeAOT library loaded (no assemblies directory in the pack)\");\n"
        f"#else\n"
        f"{T}{T}OS::get_singleton()->alert(vformat(RTR(\"Unable to find the .NET assemblies directory.\\nMake sure the '%s' directory exists and contains the .NET assemblies.\"), GodotSharpDirs::get_api_assemblies_dir()), RTR(\".NET assemblies not found\"));\n"
        f"{T}{T}ERR_FAIL_MSG(\".NET: Assemblies not found\");\n"
        f"#endif\n"
        f"{T}}}\n",
    ),
    (
        "modules/mono/mono_gd/gd_mono.cpp",
        f"\n{T}if (load_hostfxr(hostfxr_dll_handle)) {{\n",
        f"\n{T}if (godot_plugins_initialize != nullptr) {{\n"
        f"{T}{T}// sts2_nx: already loaded as NativeAOT above; skip the runtime probes.\n"
        f"{T}}} else if (load_hostfxr(hostfxr_dll_handle)) {{\n",
    ),
    (
        PARTICLES,
        '#include "particles_storage.h"\n',
        '#include "particles_storage.h"\n\n#include "core/os/os.h"\n',
    ),
    (
        PARTICLES,
        "using namespace RendererRD;\n",
        "using namespace RendererRD;\n\n"
        "// sts2_nx: see tools/apply_engine_patches.py.\n"
        "static bool sts2nx_no_gpu_particles() {\n"
        f'{T}static const bool off = OS::get_singleton()->get_environment("STS2_GPU_PARTICLES") == "0";\n'
        f"{T}return off;\n"
        "}\n",
    ),
    (
        PARTICLES,
        f"{T}{T}for (int i = 0; i <= ParticlesShader::MAX_USERDATAS; i++) {{\n"
        f"{T}{T}{T}for (int j = 0; j < ParticlesShader::COPY_MODE_MAX; j++) {{\n",
        f"{T}{T}for (int i = 0; i <= ParticlesShader::MAX_USERDATAS && !sts2nx_no_gpu_particles(); i++) {{\n"
        f"{T}{T}{T}for (int j = 0; j < ParticlesShader::COPY_MODE_MAX; j++) {{\n",
    ),
    (
        PARTICLES,
        "void ParticlesStorage::update_particles() {\n"
        f"{T}if (!particle_update_list.first()) {{\n"
        f"{T}{T}return;\n"
        f"{T}}}\n",
        "void ParticlesStorage::update_particles() {\n"
        f"{T}if (!particle_update_list.first()) {{\n"
        f"{T}{T}return;\n"
        f"{T}}}\n\n"
        f"{T}if (sts2nx_no_gpu_particles()) {{\n"
        f"{T}{T}while (particle_update_list.first()) {{\n"
        f"{T}{T}{T}Particles *particles = particle_update_list.first()->self();\n"
        f"{T}{T}{T}particles->update_list.remove_from_list();\n"
        f"{T}{T}{T}particles->dirty = false;\n"
        f"{T}{T}}}\n"
        f"{T}{T}return;\n"
        f"{T}}}\n",
    ),
    (
        PARTICLES,
        f"{T}return !particles->emitting && particles->inactive;\n",
        f"{T}return sts2nx_no_gpu_particles() || (!particles->emitting && particles->inactive);\n",
    ),
    (
        PARTICLES,
        f"{T}uses_collision = false;\n\n{T}if (code.is_empty()) {{\n{T}{T}return; //just invalid, but no error\n{T}}}\n",
        f"{T}uses_collision = false;\n\n{T}if (code.is_empty()) {{\n{T}{T}return; //just invalid, but no error\n{T}}}\n\n"
        f"{T}if (sts2nx_no_gpu_particles() && particles_storage->particles_shader.default_shader_rd.is_valid()) {{\n"
        f"{T}{T}return; // everything after the built-in default shader\n"
        f"{T}}}\n",
    ),
    (
        PARTICLES,
        "bool ParticlesStorage::ParticleProcessMaterialData::update_parameters(const HashMap<StringName, Variant> &p_parameters, bool p_uniform_dirty, bool p_textures_dirty) {\n",
        "bool ParticlesStorage::ParticleProcessMaterialData::update_parameters(const HashMap<StringName, Variant> &p_parameters, bool p_uniform_dirty, bool p_textures_dirty) {\n"
        f"{T}if (shader_data->version.is_null()) {{\n"
        f"{T}{T}return false;\n"
        f"{T}}}\n",
    ),
    (
        TEXT_H,
        f"{T}struct FontAdvanced {{\n{T}{T}Mutex mutex;\n",
        f"{T}struct FontAdvanced {{\n{T}{T}Mutex mutex;\n{T}{T}uint32_t sts2nx_hash = 0; // of the font file\n",
    ),
    (
        TEXT,
        "_FORCE_INLINE_ void TextServerAdvanced::_font_clear_cache(FontAdvanced *p_font_data) {\n",
        "_FORCE_INLINE_ void TextServerAdvanced::_font_clear_cache(FontAdvanced *p_font_data) {\n"
        f"{T}p_font_data->sts2nx_hash = 0;\n",
    ),
    (
        TEXT,
        "_FORCE_INLINE_ TextServerAdvanced::FontGlyph TextServerAdvanced::rasterize_msdf(",
        GLYPHS + "_FORCE_INLINE_ TextServerAdvanced::FontGlyph TextServerAdvanced::rasterize_msdf(",
    ),
    (
        TEXT,
        f"{T}{T}edgeColoringSimple(shape, 3.0); // Max. angle.\n",
        f"{T}{T}const uint64_t glyph_key = sts2nx_glyphs().key(p_font_data, p_data, p_pixel_range);\n"
        f"{T}{T}Vector<uint8_t> px;\n"
        f"{T}{T}if (sts2nx_glyphs().load(glyph_key, w, h, px)) {{\n"
        f"{T}{T}{T}uint8_t *to = tex.image->ptrw();\n"
        f"{T}{T}{T}for (int i = 0; i < h; i++) {{\n"
        f"{T}{T}{T}{T}memcpy(to + ((i + tex_pos.y + p_rect_margin * 2) * tex.texture_w + tex_pos.x + p_rect_margin * 2) * 4, px.ptr() + i * w * 4, w * 4);\n"
        f"{T}{T}{T}}}\n"
        f"{T}{T}}} else {{\n"
        f"{T}{T}edgeColoringSimple(shape, 3.0); // Max. angle.\n",
    ),
    (
        TEXT,
        f"{T}{T}{T}{T}{T}wr[ofs + 3] = (uint8_t)(CLAMP(image(j, i)[3] * 256.f, 0.f, 255.f));\n"
        f"{T}{T}{T}{T}}}\n{T}{T}{T}}}\n{T}{T}}}\n",
        f"{T}{T}{T}{T}{T}wr[ofs + 3] = (uint8_t)(CLAMP(image(j, i)[3] * 256.f, 0.f, 255.f));\n"
        f"{T}{T}{T}{T}}}\n{T}{T}{T}}}\n"
        f"{T}{T}}}\n{T}{T}}}\n",
    ),
]


def main():
    root = Path(sys.argv[1])
    for rel, old, new in EDITS:
        path = root / rel
        text = path.read_text(encoding="utf-8")
        if text.count(new) == 1:  # checked first: some edits contain their original
            print(f"   [OK] already applied: {rel}")
            continue
        n = text.count(old)
        if n != 1:
            sys.exit(f"{rel}: expected the original snippet exactly once, found {n} -- "
                     "a different Godot version? Re-check this edit by hand.")
        path.write_text(text.replace(old, new), encoding="utf-8", newline="\n")
        print(f"   [OK] patched: {rel}")


if __name__ == "__main__":
    main()
