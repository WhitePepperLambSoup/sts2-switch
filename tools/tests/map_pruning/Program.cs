using System.Diagnostics;
using MegaCrit.Sts2.Core.Map;
using MegaCrit.Sts2.Core.Random;
using STS2Switch.Patches;

// The few game types MapPathPruning touches, as they are in the game.
namespace MegaCrit.Sts2.Core.Map
{
    public enum MapPointType { Unassigned, Unknown, Shop, Treasure, RestSite, Monster, Elite, Boss, Ancient }
    public struct MapCoord { public int col, row; }
    public class MapPoint
    {
        public readonly HashSet<MapPoint> parents = new();
        public MapCoord coord;
        public bool CanBeModified { get; set; } = true;
        public MapPointType PointType { get; set; }
        public HashSet<MapPoint> Children { get; } = new();
        public MapPoint(int col, int row) { coord.col = col; coord.row = row; }
        public void AddChildPoint(MapPoint c) { Children.Add(c); c.parents.Add(this); }
        public void RemoveChildPoint(MapPoint c) { Children.Remove(c); c.parents.Remove(this); }
    }
    public class ActMap { public MapPoint StartingMapPoint = null!; public List<MapPoint> All = new(); public IEnumerable<MapPoint> GetAllMapPoints() => All; }
    public class MapPointTypeCounts { public int NumOfShops, NumOfElites, NumOfRests, NumOfUnknowns; }
}
namespace MegaCrit.Sts2.Core.Random { public class Rng { public System.Random R; public int Used; public Rng(int s) { R = new(s); } public int Next(int n) { Used++; return R.Next(n); } } }
namespace MegaCrit.Sts2.Core.Extensions
{
    public static class X
    {
        public static void UnstableShuffle<T>(this IList<T> l, Rng r) { for (int i = l.Count - 1; i > 0; i--) { int j = r.Next(i + 1); (l[i], l[j]) = (l[j], l[i]); } }
        public static void StableShuffle<T>(this List<T> l, Rng r) => l.UnstableShuffle(r);
    }
}
namespace STS2Switch { public static class SwitchLog { public static void Error(string s) => throw new Exception(s); public static void Info(string s) { } } }

static class Test
{
    // Like StandardActMap: paths of one step left, straight or right through a 7 x 16 grid.
    static (MapPoint?[,] grid, HashSet<MapPoint> starts, ActMap map) Make(int seed)
    {
        var r = new System.Random(seed);
        const int W = 7, H = 16;
        var grid = new MapPoint?[W, H];
        var map = new ActMap { StartingMapPoint = new MapPoint(3, 0) { PointType = MapPointType.Ancient } };
        var boss = new MapPoint(3, H) { PointType = MapPointType.Boss };
        var starts = new HashSet<MapPoint>();
        for (int n = 0; n < 7; n++)
        {
            int c = r.Next(W);
            MapPoint? prev = null;
            for (int row = 1; row < H; row++)
            {
                var p = grid[c, row] ??= new MapPoint(c, row) { PointType = (MapPointType)(row == H - 1 ? 4 : r.Next(10) < 6 ? 5 : 1 + r.Next(6)) };
                if (prev is null) { starts.Add(p); map.StartingMapPoint.AddChildPoint(p); } else prev.AddChildPoint(p);
                prev = p;
                c = Math.Clamp(c + r.Next(3) - 1, 0, W - 1);
            }
            prev!.AddChildPoint(boss);
        }
        foreach (var p in grid) if (p is not null) map.All.Add(p);
        return (grid, starts, map);
    }

    static string Show(List<List<MapPoint[]>> g) => string.Join("\n", g.Select(l => string.Join(" | ", l.Select(s => string.Join(" ", s.Select(p => $"{p.coord.col},{p.coord.row}"))))));

    static int Main()
    {
        int groups = 0, rounds = 0;
        var old = new Stopwatch(); var fast = new Stopwatch();
        for (int seed = 0; seed < 400; seed++)
        {
            var (grid, starts, map) = Make(seed);
            var rng = new Rng(seed);
            for (; ; )
            {
                old.Start(); var a = MapPathPruning.FindMatchingSegments(map.StartingMapPoint); old.Stop();
                object? b = null;
                fast.Start(); bool original = MapPerfPatches.FindMatchingSegments(map.StartingMapPoint, ref b); fast.Stop();
                if (original || Show(a) != Show((List<List<MapPoint[]>>)b!)) { Console.WriteLine($"DIFFERENT: seed {seed}, round {rounds}"); return 1; }
                groups += a.Count; rounds++;
                // One step of the real pruning, on the fast result.
                var prune = typeof(MapPathPruning).GetMethod("PrunePaths", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static)!;
                if (!(bool)prune.Invoke(null, new object?[] { grid, starts, b, rng })!) break;
            }
        }
        Console.WriteLine($"identical: 400 maps, {rounds} searches, {groups} groups; {old.ElapsedMilliseconds} ms before, {fast.ElapsedMilliseconds} ms now");
        return 0;
    }
}