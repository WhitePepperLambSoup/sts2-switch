// GameActivity.java -- runs the game: the same engine, the same libsts2.so and the same
// FMOD and Spine as on the Switch, with Android where source/ is on the console.
//
// MIT license; see LICENSE.
package io.github.sts2switch;

import static io.github.sts2switch.GameData.t;

import android.content.pm.PackageManager;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.util.Log;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import androidx.activity.EdgeToEdge;

import org.fmod.FMOD;
import org.godotengine.godot.Godot;
import org.godotengine.godot.GodotActivity;
import org.godotengine.godot.plugin.GodotPlugin;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

public final class GameActivity extends GodotActivity {
	private static final String TAG = "sts2";

	private TouchMouse touch;
	private LocalNetwork network;
	private View loading;

	@Override
	public void onCreate(Bundle state) {
		File data = GameData.folder(this);
		environment();
		try {
			// The engine reads this one from beside the data.
			copyAsset("override.cfg", new File(data, "override.cfg"));
		} catch (IOException e) {
			Log.e(TAG, "override.cfg", e);
		}
		unpackShaders(new File(getFilesDir(), "shader_cache"));

		// FMOD's Java half wants to be there before the engine loads its extension.
		System.loadLibrary("fmod");
		System.loadLibrary("fmodstudio");
		FMOD.init(this);

		List<String> arguments = new ArrayList<>(Arrays.asList(
				"--fullscreen",
				"--rendering-method", "mobile",
				"--rendering-driver", "vulkan",
				"--log-file", new File(data, "godot.log").getPath(),
				"--main-pack", GameData.pack(this).getPath()));
		try {
			// For testing: more of them, one a line.
			File more = new File(data, "arguments.txt");
			if (more.exists()) arguments.addAll(Files.readAllLines(more.toPath()));
		} catch (IOException e) {
			Log.e(TAG, "arguments.txt", e);
		}
		getIntent().putExtra("command_line_params", arguments.toArray(new String[0]));
		network = new LocalNetwork(this);

		// Never a saved state: the engine cannot be recreated inside a running process.
		EdgeToEdge.enable(this);
		super.onCreate(null);
		showLoading();
	}

	// The engine asks either of the two.
	@Override
	public File getFilesDir() {
		return ((App) getApplication()).saves(super.getFilesDir());
	}

	// What source/main.c and source/nativeaot_shim.c set on the console, as far as it
	// is about the game and not about the console.
	private void environment() {
		set("STS2_ANDROID", "1");
		set("STS2_GPU_PARTICLES", "1");
		set("HOME", getFilesDir().getPath());
		set("TMPDIR", getCacheDir().getPath());

		set("DOTNET_gcServer", "0");
		set("DOTNET_gcConcurrent", "0");
		set("DOTNET_GCgen0size", "4000000");
		// Without a limit the collector reserves 256 GB of addresses, which phones with
		// small address spaces refuse. The game itself stays below 400 MB.
		set("DOTNET_GCHeapHardLimit", "40000000");
		set("DOTNET_SYSTEM_GLOBALIZATION_INVARIANT", "1");
		set("DOTNET_SYSTEM_GLOBALIZATION_PREDEFINED_CULTURES_ONLY", "0");
		set("DOTNET_SYSTEM_TIMEZONE_INVARIANT", "1");

		// For LanPatches.cs: what others on the network see, and a number that differs
		// from phone to phone.
		String name = Settings.Global.getString(getContentResolver(), "device_name");
		set("STS2_PLAYER_NAME", name != null && !name.trim().isEmpty() ? name : Build.MODEL);
		String id = Settings.Secure.getString(getContentResolver(), Settings.Secure.ANDROID_ID);
		long hash = 1469598103934665603L;
		for (byte b : ("sts2" + id).getBytes()) hash = (hash ^ b) * 1099511628211L;
		set("STS2_DEVICE", Long.toString(hash >>> 1));
	}

	// src/main/c/env.c. Not android.system.Os.setenv(): where an x86 device translates
	// this app's ARM code, as emulators on a PC do, that code has an environment of its own.
	private static native void set(String name, String value);

	static {
		System.loadLibrary("sts2env");
	}

	private void copyAsset(String name, File to) throws IOException {
		try (InputStream in = getAssets().open(name); OutputStream out = new FileOutputStream(to)) {
			byte[] block = new byte[8192];
			for (int n; (n = in.read(block)) > 0; ) out.write(block, 0, n);
		}
	}

