// TouchPatches.cs -- what a finger needs that a mouse does not.
//
// source/nx_input.c turns the touchscreen into the mouse: finger down = hover, then
// left button. With a mouse you look at a card by pointing at it and take it by
// clicking; a finger can only touch. So, for cards:
//
//   tap            takes the card (hand: it stays up; then tap the target, or anywhere
//                  above the hand for a card without one)
//   hold still     shows it large with its tooltips, and does nothing on release
//   drag           takes a hand card along; release over the target plays it
//   tap the hand   puts a card that was taken back, and so does dragging it back.
//                  On the PC that is the right mouse button, here also a second finger.
//
// Lists scroll when they are dragged, but on the PC only where there is nothing in
// them: every card and button kept the drag for itself. Here a drag that starts on one
// moves the list, and letting go after a drag is not a click.
//
// A mouse, if there ever is one, can live with the same rules.

#if HAVE_GODOTSHARP
using System;
using Godot;

namespace STS2Switch.Patches;

[SwitchPatches(Note = "Touch: read cards by holding, put cards back by tapping the hand")]
public static class TouchPatches
{
    private const ulong ReadMs = 350;         // a longer touch only looks
    private const float DragStart = 24f;      // in game pixels: 16 are 1 mm on a Switch Lite
    private const float ListDrag = 32f;
    private const float DragBack = 40f;

    private static GodotObject? _waiting;     // hand card under a finger that has not moved
    private static InputEvent? _press;
    private static Vector2 _pressAt;
    private static ulong _pressTime;
    private static bool _take;

    private static Vector2 _takenAt;

    private static bool IsLeft(InputEvent? e, bool pressed) =>
        e is InputEventMouseButton { ButtonIndex: MouseButton.Left } b && b.Pressed == pressed;

    // ---- cards in the hand ------------------------------------------------

    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.Cards.Holders.NHandCardHolder", "OnMousePressed")]
    public static bool HandPressed(object __instance, InputEvent __arg0)
    {
        if (_take || !IsLeft(__arg0, true)) return true;
        _waiting = (GodotObject)__instance;
        _press = __arg0;
        _pressAt = ((InputEventMouse)__arg0).GlobalPosition;
        _pressTime = Time.GetTicksMsec();
        return false;
    }

    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.Cards.Holders.NHandCardHolder", "OnMouseReleased")]
    public static void HandReleased(object __instance, InputEvent __arg0)
    {
        if (_waiting is null || !IsLeft(__arg0, false)) return;
        if (ReferenceEquals(_waiting, __instance) && Time.GetTicksMsec() - _pressTime < ReadMs)
            Take();
        _waiting = null;
        _press = null;
    }

    // The control that was pressed gets every motion until the button is up.
    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.GodotExtensions.NClickableControl", "_GuiInput")]
    public static void Moved(object __instance, InputEvent __arg0)
    {
        if (_waiting is null && _listButton is null) return;
        if (__arg0 is not InputEventMouseMotion m) return;
        if (_waiting is not null && m.GlobalPosition.DistanceTo(_pressAt) > DragStart)
            Take();
        if (_listButton is not null && ReferenceEquals(_listButton, __instance) && m.GlobalPosition.DistanceTo(_listPressAt) > ListDrag)
        {
            _listButton.Set("_isPressed", false);
            _listButton = null;
        }
    }

    private static void Take()
    {
        var holder = _waiting;
        var press = _press;
        _waiting = null;
        _press = null;
        if (holder is null || press is null || !GodotObject.IsInstanceValid(holder)) return;
        _take = true;
        try { holder.Call("OnMousePressed", press); }
        finally { _take = false; }
    }

    // ---- cards on a screen (rewards, deck, shop ...) ------------------------

