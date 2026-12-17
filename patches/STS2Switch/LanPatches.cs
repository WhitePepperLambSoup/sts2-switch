// LanPatches.cs -- multiplayer on the local network, for the Switch and Android.
//
// The game can already do it: without Steam, "host" opens an ENet server on UDP 33771.
// Only the other side was never finished. "Join" connects to 127.0.0.1 as player 1000,
// which is how two copies on one developer's PC find each other. What was missing:
//
//   - finding the game. The join screen lists friends from Steam; here it lists the
//     games that answer on this network (UDP 33772), and takes an address for networks
//     that keep devices apart.
//   - who is who. The host is always player 1 and everybody else needs a number of
//     their own, the same one next time, because a saved run knows its players by it.
//   - names. The game asks Steam; here the same question that finds a game carries them.
//
// The rest, from the handshake to the checks that both sides run the same game, is the
// game's own code, and so a PC started with --fastmp can play along.
//
// The save folder is named after the local player's number, so for everything that
// touches files this device stays player 1, whatever it is called on the network.

#if HAVE_GODOTSHARP
using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading.Tasks;
using Godot;

namespace STS2Switch.Patches;

// What the two systems know about themselves. On the Switch sts2.nro answers
// (source/net_shim.c), on Android the app leaves the answers in the environment.
internal static unsafe class LanDevice
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Native
    {
        public delegate* unmanaged<uint> Address;
        public delegate* unmanaged<uint> Mask;
        public delegate* unmanaged<byte*, int, int> Name;
        public delegate* unmanaged<ulong> Device;
        public delegate* unmanaged<int, void> Session;
    }

    private static readonly Native* _native =
        ulong.TryParse(System.Environment.GetEnvironmentVariable("STS2_NET_API"), out var p) ? (Native*)p : null;

    internal static string? Name()
    {
        if (_native is null) return System.Environment.GetEnvironmentVariable("STS2_PLAYER_NAME");
        byte* text = stackalloc byte[64];
        return _native->Name(text, 64) != 0 ? Marshal.PtrToStringUTF8((IntPtr)text) : null;
    }

    // Not the player's number, only a way to notice that a save folder was copied to
    // another device: two players with one number cannot play together.
    internal static ulong Tag()
    {
        if (_native is not null) return _native->Device();
        return ulong.TryParse(System.Environment.GetEnvironmentVariable("STS2_DEVICE"), out var tag) ? tag : 0;
    }

    internal static void Session(bool on)
    {
        if (_native is not null) _native->Session(on ? 1 : 0);
        else DisplayServer.ScreenSetKeepOn(on);
    }

    // IPv4 addresses on local networks, the likeliest first. A phone can have two: its
    // Wi-Fi and the hotspot it offers.
    internal static List<byte[]> Addresses()
    {
        var found = new List<byte[]>();
        if (_native is not null)
        {
            uint ip = _native->Address();
            if (ip != 0) found.Add(BitConverter.GetBytes(ip));
            return found;
        }
        foreach (var card in IP.GetLocalInterfaces())
        {
            string name = card["name"].AsString() + " " + card["friendly"].AsString();
            // Mobile data and VPNs: nobody to play with behind those.
            if (new[] { "rmnet", "ccmni", "pdp", "tun", "ppp", "dummy", "ipsec", "clat" }.Any(name.Contains)) continue;
            foreach (string text in card["addresses"].AsStringArray())
                if (Parse(text) is { } a && IsPrivate(a)) found.Add(a);
        }
        return found.OrderBy(a => a[0] == 192 ? 0 : 1).ToList();
    }

    internal static byte[]? Parse(string text)
    {
        var parts = text.Split('.');
        if (parts.Length != 4) return null;
        var a = new byte[4];
        for (int i = 0; i < 4; i++) if (!byte.TryParse(parts[i], out a[i])) return null;
        return a;
    }

    private static bool IsPrivate(byte[] a) =>
        a[0] == 10 || a[0] == 192 && a[1] == 168 || a[0] == 172 && a[1] is >= 16 and < 32;

    internal static string Text(byte[] a) => $"{a[0]}.{a[1]}.{a[2]}.{a[3]}";
}

internal static class Lan
{
    internal const ushort GamePort = 33771;
    private const int FindPort = 33772;
    private const string Magic = "sts2-lan 1";
    private const string File = "user://lan.cfg";

    internal sealed class Room
    {
        public ulong Id;
        public string Ip = "", Name = "", Version = "", Hash = "";
        public bool Running;
        public int Players;
        public ulong Seen;
    }

    // ---- this device and the people it met ----------------------------------

    private static ulong _id;
    private static string _name = "";
    private static readonly Dictionary<ulong, string> Names = new();
    internal static string LastIp = "";

    internal static ulong Id { get { Load(); return _id; } }

