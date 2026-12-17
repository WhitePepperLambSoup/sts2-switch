// GameData.java -- the player's own copy of the game's data, sts2.pck.
//
// It is not in the .apk. It lives in Android/data/<package>/files, where a PC can put it
// over USB, or StartActivity copies it there from wherever it was downloaded to.
//
// MIT license; see LICENSE.
package io.github.sts2switch;

import android.content.Context;

import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Locale;

final class GameData {
	private static final int MAGIC = 'G' | 'D' << 8 | 'P' << 16 | 'C' << 24;
	private static final long SMALLEST = 500L << 20;

	static File folder(Context c) {
		File f = c.getExternalFilesDir(null);
		return f != null ? f : c.getFilesDir();    // without shared storage: inside the app
	}

	static File pack(Context c) {
		return new File(folder(c), "sts2.pck");
	}

	// All there? The list of its files is the last thing in a pack, so a copy that was
	// cut short has none, or not all of it.
	static boolean ready(Context c) {
		File f = pack(c);
		if (f.length() < SMALLEST) return false;
		try (FileInputStream file = new FileInputStream(f)) {
			ByteBuffer head = ByteBuffer.allocate(40).order(ByteOrder.LITTLE_ENDIAN);
			new DataInputStream(file).readFully(head.array());
			if (head.getInt(0) != MAGIC || head.getInt(4) < 3) return false;
			file.getChannel().position(head.getLong(32));

			DataInputStream list = new DataInputStream(new BufferedInputStream(file, 1 << 16));
			byte[] name = new byte[4096];
			for (int files = Integer.reverseBytes(list.readInt()); files > 0; files--) {
				int length = Integer.reverseBytes(list.readInt());
				if (length < 0 || length > name.length) return false;
				list.readFully(name, 0, length);
				list.readFully(name, 0, 8 + 8 + 16 + 4);    // where, how long, MD5, flags
			}
			return true;
		} catch (IOException | RuntimeException e) {
			return false;
		}
	}

	static boolean isPack(InputStream in) throws IOException {
		return Integer.reverseBytes(new DataInputStream(in).readInt()) == MAGIC;
	}

	static String t(String zh, String en) {
		return Locale.getDefault().getLanguage().equals("zh") ? zh : en;
	}

	private GameData() {}
}