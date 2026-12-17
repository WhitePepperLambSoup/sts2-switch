// TouchMouse.java -- one finger is the mouse.
//
// touch_update() of source/nx_input.c, which explains the rules; patches/STS2Switch/
// TouchPatches.cs does the rest in both versions. In short: the mouse goes where the
// finger lands, and the button follows a frame later, because the game ignores clicks on
// something that was not hovered first. A second finger is a right click.
//
// step() runs once per frame of the engine, on the engine's thread; onTouch() on the
// thread of the window.
//
// MIT license; see LICENSE.
package io.github.sts2switch;

import android.view.MotionEvent;

import org.godotengine.godot.Godot;
import org.godotengine.godot.GodotLib;
import org.godotengine.godot.plugin.GodotPlugin;
import org.godotengine.godot.plugin.UsedByGodot;

import java.util.ArrayDeque;

public final class TouchMouse extends GodotPlugin {
	private static final int DOWN = 0, UP = 1, MOVE = 2, HOVER_MOVE = 7, BUTTON_PRESS = 11, BUTTON_RELEASE = 12;
	private static final int LEFT = 1, RIGHT = 2, SIDE = 8;

	private enum Phase { NONE, LANDED, HELD, DONE }

	// One touch, from the first finger down to the last one up. A quick tap is over
	// before the engine's next frame, and a second one may have begun.
	private static final class Touch {
		float x, y;
		int finger;
		boolean gone, second, over;
	}

	private final GameActivity activity;
	private final ArrayDeque<Touch> touches = new ArrayDeque<>();
	private volatile boolean padLast = true;

	private Phase phase = Phase.NONE;
	private float x, y;

	TouchMouse(Godot engine, GameActivity activity) {
		super(engine);
		this.activity = activity;
	}

	@Override
	public String getPluginName() {
		return "Sts2App";
	}

	// Called by AndroidPatches.cs.
	@UsedByGodot
	public void loaded() {
		activity.hideLoading();
	}

	void notePad() {
		padLast = true;
	}

	void onTouch(MotionEvent e) {
		synchronized (touches) {
			Touch t = touches.peekLast();
			switch (e.getActionMasked()) {
				case MotionEvent.ACTION_DOWN:
					if (t != null) t.gone = t.over = true;
					t = new Touch();
					t.finger = e.getPointerId(0);
					t.x = e.getX();
					t.y = e.getY();
					touches.add(t);
					break;
				case MotionEvent.ACTION_POINTER_DOWN:
					if (t != null) t.second = true;
					break;
				case MotionEvent.ACTION_MOVE:
					if (t != null && !t.gone) follow(t, e);
					break;
				case MotionEvent.ACTION_POINTER_UP:
					if (t != null && e.getPointerId(e.getActionIndex()) == t.finger) {
						follow(t, e);
						t.gone = true;
					}
					break;
				case MotionEvent.ACTION_UP:
					if (t != null && !t.gone) follow(t, e);
					// fall through
				case MotionEvent.ACTION_CANCEL:
					if (t != null) t.gone = t.over = true;
					break;
			}
		}
	}

	private static void follow(Touch t, MotionEvent e) {
		int i = e.findPointerIndex(t.finger);
		if (i < 0) return;
		t.x = e.getX(i);
		t.y = e.getY(i);
	}

	@Override
	public void onVkDrawFrame() {
		step();
	}

	private void step() {
		float tx, ty;
		boolean gone, second, over;
		synchronized (touches) {
			Touch t = touches.peekFirst();
			if (t == null) return;
			tx = t.x;
			ty = t.y;
			gone = t.gone;
			second = t.second;
			over = t.over;
		}
		boolean moved = Math.abs(tx - x) > 0.5f || Math.abs(ty - y) > 0.5f;
		x = tx;
		y = ty;

		switch (phase) {
			case NONE:
				if (padLast) {
					padLast = false;
					send(DOWN, SIDE);
					send(UP, 0);
				}
				send(HOVER_MOVE, 0);
				phase = Phase.LANDED;
				break;

			case LANDED:
				if (moved) send(HOVER_MOVE, 0);
				send(DOWN, LEFT);
				phase = Phase.HELD;
				break;

			case HELD:
				if (second) {
					// The left button stays down until the fingers are gone: releasing it
					// now would play a dragged card before the right button cancels it.
					send(BUTTON_PRESS, LEFT | RIGHT);
					send(BUTTON_RELEASE, LEFT);
					phase = Phase.DONE;
				} else if (gone) {
					if (moved) send(MOVE, LEFT);
					end();
				} else if (moved) {
					send(MOVE, LEFT);
				}
				break;

			case DONE:
				if (over) end();
				break;
		}
	}

	private void end() {
		send(UP, 0);
		phase = Phase.NONE;
		synchronized (touches) {
			touches.pollFirst();
		}
	}

	private void send(int event, int buttons) {
		GodotLib.dispatchMouseEvent(event, buttons, x, y, 0, 0, false, false, 1, 0, 0);
	}
}