    private static void Load()
    {
        if (_id != 0) return;
        ulong tag = LanDevice.Tag(), savedTag = 0;
        string savedName = "";
        if (FileAccess.FileExists(File))
        {
            foreach (string line in FileAccess.GetFileAsString(File).Split('\n'))
            {
                int eq = line.IndexOf('=');
                if (eq < 0) continue;
                string key = line[..eq], value = line[(eq + 1)..].Trim();
                switch (key)
                {
                    case "id": ulong.TryParse(value, out _id); break;
                    case "device": ulong.TryParse(value, out savedTag); break;
                    case "name": savedName = value; break;
                    case "last": LastIp = value; break;
                    default:
                        if (ulong.TryParse(key, out ulong other)) Names[other] = Clean(value);
                        break;
                }
            }
        }
        bool copied = tag != 0 && savedTag != 0 && tag != savedTag;
        if (_id < 100000 || copied)
        {
            // Ten to fifteen digits: far away from the numbers the game uses for tests,
            // and small enough for every JSON reader.
            _id = 10_000_000_000ul + (ulong)System.Random.Shared.NextInt64(900_000_000_000_000);
            SwitchLog.Info($"LAN: new player number {_id}" + (copied ? " (the save came from another device)" : ""));
        }
        _name = Clean(LanDevice.Name() ?? "");
        // A name written into the file by hand counts where the system has none.
        if (_name == "") _name = Clean(savedName);
        if (_name == "") _name = T("玩家", "Player") + " " + _id % 1000;
        Save();
    }

    private static void Save()
    {
        using var f = FileAccess.Open(File, FileAccess.ModeFlags.Write);
        if (f is null) return;
        var text = new StringBuilder($"id={_id}\ndevice={LanDevice.Tag()}\nname={_name}\nlast={LastIp}\n");
        foreach (var (id, name) in Names.TakeLast(60)) text.Append(id).Append('=').Append(name).Append('\n');
        f.StoreString(text.ToString());
    }

    // Names come from the network: one short line, whatever arrives.
    private static string Clean(string name)
    {
        var s = new StringBuilder();
        foreach (var rune in name.EnumerateRunes())
        {
            if (Rune.IsControl(rune)) continue;
            s.Append(rune.ToString());
            if (s.Length >= 20) break;
        }
        return s.ToString().Trim();
    }

    internal static string NameOf(ulong id)
    {
        Load();
        if (id == 1)
        {
            if (_role == Role.Client) return _hostName != "" ? _hostName : T("房主", "Host");
            if (_role == Role.None && HistoryPatches.ShowsForeignRun) return T("房主", "Host");
            return _name;
        }
        if (id == _id) return _name;
        return Names.TryGetValue(id, out var name) && name != "" ? name : T("玩家", "Player") + " " + id % 1000;
    }

    private static void Learn(ulong id, string name)
    {
        name = Clean(name);
        if (id < 2 || id == _id || name == "" || Names.TryGetValue(id, out var old) && old == name) return;
        Names[id] = name;
        Save();
        RefreshLabels();
    }

    // Name plates are written once, when a player appears, and that can be a moment
    // before the name is known.
    private static readonly List<(WeakReference<Node> Label, ulong Id)> Labels = new();

    internal static void Track(Node? label, ulong id)
    {
        if (label is null || _role == Role.None) return;
        Labels.RemoveAll(x => !x.Label.TryGetTarget(out var n) || !GodotObject.IsInstanceValid(n) || ReferenceEquals(n, label));
        Labels.Add((new WeakReference<Node>(label), id));
    }

    private static void RefreshLabels()
    {
        foreach (var (label, id) in Labels)
            if (label.TryGetTarget(out var n) && GodotObject.IsInstanceValid(n)) n.Call("SetTextAutoSize", NameOf(id));
    }

    internal static string T(string zh, string en)
    {
        string? language = null;
        try { language = Reflect.Get(Reflect.Static("MegaCrit.Sts2.Core.Localization.LocManager", "Instance"), "Language") as string; }
        catch { /* before the game has chosen one */ }
        return language is null || language.StartsWith("zh") ? zh : en;
    }

    // ---- the running connection ---------------------------------------------

    private enum Role { None, Host, Client }

    private static Role _role;
    private static object? _service;          // NetHostGameService or NetClientGameService
    private static bool _connected;
    private static ulong _roleSince;
    private static string _hostIp = "", _hostName = "";
    private static bool _portBusy, _noNetwork;

    internal static bool InSession => _role != Role.None;

