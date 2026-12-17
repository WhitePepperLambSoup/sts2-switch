// AndroidPatches.cs -- the few things the app in android/ wants from the game.
//
// MIT license; see LICENSE.

#if HAVE_GODOTSHARP
using System;
using Godot;

namespace STS2Switch.Patches;

[SwitchPatches(Note = "Android: the whole screen, and when loading is over")]
public static class AndroidPatches
{
    private const string Saves = "MegaCrit.Sts2.Core.Saves.SaveManager";

    private static bool _newPlayer, _toldApp;

    // 16:9 unless the player chooses otherwise, which leaves a fifth of a phone's screen
    // black. "Auto" is the game's own setting for such screens, so a new player starts
    // with that; it stays in the settings menu, and a saved choice is never changed.
    [SwitchPrefix(Saves, "InitSettingsData")]
    public static void BeforeSettings() =>
        _newPlayer = OnAndroid.Yes && !FileAccess.FileExists("user://default/1/settings.save");

    [SwitchPostfix(Saves, "InitSettingsData")]
    public static void AfterSettings(object __instance)
    {
        if (!_newPlayer) return;
        _newPlayer = false;
        try { Reflect.Set(Reflect.Get(__instance, "SettingsSave")!, "AspectRatioSetting", "Auto"); }
        catch (Exception ex) { SwitchLog.Error("Android: the aspect ratio: " + ex.Message); }
    }

    // GameActivity shows "Loading..." until now.
    [SwitchPostfix("MegaCrit.Sts2.Core.Nodes.Screens.MainMenu.NMainMenu", "_Ready")]
    public static void MainMenu()
    {
        if (!OnAndroid.Yes || _toldApp) return;
        _toldApp = true;
        if (Engine.HasSingleton("Sts2App")) Engine.GetSingleton("Sts2App").Call("loaded");
    }
}
#endif