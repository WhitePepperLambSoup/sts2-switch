// OnAndroid.cs -- one libsts2.so for both systems.
//
// The same file runs on the Switch and in the Android app (android/), so both sides of
// a multiplayer game are the same code by construction. A patch that only makes sense
// for the console's hardware asks here first.
//
// MIT license; see LICENSE.

using System;

namespace STS2Switch;

internal static class OnAndroid
{
    internal static readonly bool Yes = Environment.GetEnvironmentVariable("STS2_ANDROID") == "1";
}
