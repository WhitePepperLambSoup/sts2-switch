// MapPerfPatches.cs -- the same act map, without the second of standstill.
//
// Every act starts with MapPathPruning: list all paths from the bottom of the map to
// the boss, cut every path into all its segments, write each segment out as a string
// and look it up in a sorted dictionary, remove one duplicate, start over. Profiled in
// tools/armhost, that was 82 % of the longest stall of a whole run ("Act=OVERGROWTH").
//
// Nearly all of that work is repetition: thousands of paths share a few hundred
// segments, and a segment that has been looked at once can never add anything again
// (it is either in the list already or overlaps something that is). So this walks the
// paths in the same order, recognises a known segment while walking, and only treats
// the new ones. The result -- which groups, in which order, with which segments in
// which order -- is the same, and it has to be: the pruning consumes random numbers
// per group, so a different order would be a different map for the same seed.
// tools/tests/map_pruning checks that against the original code on random maps.
//
// Game types are reached by name, like in all patches. Anything unexpected lets the
// original code run instead.

using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;
using System.Text;

namespace STS2Switch.Patches;

[SwitchPatches(Note = "Act map generation without the repeated segment search")]
public static class MapPerfPatches
{
    private const int Boss = 7;          // MapPointType.Boss
    private const int MaxLength = 32;    // 4 bits per point type, 128 bits

    private sealed class Trie
    {
        public int Id;
        public bool Seen;
        public Trie? Child, Next;

        public Trie Step(int id)
        {
            for (var c = Child; c is not null; c = c.Next)
                if (c.Id == id) return c;
            return Child = new Trie { Id = id, Next = Child };
        }
    }

    private sealed class Point
    {
        public object Game = null!;
        public int Col, Row, Type;
        public int[] Children = Array.Empty<int>();
        public bool CanStart, CanEnd, Done;
        public readonly Trie Segments = new();
    }

    private sealed class Group
    {
        public string Key = "";
        public readonly List<int[]> Segments = new();
    }

    private static FieldInfo? _coord, _col, _row, _parents;
    private static PropertyInfo? _type, _children;
    private static Type? _outer, _inner, _element;
    private static bool _broken;

    [SwitchPrefix("MegaCrit.Sts2.Core.Map.MapPathPruning", "FindMatchingSegments", Optional = true)]
    public static bool FindMatchingSegments(object __arg0, ref object? __result)
    {
        if (_broken || __arg0 is null) return true;
        try
        {
            var found = new Search(__arg0).Run();
            if (found is null) return true;
            __result = found;
            return false;
        }
        catch (Exception ex)
        {
            _broken = true;
            SwitchLog.Error("MapPerfPatches: using the original map code: " + ex);
            return true;
        }
    }

    private static void Resolve(Type point)
    {
        if (_outer is not null) return;
        const BindingFlags any = BindingFlags.Instance | BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic;
        _coord = point.GetField("coord", any)!;
        _col = _coord.FieldType.GetField("col", any)!;
        _row = _coord.FieldType.GetField("row", any)!;
        _parents = point.GetField("parents", any)!;
        _children = point.GetProperty("Children", any)!;
        _type = point.GetProperty("PointType", any)!;
        var find = point.Assembly.GetType("MegaCrit.Sts2.Core.Map.MapPathPruning", true)!.GetMethod("FindMatchingSegments", any)!;
        _element = find.GetParameters()[0].ParameterType;
        _inner = find.ReturnType.GetGenericArguments()[0];
        _outer = find.ReturnType;
    }

    private sealed class Search
    {
        private readonly List<Point> _points = new();
        private readonly Dictionary<object, int> _ids = new(ReferenceEqualityComparer.Instance);
        private readonly Dictionary<(long, ulong, ulong), Group> _groups = new();
        private readonly int[] _path = new int[MaxLength];
        private readonly int _start;
        private bool _tooLong;

        public Search(object start)
        {
            Resolve(start.GetType());
            _start = Add(start);
        }