	// Where the engine looks for shaders that it has compiled before. Without these the
	// first card of every kind stops the game while its effects are compiled.
	private void unpackShaders(File to) {
		File done = new File(to, "unpacked");
		try (ZipInputStream zip = new ZipInputStream(getAssets().open("shaders.zip"))) {
			if (done.lastModified() > getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime) return;
			byte[] block = new byte[1 << 16];
			for (ZipEntry e; (e = zip.getNextEntry()) != null; ) {
				File f = new File(to, e.getName());
				if (e.isDirectory() || f.exists()) continue;
				Files.createDirectories(f.getParentFile().toPath());
				File part = new File(f.getPath() + ".part");
				try (OutputStream out = new FileOutputStream(part)) {
					for (int n; (n = zip.read(block)) > 0; ) out.write(block, 0, n);
				}
				Files.move(part.toPath(), f.toPath());
			}
			Files.createDirectories(to.toPath());
			Files.write(done.toPath(), new byte[1]);
		} catch (IOException | PackageManager.NameNotFoundException | RuntimeException e) {
			Log.e(TAG, "shaders.zip", e);    // slower, not broken
		}
	}

	// ---- while the engine starts --------------------------------------------

	private void showLoading() {
		LinearLayout page = new LinearLayout(this);
		page.setOrientation(LinearLayout.VERTICAL);
		page.setGravity(Gravity.CENTER);
		page.addView(new ProgressBar(this));
		TextView text = new TextView(this);
		text.setText(t("正在加载……", "Loading..."));
		text.setTextColor(Color.LTGRAY);
		text.setTextSize(16);
		text.setGravity(Gravity.CENTER);
		page.addView(text);
		addContentView(page, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
		loading = page;
	}

	void hideLoading() {
		runOnUiThread(() -> {
			if (loading != null) loading.setVisibility(View.GONE);
			loading = null;
		});
	}

	// The bars go away again after a swipe, a dialog or another app.
	private void useWholeScreen() {
		if (getGodot() == null) return;
		getGodot().enableImmersiveMode(true, true);
		getGodot().enableEdgeToEdge(getGodot().isInEdgeToEdgeMode(), true);
	}

	@Override
	public void onResume() {
		super.onResume();
		useWholeScreen();
	}

	@Override
	public void onWindowFocusChanged(boolean focused) {
		super.onWindowFocusChanged(focused);
		if (focused) useWholeScreen();
	}

	@Override
	public void onGodotMainLoopStarted() {
		super.onGodotMainLoopStarted();
		runOnUiThread(this::useWholeScreen);
	}

	@Override
	public Set<GodotPlugin> getHostPlugins(Godot engine) {
		touch = new TouchMouse(engine, this);
		return Collections.singleton(touch);
	}

	// ---- input --------------------------------------------------------------

	@Override
	public boolean dispatchTouchEvent(MotionEvent e) {
		// A mouse and a stylus already behave like the PC's mouse.
		if (touch != null && e.isFromSource(InputDevice.SOURCE_TOUCHSCREEN) && e.getToolType(0) == MotionEvent.TOOL_TYPE_FINGER) {
			touch.onTouch(e);
			return true;
		}
		return super.dispatchTouchEvent(e);
	}

	@Override
	public boolean dispatchGenericMotionEvent(MotionEvent e) {
		if (touch != null && e.isFromSource(InputDevice.SOURCE_JOYSTICK)) touch.notePad();
		return super.dispatchGenericMotionEvent(e);
	}

	// Back is Escape: it closes what is open, or opens the pause menu. The engine's own
	// answer is to quit, so it must not see this key. On a controller it is a button.
	@Override
	public boolean dispatchKeyEvent(KeyEvent e) {
		boolean pad = e.isFromSource(InputDevice.SOURCE_GAMEPAD);
		if (e.getKeyCode() == KeyEvent.KEYCODE_BACK && !pad) {
			if (e.getAction() == KeyEvent.ACTION_UP && !e.isCanceled()) onBackPressed();
			return true;
		}
		if (touch != null && (pad || KeyEvent.isGamepadButton(e.getKeyCode()))) touch.notePad();
		return super.dispatchKeyEvent(e);
	}

	@Override
	public void onBackPressed() {
		if (getGodot() == null || getGodot().getRenderView() == null) return;
		for (int action : new int[] { KeyEvent.ACTION_DOWN, KeyEvent.ACTION_UP }) {
			KeyEvent e = new KeyEvent(action, KeyEvent.KEYCODE_ESCAPE);
			if (action == KeyEvent.ACTION_DOWN) getGodot().getRenderView().getInputHandler().onKeyDown(e.getKeyCode(), e);
			else getGodot().getRenderView().getInputHandler().onKeyUp(e.getKeyCode(), e);
		}
	}

	@Override
	protected void onStart() {
		super.onStart();
		network.open();
	}

	@Override
	protected void onStop() {
		network.close();
		super.onStop();
	}

	@Override
	public void onDestroy() {
		super.onDestroy();
		FMOD.close();
	}
}