    internal static void Hosting(object service)
    {
        Load();
        EndSession();
        _role = Role.Host;
        _service = service;
        _roleSince = Time.GetTicksMsec();
        _connected = Reflect.Get(service, "IsConnected") is true;
        _portBusy = !_connected;
        _noNetwork = LanDevice.Addresses().Count == 0;
        if (_connected)
        {
            _answers = new PacketPeerUdp();
            var error = _answers.Bind(FindPort, "0.0.0.0");
            if (error != Error.Ok)
            {
                SwitchLog.Error($"LAN: cannot answer on port {FindPort} ({error}); others can still type the address");
                _answers = null;
            }
        }
        SwitchLog.Info($"LAN: hosting={_connected} at {string.Join(", ", LanDevice.Addresses().Select(LanDevice.Text))}");
        LanDevice.Session(true);
        Wake();
    }

    internal static void Joining(object service, string ip)
    {
        Load();
        EndSession();
        _role = Role.Client;
        _service = service;
        _roleSince = Time.GetTicksMsec();
        _connected = false;
        _hostIp = ip;
        _hostName = Rooms.Values.FirstOrDefault(r => r.Ip == ip)?.Name ?? "";
        LastIp = ip;
        Save();
        SwitchLog.Info($"LAN: joining {ip} as {_id}");
        LanDevice.Session(true);
        Wake();
        Ask(ip);
    }

    private static void EndSession()
    {
        if (_role == Role.None) return;
        SwitchLog.Info($"LAN: {_role} session over");
        _role = Role.None;
        _service = null;
        _connected = false;
        _answers?.Close();
        _answers = null;
        LanDevice.Session(false);
    }

    private static void CheckSession(ulong now)
    {
        bool connected = Reflect.Get(_service!, "IsConnected") is true;
        if (connected) _connected = true;
        // A host that could not open its port, a client that never got through, or
        // anybody whose connection has ended.
        else if (_connected || now - _roleSince > 15000) EndSession();
    }

    // ---- asking and answering -----------------------------------------------

    private static PacketPeerUdp? _answers;   // the host's, on FindPort
    private static PacketPeerUdp? _asks;      // everybody else's
    internal static readonly Dictionary<ulong, Room> Rooms = new();
    private static string? _version, _hash;

    internal static string Version => _version ??= Reflect.Call("MegaCrit.Sts2.Core.Nodes.NGame", "GetGameVersion") as string ?? "?";
    internal static string Hash => _hash ??= Convert.ToString(Reflect.Static("MegaCrit.Sts2.Core.Multiplayer.Serialization.ModelIdSerializationCache", "Hash")) ?? "?";

    // Both directions are lines of text: who is speaking first, then what they know.
    private static void Ask(string ip)
    {
        if (_asks is null)
        {
            _asks = new PacketPeerUdp();
            _asks.SetBroadcastEnabled(true);
            var error = _asks.Bind(0, "0.0.0.0");
            if (error != Error.Ok) SwitchLog.Error($"LAN: no socket to look for games with ({error})");
        }
        _asks.SetDestAddress(ip, FindPort);
        _asks.PutPacket(Encoding.UTF8.GetBytes($"{Magic} ask\n{_id}\n{_name}"));
    }

    private static void Answer()
    {
        while (_answers!.GetAvailablePacketCount() > 0)
        {
            var lines = Encoding.UTF8.GetString(_answers.GetPacket()).Split('\n');
            if (lines.Length < 3 || lines[0] != Magic + " ask" || !ulong.TryParse(lines[1], out ulong id)) continue;
            string ip = _answers.GetPacketIP();
            int port = _answers.GetPacketPort();

            var players = new List<ulong> { 1 };
            if (Reflect.Get(_service!, "ConnectedPeers") is System.Collections.IEnumerable peers)
                foreach (var peer in peers)
                    if (Reflect.Get(peer, "peerId") is ulong p) players.Add(p);
            // Only people who look at this game or are in it: a name is worth keeping then.
            Learn(id, lines[2]);

            var text = new StringBuilder($"{Magic} game\n{_id}\n{_name}\n{Version}\n{Hash}\n{(IsRunning() ? 1 : 0)}\n{players.Count}");
            foreach (ulong p in players.Skip(1)) text.Append('\n').Append(p).Append('=').Append(NameOf(p));
            _answers.SetDestAddress(ip, port);
            _answers.PutPacket(Encoding.UTF8.GetBytes(text.ToString()));
        }
    }

    private static bool IsRunning() =>
        Reflect.Get(Reflect.Static("MegaCrit.Sts2.Core.Runs.RunManager", "Instance"), "IsInProgress") is true;

