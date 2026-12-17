// StartActivity.java -- gets the game data onto the phone once, then starts the game.
//
// MIT license; see LICENSE.
package io.github.sts2switch;

import static io.github.sts2switch.GameData.t;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;

public final class StartActivity extends Activity {
	private static final int PICK = 1;

	private TextView text;
	private Button button;
	private ProgressBar bar;
	private volatile boolean copying;

	@Override
	protected void onCreate(Bundle state) {
		super.onCreate(state);
		if (GameData.ready(this)) {
			play();
			return;
		}

		int dp = Math.round(getResources().getDisplayMetrics().density);
		LinearLayout page = new LinearLayout(this);
		page.setOrientation(LinearLayout.VERTICAL);
		page.setGravity(Gravity.CENTER);
		page.setPadding(48 * dp, 24 * dp, 48 * dp, 24 * dp);

		text = new TextView(this);
		text.setTextColor(Color.WHITE);
		text.setTextSize(18);
		text.setGravity(Gravity.CENTER);
		text.setLineSpacing(0, 1.25f);
		page.addView(text);

		bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
		bar.setMax(1000);
		bar.setVisibility(View.GONE);
		LinearLayout.LayoutParams wide = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
		wide.topMargin = 24 * dp;
		page.addView(bar, wide);

		button = new Button(this);
		button.setTextSize(18);
		button.setOnClickListener(v -> pick());
		LinearLayout.LayoutParams small = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
		small.topMargin = 24 * dp;
		page.addView(button, small);

		setContentView(page);
		ask(null);
	}

	@Override
	protected void onResume() {
		super.onResume();
		// Put there over USB while this page was open.
		if (!copying && !isFinishing() && GameData.ready(this)) play();
	}

	private void ask(String problem) {
		copying = false;
		getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
		bar.setVisibility(View.GONE);
		button.setVisibility(View.VISIBLE);
		button.setText(t("选择 sts2.pck", "Choose sts2.pck"));
		text.setText((problem == null ? "" : problem + "\n\n")
				+ t("第一次使用需要导入游戏数据 sts2.pck。\n先把这个文件传到手机上，再点下面的按钮找到它。只需要做一次。",
						"The game data, sts2.pck, has to be imported once.\nCopy the file to this phone, then find it with the button below."));
	}

	private void pick() {
		Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
		try {
			startActivityForResult(i, PICK);
		} catch (ActivityNotFoundException e) {
			ask(t("这台手机没有文件选择器。请用电脑把文件放到：\n", "This phone has no file picker. Put the file here from a PC:\n") + GameData.pack(this));
		}
	}

	@Override
	protected void onActivityResult(int request, int result, Intent data) {
		super.onActivityResult(request, result, data);
		if (request != PICK || result != RESULT_OK || data == null || data.getData() == null) return;
		copying = true;
		getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
		button.setVisibility(View.GONE);
		bar.setVisibility(View.VISIBLE);
		bar.setProgress(0);
		text.setText(t("正在导入，请不要退出……", "Importing, please keep this page open..."));
		Uri from = data.getData();
		new Thread(() -> {
			String problem = copy(from);
			runOnUiThread(() -> {
				if (problem != null) ask(problem);
				else play();
			});
		}, "import").start();
	}

	// Not what the picker shows: for a file that arrived a minute ago that can be the
	// size it had half way.
	private long sizeOf(Uri from) {
		try (ParcelFileDescriptor file = getContentResolver().openFileDescriptor(from, "r")) {
			return file != null ? file.getStatSize() : -1;
		} catch (IOException | RuntimeException e) {
			return -1;
		}
	}

	// null when the file is in place, or what went wrong.
	private String copy(Uri from) {
		File to = GameData.pack(this), part = new File(to.getPath() + ".part");
		long size = sizeOf(from), done = 0;
		if (size > 0 && size > part.getParentFile().getUsableSpace())
			return t("手机空间不够，还需要 ", "Not enough space, this needs ") + (size >> 20) + " MB";
		try (InputStream in = new BufferedInputStream(getContentResolver().openInputStream(from), 1 << 20)) {
			in.mark(16);
			if (!GameData.isPack(in)) return t("这个文件不是游戏数据，请选择 sts2.pck。", "That is not the game data. Please choose sts2.pck.");
			in.reset();
			byte[] block = new byte[1 << 20];
			try (FileOutputStream out = new FileOutputStream(part)) {
				for (int n; (n = in.read(block)) > 0; ) {
					out.write(block, 0, n);
					done += n;
					int promille = size > 0 ? (int) (done * 1000 / size) : 0;
					runOnUiThread(() -> bar.setProgress(promille));
				}
				out.getFD().sync();
			}
			if (!part.renameTo(to)) return t("保存失败，请重试。", "Could not save the file, please try again.");
			return GameData.ready(this) ? null : t("这个文件不完整，请重新传一次。", "This file is incomplete, please copy it to the phone again.");
		} catch (IOException | RuntimeException e) {
			return t("导入失败：", "Import failed: ") + e.getMessage();
		} finally {
			part.delete();
		}
	}

	private void play() {
		startActivity(new Intent(this, GameActivity.class));
		finish();
		overridePendingTransition(0, 0);
	}
}