    private static ulong _cardPressTime;
    private static Vector2 _cardPressAt;

    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.Cards.Holders.NCardHolder", "OnMousePressed")]
    public static void CardPressed(InputEvent __arg0)
    {
        if (!IsLeft(__arg0, true)) return;
        _cardPressTime = Time.GetTicksMsec();
        _cardPressAt = ((InputEventMouse)__arg0).GlobalPosition;
    }

    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.Cards.Holders.NCardHolder", "OnMouseReleased")]
    public static bool CardReleased(object __instance, InputEvent __arg0)
    {
        if (!IsLeft(__arg0, false)) return true;
        if (Time.GetTicksMsec() - _cardPressTime < ReadMs
            && ((InputEventMouse)__arg0).GlobalPosition.DistanceTo(_cardPressAt) <= ListDrag) return true;
        ((GodotObject)__instance).Set("_currentPressedAction", default);
        return false;
    }

    // ---- things in a list ---------------------------------------------------

    private static GodotObject? _listButton;  // button in a list under the finger
    private static Vector2 _listPressAt;

    private static bool Is(object node, string name)
    {
        for (Type? t = node.GetType(); t is not null && t != typeof(Node); t = t.BaseType)
            if (t.Name == name) return true;
        return false;
    }

    // Comes before the controls get the same event. Only the controls between the
    // finger and the list change, when they are touched for the first time: they still
    // get everything, and now the list does too.
    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.CommonUi.NControllerManager", "_Input")]
    public static void BeforeControls(object __instance, InputEvent __arg0)
    {
        if (!IsLeft(__arg0, true)) return;
        _listButton = null;
        if (((Node)__instance).GetViewport()?.GuiGetHoveredControl() is not { } touched) return;

        Node? list = touched;
        while (list is not null && !Is(list, "NScrollableContainer") && !Is(list, "NCardGrid") && !Is(list, "NSlotsContainer"))
        {
            // These use a drag themselves.
            if (list is Godot.Range or LineEdit or TextEdit || Is(list, "NDropdownContainer")) return;
            list = list.GetParent();
        }
        if (list is null) return;

        _listPressAt = ((InputEventMouse)__arg0).Position;
        for (Node n = touched; n != list; n = n.GetParent())
        {
            if (n is not Control c) continue;
            if (c.MouseFilter == Control.MouseFilterEnum.Stop) c.MouseFilter = Control.MouseFilterEnum.Pass;
            if (_listButton is null && Is(n, "NClickableControl")) _listButton = n;
        }
    }

    // The game repeats the mouse position for a screen that has just opened, but in its
    // own 1920x1080 coordinates where the window's belong. The mouse jumped away
    // unless the window happened to be that size, and whatever was there lit up.
    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.CommonUi.NControllerManager", "OnScreenContextChanged")]
    public static bool ScreenChanged(object __instance)
    {
        var manager = (Node)__instance;
        if (manager.Get("IsUsingDirectionalNavigation").AsBool() || manager.GetViewport() is not { } view) return true;
        Vector2 at = view.GetFinalTransform() * view.GetMousePosition();
        using var motion = new InputEventMouseMotion { Position = at, GlobalPosition = at };
        Input.ParseInputEvent(motion);
        return false;
    }

    // ---- a card that was taken ----------------------------------------------

    [SwitchPostfix("MegaCrit.Sts2.Core.Nodes.Combat.NMouseCardPlay", "Start")]
    public static void Taken(object __instance)
    {
        _takenAt = ((Node)__instance).GetViewport()?.GetMousePosition() ?? Vector2.Zero;
    }

    [SwitchPostfix("MegaCrit.Sts2.Core.Nodes.Combat.NMouseCardPlay", "_Input")]
    public static void PutBack(object __instance, InputEvent __arg0)
    {
        bool down = IsLeft(__arg0, true);
        if (!down && !IsLeft(__arg0, false)) return;

        var play = (Node)__instance;
        if (play.IsQueuedForDeletion() || play.GetViewport() is not { } view) return;
        if (play.Call("IsCardInPlayZone").AsBool()) return;
        if (!down && view.GetMousePosition().DistanceTo(_takenAt) < DragBack) return;

        play.Call("CancelPlayCard");
        if (down) view.SetInputAsHandled();
    }
}
#endif