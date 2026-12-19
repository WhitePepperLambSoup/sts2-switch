// OnAndroid.cs -- one build of the game code for every system.
//
// The same code runs on the Switch, in the Android app (android/) and in the iOS app
// (ios/), so all sides of a multiplayer game are the same code by construction. A patch
// that only makes sense for the console's hardware or its wrapper asks here first: on
// a phone or a tablet, Yes is true.
//
// MIT license; see LICENSE.

using System;

namespace STS2Switch;

internal static class OnAndroid
{
    internal static readonly bool Yes =
        Environment.GetEnvironmentVariable("STS2_ANDROID") == "1" || OnIos.Yes;
}

// The iOS app (ios/Shell.mm) sets STS2_IOS; there the touches become the mouse in
// IosTouch.cs, where Android does it in TouchMouse.java.
internal static class OnIos
{
    internal static readonly bool Yes = Environment.GetEnvironmentVariable("STS2_IOS") == "1";
}
