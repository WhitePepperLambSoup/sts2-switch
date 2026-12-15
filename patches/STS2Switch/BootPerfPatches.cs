// BootPerfPatches.cs -- work at startup that gives the same result without being done.
//
// Profiled in tools/armhost, with the run-6 console log for scale: the step from
// "engine up" to "game running" took 17 s, 43 % of it in the first patch's target;
// creating the main menu took another 8 s, 37 % of it in the second one's.

using System;
using System.Collections.Generic;
using System.Reflection;

namespace STS2Switch.Patches;

[SwitchPatches(Note = "Startup: no reflection over every model type, no screens nobody opened")]
[SwitchPropertyOwners("MegaCrit.Sts2.Core.Saves.Runs.SavedPropertyAttribute",
        "MegaCrit.Sts2.Core.Models.RelicModel",
        "MegaCrit.Sts2.Core.Models.Cards.Dowsing",
        "MegaCrit.Sts2.Core.Models.Cards.GeneticAlgorithm",
        "MegaCrit.Sts2.Core.Models.Cards.Guilty",
        "MegaCrit.Sts2.Core.Models.Cards.MadScience",
        "MegaCrit.Sts2.Core.Models.Cards.ShowOff",
        "MegaCrit.Sts2.Core.Models.Cards.SpoilsMap",
        "MegaCrit.Sts2.Core.Models.Cards.TheScythe",
        "MegaCrit.Sts2.Core.Models.Modifiers.CharacterCards",
        "MegaCrit.Sts2.Core.Models.Relics.ArchaicTooth",
        "MegaCrit.Sts2.Core.Models.Relics.BathRobes",
        "MegaCrit.Sts2.Core.Models.Relics.BoneTea",
        "MegaCrit.Sts2.Core.Models.Relics.BookOfFiveRings",
        "MegaCrit.Sts2.Core.Models.Relics.Byrdine",
        "MegaCrit.Sts2.Core.Models.Relics.Byrdpip",
        "MegaCrit.Sts2.Core.Models.Relics.DustyTome",
        "MegaCrit.Sts2.Core.Models.Relics.EmberTea",
        "MegaCrit.Sts2.Core.Models.Relics.FakeHappyFlower",
        "MegaCrit.Sts2.Core.Models.Relics.FakeVenerableTeaSet",
        "MegaCrit.Sts2.Core.Models.Relics.FishingRod",
        "MegaCrit.Sts2.Core.Models.Relics.FurCoat",
        "MegaCrit.Sts2.Core.Models.Relics.GalacticDust",
        "MegaCrit.Sts2.Core.Models.Relics.Girya",
        "MegaCrit.Sts2.Core.Models.Relics.GoldenCompass",
        "MegaCrit.Sts2.Core.Models.Relics.HappyFlower",
        "MegaCrit.Sts2.Core.Models.Relics.IronClub",
        "MegaCrit.Sts2.Core.Models.Relics.JossPaper",
        "MegaCrit.Sts2.Core.Models.Relics.LastingCandy",
        "MegaCrit.Sts2.Core.Models.Relics.LavaLamp",
        "MegaCrit.Sts2.Core.Models.Relics.LavaRock",
        "MegaCrit.Sts2.Core.Models.Relics.LizardTail",
        "MegaCrit.Sts2.Core.Models.Relics.MawBank",
        "MegaCrit.Sts2.Core.Models.Relics.Nunchaku",
        "MegaCrit.Sts2.Core.Models.Relics.PaelsLegion",
        "MegaCrit.Sts2.Core.Models.Relics.PaelsTooth",
        "MegaCrit.Sts2.Core.Models.Relics.PaelsWing",
        "MegaCrit.Sts2.Core.Models.Relics.Pendulum",
        "MegaCrit.Sts2.Core.Models.Relics.PenNib",
        "MegaCrit.Sts2.Core.Models.Relics.PollinousCore",
        "MegaCrit.Sts2.Core.Models.Relics.PumpkinCandle",
        "MegaCrit.Sts2.Core.Models.Relics.SeaGlass",
        "MegaCrit.Sts2.Core.Models.Relics.SilkenTress",
        "MegaCrit.Sts2.Core.Models.Relics.SilverCrucible",
        "MegaCrit.Sts2.Core.Models.Relics.SwordOfStone",
        "MegaCrit.Sts2.Core.Models.Relics.TeaOfDiscourtesy",
        "MegaCrit.Sts2.Core.Models.Relics.TouchOfOrobas",
        "MegaCrit.Sts2.Core.Models.Relics.ToyBox",
        "MegaCrit.Sts2.Core.Models.Relics.TuningFork",
        "MegaCrit.Sts2.Core.Models.Relics.VenerableTeaSet",
        "MegaCrit.Sts2.Core.Models.Relics.WingedBoots",
        "MegaCrit.Sts2.Core.Models.Relics.WongosMysteryTicket",
        "MegaCrit.Sts2.Core.Models.Relics.Wuppy")]