    private static void Hear(ulong now)
    {
        while (_asks!.GetAvailablePacketCount() > 0)
        {
            var lines = Encoding.UTF8.GetString(_asks.GetPacket()).Split('\n');
            string ip = _asks.GetPacketIP();
            if (lines.Length < 7 || lines[0] != Magic + " game" || !ulong.TryParse(lines[1], out ulong id) || id == _id) continue;
            if (!Rooms.TryGetValue(id, out var room))
            {
                Rooms[id] = room = new Room { Id = id, Ip = ip };
                SwitchLog.Info($"LAN: found a game at {ip}, version {lines[3]} {lines[4]}, here {Version} {Hash}");
            }
            // A device can have two addresses and answer on both. The one that works stays.
            else if (room.Ip != ip && now - room.Seen < 3000) continue;
            room.Ip = ip;
            room.Name = Clean(lines[2]);
            room.Version = lines[3];
            room.Hash = lines[4];
            room.Running = lines[5] == "1";
            int.TryParse(lines[6], out room.Players);
            room.Seen = now;
            foreach (string line in lines.Skip(7))
            {
                int eq = line.IndexOf('=');
                if (eq > 0 && ulong.TryParse(line[..eq], out ulong other)) Learn(other, line[(eq + 1)..]);
            }
            if (_role == Role.Client && ip == _hostIp && room.Name != _hostName)
            {
                _hostName = room.Name;
                RefreshLabels();
            }
        }
    }

    // ---- searching ----------------------------------------------------------

    private static readonly Queue<string> Sweep = new();
    private static ulong _nextAsk, _nextSweep;
    internal static bool Searching;
    internal static ulong SearchSince;
    internal static List<byte[]> Here = new();

    internal static void Search()
    {
        Load();
        Searching = true;
        SearchSince = Time.GetTicksMsec();
        _nextAsk = _nextSweep = 0;
        Wake();
    }

    private static void Seek(ulong now)
    {
        if (now >= _nextAsk)
        {
            _nextAsk = now + 1000;
            Here = LanDevice.Addresses();
            foreach (ulong id in Rooms.Values.Where(r => now - r.Seen > 5000).Select(r => r.Id).ToList()) Rooms.Remove(id);
            if (Here.Count > 0)
            {
                Ask("255.255.255.255");
                foreach (var a in Here) Ask($"{a[0]}.{a[1]}.{a[2]}.255");
                foreach (var room in Rooms.Values.ToList()) Ask(room.Ip);
            }
            if (LastIp != "") Ask(LastIp);
        }
        // Wi-Fi may lose broadcasts and some routers never pass them on. Asking every
        // address costs little when it is spread over a second.
        if (now >= _nextSweep && Sweep.Count == 0)
        {
            _nextSweep = now + 6000;
            foreach (var a in Here)
                for (int i = 1; i < 255; i++)
                    if (i != a[3]) Sweep.Enqueue($"{a[0]}.{a[1]}.{a[2]}.{i}");
        }
        for (int i = 0; i < 6 && Sweep.Count > 0; i++) Ask(Sweep.Dequeue());
    }

    // ---- once a frame, while there is anything to do ------------------------

    private static bool _awake;
    private static ulong _nextCheck;

    private static void Wake()
    {
        if (_awake || Engine.GetMainLoop() is not SceneTree tree) return;
        tree.ProcessFrame += Tick;
        _awake = true;
    }

    private static void Tick()
    {
        try
        {
            ulong now = Time.GetTicksMsec();
            JoinScreen.Tick(now);
            if (Searching) Seek(now);
            if (_asks is not null) Hear(now);
            if (_answers is not null) Answer();
            if (_role != Role.None && now >= _nextCheck)
            {
                _nextCheck = now + 1500;
                CheckSession(now);
                if (_role == Role.Client && !Searching) Ask(_hostIp);   // names of who came later
            }
            if (_role == Role.Host && now - _roleSince > 600) HostTrouble();
            if (_role != Role.None || Searching) return;

            _asks?.Close();
            _asks = null;
            Sweep.Clear();
            ((SceneTree)Engine.GetMainLoop()).ProcessFrame -= Tick;
            _awake = false;
        }
        catch (Exception ex)
        {
            // Once, not sixty times a second.
            SwitchLog.Error("LAN: " + ex);
            Searching = false;
            EndSession();
            if (Engine.GetMainLoop() is SceneTree tree) tree.ProcessFrame -= Tick;
            _awake = false;
        }
    }

    private static void HostTrouble()
    {
        if (_portBusy)
            Popup(T("房间没开起来", "Could not host"),
                  T("网络端口打不开。请退出游戏再打开，然后重试。", "The network port could not be opened. Restart the game and try again."));
        else if (_noNetwork)
            Popup(T("没有连接网络", "No network"),
                  T("这台设备没有连上 Wi-Fi，别人找不到这个房间。请先连接 Wi-Fi，再重新创建房间。",
                    "This device is not on a Wi-Fi network, so nobody can find this game. Connect to Wi-Fi and host again."));
        _portBusy = _noNetwork = false;
    }

    internal static void Popup(string title, string body)
    {
        var container = Reflect.Static("MegaCrit.Sts2.Core.Nodes.CommonUi.NModalContainer", "Instance") as Node;
        if (container is null || Reflect.Get(container, "OpenModal") is not null) return;
        if (Reflect.Call("MegaCrit.Sts2.Core.Nodes.CommonUi.NErrorPopup", "Create", title, body, false) is Node popup)
            container.Call("Add", popup, true);
    }

