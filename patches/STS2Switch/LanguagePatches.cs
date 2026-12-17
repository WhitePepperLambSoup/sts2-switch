// LanguagePatches.cs -- the language of a game that is started for the first time.
//
// The game makes a CultureInfo of the system's locale and asks that for a three-letter
// code. Without ICU there are none, so everybody but the Chinese got English; and Android
// writes a Chinese locale as "zh_CN_#Hans", which is no culture name at all: an exception,
// and a game that never started on a phone in Chinese.
//
// MIT license; see LICENSE.

#if HAVE_GODOTSHARP
using System.Linq;
using Godot;

namespace STS2Switch.Patches;

[SwitchPatches(Note = "The system's language, without ICU")]
public static class LanguagePatches
{
    private const string Strategy = "MegaCrit.Sts2.Core.Platform.Null.NullPlatformUtilStrategy";

    // null is a language the game does not have; it goes on in English then.
    [SwitchPrefix(Strategy, "GetThreeLetterLanguageCode")]
    public static bool Language(ref string? __result)
    {
        var parts = OS.GetLocale().ToLowerInvariant().Split('_', '-', '#', '@', '.');
        __result = parts[0] switch
        {
            "zh" => parts.Contains("hans") ? "zhs"
                  : parts.Contains("hant") || parts.Contains("tw") || parts.Contains("hk") || parts.Contains("mo") ? "zht"
                  : "zhs",
            "es" => parts.Length > 1 && parts[1] == "es" ? "spa" : "esp",
            "en" => "eng",
            "de" => "deu",
            "fr" => "fra",
            "id" or "in" => "ind",
            "it" => "ita",
            "ja" => "jpn",
            "ko" => "kor",
            "pl" => "pol",
            "pt" => "ptb",
            "ru" => "rus",
            "th" => "tha",
            "tr" => "tur",
            _ => null,
        };
        return false;
    }
}
#endif