// App.java -- saves where the player can reach them.
//
// The engine keeps user:// in getFilesDir(), and normally nobody but the app can look
// into that. Here it is Android/data/<package>/files/save, so a PC can copy saves over
// USB, also from and to the Switch, where the same files are in sts2_nx/save.
//
// MIT license; see LICENSE.
package io.github.sts2switch;

import android.app.Application;

import java.io.File;

public final class App extends Application {
	@Override
	public File getFilesDir() {
		return saves(super.getFilesDir());
	}

	File saves(File internal) {
		File outside = getExternalFilesDir(null);
		if (outside == null) return internal;
		File f = new File(outside, "save");
		return f.isDirectory() || f.mkdirs() ? f : internal;
	}
}