    internal static void ShowAddress()
    {
        var here = LanDevice.Addresses();
        if (here.Count == 0) { _noNetwork = true; HostTrouble(); return; }
        string address = string.Join(T(" 或 ", " or "), here.Select(LanDevice.Text));
        Popup(T("邀请朋友", "Invite"),
              T($"朋友连上同一个 Wi-Fi，打开 多人模式 - 加入，就能看到这个房间。\n\n如果看不到，让他输入这个地址：\n{address}",
                $"Friends on the same Wi-Fi see this game under Multiplayer - Join.\n\nIf they do not, they can type this address:\n{address}"));
    }
}

// The game's types by name: this assembly is built without them.
internal static class Reflect
{
    private const BindingFlags All = BindingFlags.Instance | BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly;
    private static readonly Dictionary<string, Type> Types = new();
    private static readonly Dictionary<(Type, string), MemberInfo?> Members = new();
    private static Assembly? _game;

    // Any object of the game will do, the hooks below hand over the first they get.
    internal static void Know(object o) { if (o.GetType().Namespace?.StartsWith("MegaCrit.Sts2") == true) _game ??= o.GetType().Assembly; }

    internal static Type Type(string name)
    {
        if (Types.TryGetValue(name, out var t)) return t;
        _game ??= AppDomain.CurrentDomain.GetAssemblies().First(a => a.GetName().Name == "sts2");
        return Types[name] = _game.GetType(name, throwOnError: true)!;
    }

    private static MemberInfo? Find(Type type, string name)
    {
        if (Members.TryGetValue((type, name), out var known)) return known;
        MemberInfo? found = null;
        for (Type? t = type; t is not null && found is null; t = t.BaseType)
            found = (MemberInfo?)t.GetProperty(name, All) ?? t.GetField(name, All);
        return Members[(type, name)] = found;
    }

    private static object? Read(Type type, object? o, string name) => Find(type, name) switch
    {
        PropertyInfo p => p.GetValue(o),
        FieldInfo f => f.GetValue(o),
        _ => throw new MissingMemberException(type.FullName, name),
    };

    internal static object? Get(object? o, string name) => o is null ? null : Read(o.GetType(), o, name);
    internal static object? Static(string type, string name) => Read(Type(type), null, name);

    // Enums by the name of the value.
    internal static void Set(object o, string name, object value)
    {
        switch (Find(o.GetType(), name))
        {
            case PropertyInfo p: p.SetValue(o, Fit(p.PropertyType)); break;
            case FieldInfo f: f.SetValue(o, Fit(f.FieldType)); break;
            default: throw new MissingMemberException(o.GetType().FullName, name);
        }
        object Fit(Type type) => type.IsEnum ? Enum.Parse(type, (string)value) : value;
    }

    internal static object? Call(string type, string method, params object[] args)
    {
        var m = Type(type).GetMethods(All).First(x => x.IsStatic && x.Name == method && Fits(x, args));
        return m.Invoke(null, args);
    }

    internal static object? Call(object o, string method, params object[] args)
    {
        for (Type? t = o.GetType(); t is not null; t = t.BaseType)
            if (t.GetMethods(All).FirstOrDefault(x => x.Name == method && Fits(x, args)) is { } m) return m.Invoke(o, args);
        throw new MissingMethodException(o.GetType().FullName, method);
    }

    internal static object New(string type, params object[] args) =>
        Type(type).GetConstructors().First(c => Fits(c, args)).Invoke(args);

    private static bool Fits(MethodBase m, object[] args)
    {
        var p = m.GetParameters();
        return p.Length == args.Length && !p.Where((x, i) => !x.ParameterType.IsInstanceOfType(args[i])).Any();
    }
}

// The list of friends becomes the list of games on this network.
[SwitchPatches(Note = "LAN: the join screen")]
public static class JoinScreen
{
    private const string Screen = "MegaCrit.Sts2.Core.Nodes.Screens.MainMenu.NJoinFriendScreen";

    private static Control? _screen;
    private static Control? _list, _typeButton;
    private static Label? _hint;
    private static LineEdit? _address;
    private static readonly Dictionary<ulong, (Control Button, string Text)> Buttons = new();

    [SwitchPrefix(Screen, "FastMpJoin")]
    public static bool Open(object __instance, ref Task __result)
    {
        __result = Task.CompletedTask;
        try
        {
            Reflect.Know(__instance);
            Close();
            _screen = (Control)__instance;
            _list = Part("_buttonContainer");
            _hint = Part("_noFriendsLabel") as Label;
            foreach (var child in _list!.GetChildren()) child.QueueFree();
            _screen.GetNode("TitleLabel").Call("SetTextAutoSize", Lan.T("局域网房间", "Games on this network"));
            _typeButton = Button(Lan.Id, Lan.T("输入地址加入", "Type an address"), TypeAddress);
            Lan.Search();
            SwitchLog.Info("LAN: looking for games");
        }
        catch (Exception ex)
        {
            SwitchLog.Error("LAN: the join screen: " + ex);
            Close();
        }
        return false;
    }

