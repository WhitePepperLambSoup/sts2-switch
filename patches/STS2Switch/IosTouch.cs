// IosTouch.cs -- one finger is the mouse, in the iOS app.
//
// The same rules as android/.../TouchMouse.java and touch_update() of source/nx_input.c,
// which explain them; TouchPatches.cs does the rest on every system. In short: the mouse
// goes where the finger lands, and the button follows a frame later, because the game
// ignores clicks on something that was not hovered first. A second finger is a right
// click. Godot's own mouse-from-touch is turned off: it presses at once.
//
// The touches are read from the main window's window_input signal, before anything else
// gets them; Step() runs once a frame and sends what it decides as mouse events, which
// the engine hands out in the next frame. STS2_TOUCH_MOUSE=1 turns this on elsewhere too,
// for tests with synthetic touches.
//
// MIT license; see LICENSE.

#if HAVE_GODOTSHARP
using System;
using System.Collections.Generic;
using Godot;

namespace STS2Switch.Patches;

[SwitchPatches(Note = "iOS: one finger is the mouse, a second one a right click")]
public static class IosTouch
{
    internal static readonly bool On = OnIos.Yes || System.Environment.GetEnvironmentVariable("STS2_TOUCH_MOUSE") == "1";

    private enum Phase { None, Landed, Held, Done }

    // One touch, from the first finger down to the last one up. A quick tap is over
    // before the next frame, and a second one may have begun.
    private sealed class Touch
    {
        public Vector2 At;
        public int Finger;
        public bool Gone, Second, Over;
    }

    private static readonly LinkedList<Touch> Touches = new();
    private static readonly HashSet<int> Down = new();
    private static bool _started, _padLast = true;
    private static Phase _phase = Phase.None;
    private static Vector2 _at, _sent;

    [SwitchPostfix("MegaCrit.Sts2.Core.Nodes.NGame", "_Ready")]
    public static void Start()
    {
        if (!On || _started || Engine.GetMainLoop() is not SceneTree tree) return;
        _started = true;
        Input.EmulateMouseFromTouch = false;
        tree.Root.WindowInput += Seen;
        tree.ProcessFrame += Step;
        SwitchLog.Info("IosTouch: touches are the mouse");
    }

    private static void Seen(InputEvent e)
    {
        Touch? last = Touches.Last?.Value;
        switch (e)
        {
            case InputEventScreenTouch t when t.Pressed:
                if (Down.Count == 0)
                {
                    if (last is not null) last.Gone = last.Over = true;
                    Touches.AddLast(new Touch { At = t.Position, Finger = t.Index });
                }
                else if (last is not null)
                {
                    last.Second = true;
                }
                Down.Add(t.Index);
                break;

            case InputEventScreenTouch t:
                Down.Remove(t.Index);
                if (last is null) break;
                if (t.Index == last.Finger && !last.Gone)
                {
                    last.At = t.Position;
                    last.Gone = true;
                }
                if (Down.Count == 0 || t.Canceled) last.Gone = last.Over = true;
                break;

            case InputEventScreenDrag d:
                if (last is not null && !last.Gone && d.Index == last.Finger) last.At = d.Position;
                break;

            case InputEventJoypadButton:
                _padLast = true;
                break;

            case InputEventJoypadMotion m when Mathf.Abs(m.AxisValue) > 0.5f:
                _padLast = true;
                break;
        }
    }

    private static void Step()
    {
        Touch? t = Touches.First?.Value;
        if (t is null) return;
        bool moved = Mathf.Abs(t.At.X - _at.X) > 0.5f || Mathf.Abs(t.At.Y - _at.Y) > 0.5f;
        _at = t.At;

        switch (_phase)
        {
            case Phase.None:
                if (_padLast)
                {
                    // From pad to mouse: a button tells the game, a motion alone does not.
                    _padLast = false;
                    Button(MouseButton.Xbutton1, true, MouseButtonMask.MbXbutton1);
                    Button(MouseButton.Xbutton1, false, 0);
                }
                Motion(0);
                _phase = Phase.Landed;
                break;

            case Phase.Landed:
                if (moved) Motion(0);
                Button(MouseButton.Left, true, MouseButtonMask.Left);
                _phase = Phase.Held;
                break;

            case Phase.Held:
                if (t.Second)
                {
                    // The left button stays down until the fingers are gone: releasing it
                    // now would play a dragged card before the right button cancels it.
                    Button(MouseButton.Right, true, MouseButtonMask.Left | MouseButtonMask.Right);
                    Button(MouseButton.Right, false, MouseButtonMask.Left);
                    _phase = Phase.Done;
                }
                else if (t.Gone)
                {
                    if (moved) Motion(MouseButtonMask.Left);
                    End();
                }
                else if (moved)
                {
                    Motion(MouseButtonMask.Left);
                }
                break;

            case Phase.Done:
                if (t.Over) End();
                break;
        }
    }

    private static void End()
    {
        Button(MouseButton.Left, false, 0);
        _phase = Phase.None;
        Touches.RemoveFirst();
    }

    private static void Motion(MouseButtonMask buttons)
    {
        using var e = new InputEventMouseMotion
        {
            Position = _at,
            GlobalPosition = _at,
            Relative = _at - _sent,
            ScreenRelative = _at - _sent,
            ButtonMask = buttons,
        };
        _sent = _at;
        Input.ParseInputEvent(e);
    }

    private static void Button(MouseButton button, bool pressed, MouseButtonMask buttons)
    {
        using var e = new InputEventMouseButton
        {
            Position = _at,
            GlobalPosition = _at,
            ButtonIndex = button,
            Pressed = pressed,
            ButtonMask = buttons,
        };
        _sent = _at;
        Input.ParseInputEvent(e);
    }
}
#endif