public static class BootPerfPatches
{
    // ------------------------------------------------------------------
    // 1. ModelIdSerializationCache asks each of the ~2500 model types for all of its
    //    properties, and each property for its attributes, to find [SavedProperty].
    //    52 classes have one. The list above names them, and the weaver fails the
    //    build if it does not match the game.
    //
    //    A type that neither is nor inherits from one of those has no saved property:
    //    nothing to do. All types whose nearest such ancestor is the same class have
    //    the same saved properties, so the first one goes through the game's code --
    //    names, numbers and the hash come out of there -- and the others share its
    //    list. Types from other assemblies (mods) always take the game's way.
    // ------------------------------------------------------------------
    private static HashSet<Type>? _owners;
    private static Dictionary<Type, List<PropertyInfo>>? _cache;
    private static readonly Dictionary<Type, List<PropertyInfo>> ByOwner = new();
    private static Assembly? _game, _other;
    private static bool _off;
    private static int _skipped, _shared, _asked;

    private static bool IsGame(Type type)
    {
        var a = type.Assembly;
        if (a == _game) return true;
        if (a == _other) return false;
        if (a.GetName().Name == "sts2") _game = a; else _other = a;
        return a == _game;
    }

    private static Type? OwnerOf(Type type)
    {
        for (Type? t = type; t is not null; t = t.BaseType)
            if (_owners!.Contains(t)) return t;
        return null;
    }

    private static bool Resolve(Type any)
    {
        if (_owners is not null) return true;
        var wanted = typeof(BootPerfPatches).GetCustomAttribute<SwitchPropertyOwnersAttribute>()!.Types;
        var owners = new HashSet<Type>();
        foreach (var name in wanted)
            owners.Add(any.Assembly.GetType(name, throwOnError: true)!);
        _cache = (Dictionary<Type, List<PropertyInfo>>)any.Assembly
            .GetType("MegaCrit.Sts2.Core.Multiplayer.Serialization.ModelIdSerializationCache", true)!
            .GetField("_savedPropertyCache", BindingFlags.Static | BindingFlags.NonPublic)!.GetValue(null)!;
        _owners = owners;
        return true;
    }

    [SwitchPrefix("MegaCrit.Sts2.Core.Multiplayer.Serialization.ModelIdSerializationCache", "CachePropertiesForType")]
    public static bool KnownProperties(Type __arg0)
    {
        if (_off || !IsGame(__arg0)) return true;
        try
        {
            Resolve(__arg0);
            var owner = OwnerOf(__arg0);
            if (owner is null)
            {
                _skipped++;
                return false;
            }
            if (ByOwner.TryGetValue(owner, out var list))
            {
                _cache![__arg0] = list;
                _shared++;
                return false;
            }
        }
        catch (Exception ex)
        {
            _off = true;
            SwitchLog.Error("BootPerfPatches: using the game's property search: " + ex);
        }
        return true;
    }

    [SwitchPostfix("MegaCrit.Sts2.Core.Multiplayer.Serialization.ModelIdSerializationCache", "CachePropertiesForType")]
    public static void RememberProperties(Type __arg0)
    {
        if (_off || _owners is null || !IsGame(__arg0)) return;
        var owner = OwnerOf(__arg0);
        if (owner is null || ByOwner.ContainsKey(owner)) return;
        if (_cache!.TryGetValue(__arg0, out var list))
        {
            ByOwner[owner] = list;
            _asked++;
        }
    }

    [SwitchPostfix("MegaCrit.Sts2.Core.Multiplayer.Serialization.ModelIdSerializationCache", "Init")]
    public static void ReportProperties()
    {
        SwitchLog.Info($"saved properties: {_asked} types searched, {_shared} like those, {_skipped} without any");
    }

    // ------------------------------------------------------------------
    // 2. The main menu builds the settings, character select and Dread screens, and
    //    every run builds the settings screen again, in case they are opened. All of
    //    them are created by GetSubmenuType when they are.
    // ------------------------------------------------------------------
    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.Screens.MainMenu.NMainMenuSubmenuStack", "_Ready")]
    public static bool MenuScreensOnDemand() => false;

    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.Screens.NRunSubmenuStack", "_Ready")]
    public static bool RunScreensOnDemand() => false;
}