    [SwitchPostfix(Screen, "OnSubmenuClosed")]
    public static void Closed() => Close();

    [SwitchPrefix(Screen, "RefreshButtonClicked")]
    public static bool Refresh()
    {
        if (_screen is null) return true;
        Lan.Rooms.Clear();
        Lan.Search();
        return false;
    }

    private static Control Part(string field) => (Control)Reflect.Get(_screen, field)!;

    private static void Close()
    {
        Lan.Searching = false;
        Lan.Rooms.Clear();
        Buttons.Clear();
        if (_address is not null && GodotObject.IsInstanceValid(_address)) _address.QueueFree();
        _screen = _list = _typeButton = null;
        _hint = null;
        _address = null;
    }

    private static Control Button(ulong id, string text, Action pressed)
    {
        var button = (Control)Reflect.Call("MegaCrit.Sts2.Core.Nodes.Screens.MainMenu.NJoinFriendButton", "Create", id)!;
        Widen(button, button.Size.Y);
        _list!.AddChild(button);
        Write(button, text);
        button.Connect("Released", Callable.From<Node>(_ => pressed()));
        return button;
    }

    // A friend's name fits on these buttons; a room, or what is wrong with it, does not.
    // The list gives every child the place of the first, so all must have one width.
    private static void Widen(Control c, float height)
    {
        c.CustomMinimumSize = c.Size = new Vector2(700, height);
        c.PivotOffset = c.Size / 2;
    }

    private static void Write(Control button, string text) =>
        button.GetNode("%Text").Set("text", "[center]" + text.Replace("[", "[lb]") + "[/center]");

    internal static void Tick(ulong now)
    {
        if (_screen is null) return;
        if (!GodotObject.IsInstanceValid(_screen)) { Close(); return; }
        // Behind the lobby it came from there is nothing to look for.
        bool shown = _screen.IsVisibleInTree();
        Lan.Searching = shown;
        if (!shown) return;

        foreach (ulong gone in Buttons.Keys.Where(id => !Lan.Rooms.ContainsKey(id)).ToList())
        {
            Buttons[gone].Button.QueueFree();
            Buttons.Remove(gone);
        }
        foreach (var room in Lan.Rooms.Values)
        {
            string text = room.Name + "  " + Status(room);
            if (!Buttons.TryGetValue(room.Id, out var b))
            {
                ulong id = room.Id;
                var button = Button(id, text, () => { if (Lan.Rooms.TryGetValue(id, out var r)) Join(r.Ip); });
                bool first = Buttons.Count == 0;
                _list!.MoveChild(button, Buttons.Count);
                Buttons[id] = (button, text);
                if (first && _address is null) Focus(button);
            }
            else if (b.Text != text)
            {
                Write(b.Button, text);
                Buttons[room.Id] = (b.Button, text);
            }
        }

        if (_address is not null) Write(_typeButton!, JoinText());
        if (_hint is null) return;
        _hint.Visible = Buttons.Count == 0 && _address is null;
        if (!_hint.Visible) return;
        _hint.Call("SetTextAutoSize",
            Lan.Here.Count == 0 ? Lan.T("没有连接 Wi-Fi", "Not connected to Wi-Fi")
            : now - Lan.SearchSince < 5000 ? Lan.T("正在寻找房间……", "Looking for games...")
            : Lan.T("还没找到房间。请让朋友先创建房间，并连上同一个 Wi-Fi。", "No game found yet. A friend on the same Wi-Fi has to host one first."));
    }

    private static string Status(Lan.Room room)
    {
        if (room.Version != Lan.Version) return Lan.T($"（版本不同：{room.Version}）", $"(other version: {room.Version})");
        if (room.Hash != Lan.Hash) return Lan.T("（游戏内容不同）", "(different game files)");
        if (room.Running) return Lan.T("（已经开始）", "(already playing)");
        return Lan.T($"（{room.Players}/4 人）", $"({room.Players}/4)");
    }

    private static void Join(string ip)
    {
        if (_screen is null) return;
        var start = Reflect.New("MegaCrit.Sts2.Core.Multiplayer.Connection.ENetClientConnectionInitializer", Lan.Id, ip, Lan.GamePort);
        Reflect.Call(_screen, "JoinGame", start);
    }

    private static void Focus(Control button)
    {
        var pads = Reflect.Static("MegaCrit.Sts2.Core.Nodes.CommonUi.NControllerManager", "Instance");
        if (Reflect.Get(pads, "IsUsingDirectionalNavigation") is true) button.GrabFocus();
    }