        private int Add(object game)
        {
            if (_ids.TryGetValue(game, out int known)) return known;
            int id = _points.Count;
            object coord = _coord!.GetValue(game)!;
            var children = (IReadOnlyCollection<object>)_children!.GetValue(game)!;
            var p = new Point
            {
                Game = game,
                Col = (int)_col!.GetValue(coord)!,
                Row = (int)_row!.GetValue(coord)!,
                Type = Convert.ToInt32(_type!.GetValue(game)),
            };
            p.CanStart = children.Count > 1 || p.Row == 0;
            p.CanEnd = ((IReadOnlyCollection<object>)_parents!.GetValue(game)!).Count >= 2;
            _ids.Add(game, id);
            _points.Add(p);
            var ids = new int[children.Count];
            int n = 0;
            foreach (object c in children) ids[n++] = Add(c);
            p.Children = ids;
            return id;
        }

        public object? Run()
        {
            Walk(_start, 0);
            if (_tooLong) return null;

            var hits = new List<Group>();
            foreach (var g in _groups.Values)
            {
                if (g.Segments.Count < 2) continue;
                g.Key = KeyOf(g.Segments[0]);
                hits.Add(g);
            }
            hits.Sort((a, b) => string.CompareOrdinal(a.Key, b.Key));

            var result = (IList)Activator.CreateInstance(_outer!)!;
            foreach (var g in hits)
            {
                var list = (IList)Activator.CreateInstance(_inner!)!;
                foreach (var s in g.Segments)
                {
                    var points = Array.CreateInstance(_element!, s.Length);
                    for (int i = 0; i < s.Length; i++) points.SetValue(_points[s[i]].Game, i);
                    list.Add(points);
                }
                result.Add(list);
            }
            return result;
        }

        private void Walk(int id, int depth)
        {
            if (depth >= MaxLength) { _tooLong = true; return; }
            _path[depth] = id;
            var p = _points[id];
            if (p.Type == Boss)
                Cut(depth + 1);
            else
                foreach (int c in p.Children) Walk(c, depth + 1);
            p.Done = true;
        }

        private void Cut(int length)
        {
            for (int i = 0; i < length - 2; i++)
            {
                var start = _points[_path[i]];
                // Done: every way from here to the boss has been through this loop.
                if (!start.CanStart || start.Done) continue;
                var t = start.Segments;
                for (int j = 1; i + j < length; j++)
                {
                    int id = _path[i + j];
                    t = t.Step(id);
                    if (j < 2 || t.Seen) continue;
                    t.Seen = true;
                    if (_points[id].CanEnd) Keep(i, j + 1);
                }
            }
        }

        private void Keep(int at, int count)
        {
            var first = _points[_path[at]];
            var last = _points[_path[at + count - 1]];
            long ends = first.Row == 0 ? 0 : 1 + first.Col * 1000L + first.Row;
            ends = ((ends * 1000 + last.Col) * 1000 + last.Row) * 100 + count;
            ulong lo = 0, hi = 0;
            for (int i = 0; i < count; i++)
            {
                ulong type = (ulong)(_points[_path[at + i]].Type & 15);
                if (i < 16) lo |= type << (i * 4);
                else hi |= type << ((i - 16) * 4);
            }

            var key = (ends, lo, hi);
            if (!_groups.TryGetValue(key, out var group)) _groups.Add(key, group = new Group());
            foreach (var other in group.Segments)
                for (int i = 1; i < count - 1; i++)
                    if (other[i] == _path[at + i]) return;
            var segment = new int[count];
            Array.Copy(_path, at, segment, 0, count);
            group.Segments.Add(segment);
        }

        // GenerateSegmentKey, for the order of the groups.
        private string KeyOf(int[] segment)
        {
            var first = _points[segment[0]];
            var last = _points[segment[^1]];
            var s = new StringBuilder();
            if (first.Row != 0) s.Append(first.Col).Append(',');
            s.Append(first.Row).Append('-').Append(last.Col).Append(',').Append(last.Row).Append('-');
            for (int i = 0; i < segment.Length; i++)
            {
                if (i > 0) s.Append(',');
                s.Append(_points[segment[i]].Type);
            }
            return s.ToString();
        }
    }
}