    // ---- typing an address ---------------------------------------------------

    // The first press opens the field and the keyboard, the next ones join. The
    // Switch's keyboard has no Enter that reaches the game, hence the button.
    private static void TypeAddress()
    {
        if (_address is not null && Typed() is { } ip) { Join(ip); return; }
        if (_address is null)
        {
            string start = Lan.LastIp;
            if (start == "" && Lan.Here.Count > 0) start = $"{Lan.Here[0][0]}.{Lan.Here[0][1]}.{Lan.Here[0][2]}.";
            _address = new LineEdit
            {
                Text = start,
                MaxLength = 15,
                Alignment = HorizontalAlignment.Center,
                VirtualKeyboardType = LineEdit.VirtualKeyboardTypeEnum.NumberDecimal,
            };
            _address.AddThemeFontSizeOverride("font_size", 40);
            _address.TextSubmitted += _ => { if (Typed() is { } typed) Join(typed); };
            Widen(_address, _typeButton!.Size.Y);
            _list!.AddChild(_address);
            _list.MoveChild(_address, _typeButton.GetIndex());
        }
        _address.GrabFocus();
        _address.Edit();
        _address.CaretColumn = _address.Text.Length;
    }

    private static string? Typed() =>
        LanDevice.Parse(_address!.Text.Trim().Replace('。', '.').Replace(',', '.').Replace('，', '.')) is { } a ? LanDevice.Text(a) : null;

    private static string JoinText() =>
        Typed() is { } ip ? Lan.T("加入 ", "Join ") + ip : Lan.T("在上面输入房主的地址", "Type the host's address above");
}

[SwitchPatches(Note = "LAN: hosting, joining, names and player numbers")]
public static class LanPatches
{
    private const string Strategy = "MegaCrit.Sts2.Core.Platform.Null.NullPlatformUtilStrategy";
    private const string Paths = "MegaCrit.Sts2.Core.Saves.UserDataPathProvider";

    [SwitchPostfix("MegaCrit.Sts2.Core.Multiplayer.NetHostGameService", "StartENetHost")]
    public static void Hosting(object __instance) => Try(() => { Reflect.Know(__instance); Lan.Hosting(__instance); });

    [SwitchPrefix("MegaCrit.Sts2.Core.Multiplayer.Connection.ENetClientConnectionInitializer", "Connect")]
    public static void Joining(object __instance, object __arg0) =>
        Try(() => { Reflect.Know(__instance); Lan.Joining(__arg0, (string)Reflect.Get(__instance, "_ip")!); });

    [SwitchPrefix(Strategy, "GetPlayerName")]
    public static bool Name(ulong __arg0, ref string __result)
    {
        try { __result = Lan.NameOf(__arg0); }
        catch (Exception ex) { SwitchLog.Error("LAN: names: " + ex); return true; }
        return false;
    }

    [SwitchPostfix("MegaCrit.Sts2.Core.Nodes.Multiplayer.NRemoteLobbyPlayer", "_Ready")]
    public static void LobbyName(object __instance) =>
        Try(() => Lan.Track(Reflect.Get(__instance, "_nameplateLabel") as Node, (ulong)Reflect.Get(__instance, "_playerId")!));

    [SwitchPostfix("MegaCrit.Sts2.Core.Nodes.Multiplayer.NMultiplayerPlayerState", "_Ready")]
    public static void RunName(object __instance) =>
        Try(() => Lan.Track(Reflect.Get(__instance, "_nameplateLabel") as Node, (ulong)Reflect.Get(Reflect.Get(__instance, "Player"), "NetId")!));

    [SwitchPostfix("MegaCrit.Sts2.Core.Nodes.Screens.DailyRun.NDailyRunCharacterContainer", "Fill")]
    public static void DailyName(object __instance, ulong playerId) =>
        Try(() => Lan.Track(Reflect.Get(__instance, "_playerNameLabel") as Node, playerId));

    // The invite button shows where the others can find this game.
    [SwitchPostfix(Strategy, "SupportsInviteDialog", Kind = MemberKind.PropertyGetter)]
    public static void CanInvite(ref bool __result) => __result = Lan.InSession;

    [SwitchPrefix(Strategy, "TryOpenInviteDialog")]
    public static bool Invite(ref bool __result)
    {
        Try(Lan.ShowAddress);
        __result = true;
        return false;
    }

    // A host who vanishes is "an unknown error", and the only button reports it as a bug.
    // Nothing from this build should go there, and what to do now is easy to say.
    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.CommonUi.NErrorPopup", "_Ready")]
    public static void Lost(object __instance) => Try(() =>
    {
        Reflect.Set(__instance, "_showReportBugButton", false);
        if (Reflect.Get(__instance, "_body") is string body && body.Contains("UnknownNetworkError"))
            Reflect.Set(__instance, "_body", Lan.T(
                "和房主的连接断了。\n\n想接着玩：请房主保存并退出这一局，再从 多人模式 里读取它，其他人重新加入。",
                "The connection to the host is gone.\n\nTo go on, the host saves and quits the run, loads it again under Multiplayer, and everybody joins once more."));
    });

    // The save folder belongs to player 1 on this device, always.
    [SwitchPrefix(Paths, "GetProfileScopedPath")]
    public static void Path1(ref ulong? userIdOverride) => userIdOverride ??= 1;
    [SwitchPrefix(Paths, "GetProfileScopedBasePath")]
    public static void Path2(ref ulong? userIdOverride) => userIdOverride ??= 1;
    [SwitchPrefix(Paths, "GetAccountScopedBasePath")]
    public static void Path3(ref ulong? userIdOverride) => userIdOverride ??= 1;

    // Both sides compare versions before anything else, and refuse one they cannot read.
    // The PC game reads its own from release_info.json beside the program; there is no
    // such file here and "UNKNOWN" is not a version. So the build leaves it in this
    // assembly. Only this question gets the answer: with the whole file in place the
    // game would also start to upload statistics, over HTTPS, which the Switch lacks.
    private static readonly string? GameVersion = typeof(LanPatches).Assembly
        .GetCustomAttributes<AssemblyMetadataAttribute>().FirstOrDefault(a => a.Key == "GameVersion")?.Value;

    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.NGame", "GetGameVersion")]
    public static bool Version(ref string __result)
    {
        if (string.IsNullOrEmpty(GameVersion)) return true;
        __result = GameVersion;
        return false;
    }

    private static void Try(Action action)
    {
        try { action(); }
        catch (Exception ex) { SwitchLog.Error("LAN: " + ex); }
    }
}

// "Which of these players was I?" The answer is 1 for a run played alone or hosted
// here, and this device's number for one that was joined. The game asks without saying
// which run it means, so the four places that ask say it first.
[SwitchPatches(Note = "LAN: finding this player in a finished run")]
public static class HistoryPatches
{
    private static bool _joined;              // the run being looked at was joined
    internal static bool ShowsForeignRun { get; private set; }

    private static bool Joined(object run, string idName)
    {
        try
        {
            if (Reflect.Get(run, "Players") is System.Collections.IEnumerable players)
                foreach (var p in players)
                    if (Reflect.Get(p, idName) is ulong id && id > 1 && id == Lan.Id) return true;
        }
        catch (Exception ex) { SwitchLog.Error("LAN: players of a run: " + ex); }
        return false;
    }

    [SwitchPrefix("MegaCrit.Sts2.Core.Saves.Managers.ProgressSaveManager", "UpdateWithRunData")]
    public static void Progress(object __arg0) => _joined = Joined(__arg0, "NetId");
    [SwitchPostfix("MegaCrit.Sts2.Core.Saves.Managers.ProgressSaveManager", "UpdateWithRunData")]
    public static void ProgressDone() => _joined = false;

    [SwitchPrefix("MegaCrit.Sts2.Core.Helpers.AscensionHelper", "GetDreadStreak",
                  ArgumentTypeNames = new[] { "MegaCrit.Sts2.Core.Saves.SerializableRun" })]
    public static void Dread(object __arg0) => _joined = Joined(__arg0, "NetId");
    [SwitchPostfix("MegaCrit.Sts2.Core.Helpers.AscensionHelper", "GetDreadStreak",
                   ArgumentTypeNames = new[] { "MegaCrit.Sts2.Core.Saves.SerializableRun" })]
    public static void DreadDone() => _joined = false;

    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.Screens.RunHistoryScreen.NRunHistory", "DisplayRun")]
    public static void Show(object __arg0) => ShowsForeignRun = _joined = Joined(__arg0, "Id");

    [SwitchPrefix("MegaCrit.Sts2.Core.Nodes.Screens.RunHistoryScreen.NRunHistoryPlayerIcon", "LoadRun")]
    public static void Icon(object __arg1) => _joined = Joined(__arg1, "Id");
    [SwitchPostfix("MegaCrit.Sts2.Core.Nodes.Screens.RunHistoryScreen.NRunHistoryPlayerIcon", "LoadRun")]
    public static void IconDone() => _joined = false;

    // One answer per question: if something throws in between, the next one to ask is
    // player 1 again.
    [SwitchPostfix("MegaCrit.Sts2.Core.Platform.Null.NullPlatformUtilStrategy", "GetLocalPlayerId")]
    public static void Who(ref ulong __result)
    {
        if (!_joined) return;
        _joined = false;
        __result = Lan.Id;
    }

    [SwitchPrefix("MegaCrit.Sts2.Core.Runs.RunManager", "InitializeShared")]
    public static void NewRun() => ShowsForeignRun = false;
}
#endif
