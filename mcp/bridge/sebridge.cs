// Persistent bridge between the macOS MCP server and Solid Edge (COM automation, running under Wine).
// Reads one JSON request per line from stdin and writes one JSON response per line to stdout:
//   {"id":1,"cmd":"status","args":{}}  ->  {"id":1,"ok":true,"result":{...}}  or  {"id":1,"ok":false,"error":"..."}
// Lengths in millimeters, angles in degrees (Solid Edge internally uses meters and radians).
// Compile: csc.exe /nologo /r:System.Web.Extensions.dll /r:Microsoft.CSharp.dll /out:sebridge.exe sebridge.cs
using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;
using TYPEATTR = System.Runtime.InteropServices.ComTypes.TYPEATTR;
using TYPEKIND = System.Runtime.InteropServices.ComTypes.TYPEKIND;
using VARDESC = System.Runtime.InteropServices.ComTypes.VARDESC;

class BridgeException : Exception { public BridgeException(string m) : base(m) { } }

class SeBridge
{
    const double MM = 0.001, DEG = Math.PI / 180.0;
    const int RPC_E_CALL_REJECTED = unchecked((int)0x80010001);
    const int RPC_E_SERVERCALL_RETRYLATER = unchecked((int)0x8001010A);

    static dynamic app;
    static JavaScriptSerializer json = new JavaScriptSerializer { MaxJsonLength = int.MaxValue, RecursionLimit = 200 };
    static Dictionary<string, List<KeyValuePair<string, int>>> enums;   // loaded on demand from constant.tlb

    [STAThread]
    static int Main(string[] a)
    {
        var stdin = new StreamReader(Console.OpenStandardInput(), new UTF8Encoding(false));
        var stdout = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true, NewLine = "\n" };
        stdout.WriteLine(Ascii(json.Serialize(new Dictionary<string, object> { { "ready", true } })));
        string line;
        while ((line = stdin.ReadLine()) != null) {
            line = line.Trim();
            if (line.Length == 0) continue;
            object id = null;
            var reply = new Dictionary<string, object>();
            try {
                var req = json.Deserialize<Dictionary<string, object>>(line);
                req.TryGetValue("id", out id);
                string cmd = req.ContainsKey("cmd") ? (string)req["cmd"] : "";
                var args = req.ContainsKey("args") && req["args"] != null ? (Dictionary<string, object>)req["args"] : new Dictionary<string, object>();
                if (cmd == "quit") { reply["id"] = id; reply["ok"] = true; stdout.WriteLine(Ascii(json.Serialize(reply))); return 0; }
                if (cmd == "batch") reply["result"] = Batch(args);
                else reply["result"] = WithRetry(() => Execute(cmd, args));
                reply["ok"] = true;
            } catch (Exception e) {
                reply["ok"] = false;
                reply["error"] = FormatError(e);
            }
            reply["id"] = id;
            string s;
            try { s = json.Serialize(reply); }
            catch (Exception e) { s = json.Serialize(new Dictionary<string, object> { { "id", id }, { "ok", false }, { "error", "Response not serializable: " + e.Message } }); }
            stdout.WriteLine(Ascii(s));
        }
        return 0;
    }

    // Escape non-ASCII as \uXXXX so stdout stays clean regardless of codepages.
    static string Ascii(string s)
    {
        var sb = new StringBuilder(s.Length);
        foreach (char c in s) { if (c < 128) sb.Append(c); else sb.Append("\\u").Append(((int)c).ToString("x4")); }
        return sb.ToString();
    }

    static string FormatError(Exception e)
    {
        while (e is TargetInvocationException && e.InnerException != null) e = e.InnerException;
        var ce = e as COMException;
        if (ce != null) return "COM error 0x" + ce.ErrorCode.ToString("X8") + ": " + ce.Message;
        return e.Message;
    }

    static object WithRetry(Func<object> f)
    {
        bool reconnected = false;
        var sw = System.Diagnostics.Stopwatch.StartNew();
        int delayMs = 15;
        for (;;) {
            try { return f(); }
            catch (Exception e) {
                Exception inner = e;
                while (inner is TargetInvocationException && inner.InnerException != null) inner = inner.InnerException;
                int hr = inner is COMException ? ((COMException)inner).ErrorCode : 0;
                if ((hr == RPC_E_CALL_REJECTED || hr == RPC_E_SERVERCALL_RETRYLATER) && sw.ElapsedMilliseconds < 20000) {
                    Thread.Sleep(delayMs);
                    delayMs = Math.Min(250, delayMs * 2);
                    continue;
                }
                bool disconnected = hr == unchecked((int)0x800706BA) || hr == unchecked((int)0x80010108) || hr == unchecked((int)0x800706BE);
                if (disconnected && !reconnected) { app = null; reconnected = true; continue; }
                throw;
            }
        }
    }

    static object Batch(Dictionary<string, object> a)
    {
        object raw;
        if (!a.TryGetValue("calls", out raw) || raw == null) throw new BridgeException("Missing parameter: calls");
        var calls = ToList(raw);
        bool stopOnError = B(a, "stop_on_error", true);
        var results = new List<object>(calls.Length);
        foreach (object item in calls) {
            var sub = item as Dictionary<string, object>;
            if (sub == null) {
                results.Add(new Dictionary<string, object> { { "ok", false }, { "error", "Call entry must be an object." } });
                if (stopOnError) break;
                continue;
            }
            string subCmd = S(sub, "cmd", "");
            if (subCmd == "batch" || subCmd == "quit") {
                results.Add(new Dictionary<string, object> { { "ok", false }, { "error", "Disallowed batch sub-command: " + subCmd } });
                if (stopOnError) break;
                continue;
            }
            var subArgs = sub.ContainsKey("args") && sub["args"] != null
                ? (Dictionary<string, object>)sub["args"]
                : new Dictionary<string, object>();
            try {
                object res = WithRetry(() => Execute(subCmd, subArgs));
                results.Add(new Dictionary<string, object> { { "ok", true }, { "result", res } });
            } catch (Exception e) {
                results.Add(new Dictionary<string, object> { { "ok", false }, { "error", FormatError(e) } });
                if (stopOnError) break;
            }
        }
        return results;
    }

    static dynamic App()
    {
        if (app == null) {
            try { app = Marshal.GetActiveObject("SolidEdge.Application"); }
            catch (Exception e) { throw new BridgeException("Solid Edge is not running or not reachable (" + e.Message + ")"); }
        }
        return app;
    }

    static dynamic ActiveDoc()
    {
        dynamic a = App();
        if ((int)a.Documents.Count == 0) throw new BridgeException("No document open.");
        return a.ActiveDocument;
    }

    // ---------- Argument helpers ----------
    static string S(Dictionary<string, object> a, string k, string def = null)
    {
        object v; return a.TryGetValue(k, out v) && v != null ? Convert.ToString(v, CultureInfo.InvariantCulture) : def;
    }
    static double D(Dictionary<string, object> a, string k, double? def = null)
    {
        object v;
        if (a.TryGetValue(k, out v) && v != null) return Convert.ToDouble(v, CultureInfo.InvariantCulture);
        if (def.HasValue) return def.Value;
        throw new BridgeException("Missing parameter: " + k);
    }
    static bool B(Dictionary<string, object> a, string k, bool def)
    {
        object v; return a.TryGetValue(k, out v) && v != null ? Convert.ToBoolean(v) : def;
    }
    static object[] ToList(object v)
    {
        if (v is ArrayList) return ((ArrayList)v).ToArray();
        if (v is object[]) return (object[])v;
        throw new BridgeException("List expected");
    }
    static string Require(Dictionary<string, object> a, string k)
    {
        string s = S(a, k); if (string.IsNullOrEmpty(s)) throw new BridgeException("Missing parameter: " + k); return s;
    }

    static object Execute(string cmd, Dictionary<string, object> a)
    {
        switch (cmd) {
            case "ping": return "pong";
            case "status": return Status();
            case "open": return Open(a);
            case "new": return New(a);
            case "save": return Save(a);
            case "export": return Export(a);
            case "close": return Close(a);
            case "activate": return Activate(a);
            case "command": return Command(a);
            case "view": return View(a);
            case "camera": return Camera(a);
            case "tree": return Tree(a);
            case "variables": return Variables(a);
            case "set_variable": return SetVariable(a);
            case "extrude": return Extrude(a);
            case "constants": return Constants(a);
            case "com": return Com(a);
            case "image": return Image(a);
            case "bench": return Bench(a);
            default: throw new BridgeException("Unknown command: " + cmd);
        }
    }

    // ---------- Status / Documents ----------
    static readonly string[] DocTypes = { "unknown", "Part", "Draft", "Assembly", "Sheet Metal", "unknown", "Weldment",
        "Weldment Assembly", "Part (synchronous)", "Sheet Metal (synchronous)", "Assembly (synchronous)", "Assembly Viewer", "Part Viewer", "Draft Viewer" };

    static Dictionary<string, object> DocInfo(dynamic d)
    {
        var r = new Dictionary<string, object>();
        r["name"] = (string)d.Name;
        try { r["path"] = (string)d.FullName; } catch { }
        try { int t = (int)d.Type; r["type"] = t; r["typeName"] = t >= 0 && t < DocTypes.Length ? DocTypes[t] : "?"; } catch { }
        try { r["modified"] = (bool)d.Dirty; } catch { }
        try { int m = (int)d.ModelingMode; r["mode"] = m == 1 ? "synchronous" : m == 2 ? "ordered" : m.ToString(); } catch { }
        try { r["readOnly"] = (bool)d.ReadOnly; } catch { }
        return r;
    }

    static object Status()
    {
        dynamic a = App();
        var r = new Dictionary<string, object>();
        r["version"] = (string)a.Version;
        try { r["environment"] = (string)a.ActiveEnvironment; } catch { }
        try { r["visible"] = (bool)a.Visible; } catch { }
        var docs = new List<object>();
        dynamic docsCol = a.Documents;
        int n = (int)docsCol.Count;
        string active = null;
        if (n > 0) { try { active = (string)a.ActiveDocument.Name; } catch { } }
        for (int i = 1; i <= n; i++) {
            var info = DocInfo(docsCol.Item(i));
            info["active"] = (string)info["name"] == active;
            docs.Add(info);
        }
        r["documents"] = docs;
        r["activeDocument"] = active;
        return r;
    }

    static object Open(Dictionary<string, object> a)
    {
        string path = Require(a, "path");
        dynamic d = App().Documents.Open(path);
        bool dirty = false;
        try { dirty = (bool)d.Dirty; } catch { }
        try { App().ActiveWindow.View.Fit(); } catch { }
        try { if (!dirty) d.Dirty = false; } catch { }
        return DocInfo(d);
    }

    static object New(Dictionary<string, object> a)
    {
        string type = (S(a, "type", "part") ?? "part").ToLowerInvariant();
        string progId;
        switch (type) {
            case "part": progId = "SolidEdge.PartDocument"; break;
            case "sheetmetal": progId = "SolidEdge.SheetMetalDocument"; break;
            case "assembly": progId = "SolidEdge.AssemblyDocument"; break;
            case "draft": progId = "SolidEdge.DraftDocument"; break;
            default: throw new BridgeException("Unknown document type: " + type + " (part, sheetmetal, assembly, draft)");
        }
        string template = S(a, "template");
        dynamic d = template != null ? App().Documents.Add(progId, template) : App().Documents.Add(progId);
        string mode = S(a, "mode");
        if (mode != null && (type == "part" || type == "sheetmetal"))
            d.ModelingMode = mode.StartsWith("sync") ? 1 : 2;
        return DocInfo(d);
    }

    static object Save(Dictionary<string, object> a)
    {
        dynamic d = ActiveDoc();
        string path = S(a, "path");
        if (path == null) d.Save(); else d.SaveAs(path);
        return DocInfo(d);
    }

    static object Export(Dictionary<string, object> a)
    {
        dynamic d = ActiveDoc();
        string path = Require(a, "path");
        string ext = Path.GetExtension(path).ToLowerInvariant();
        if (ext == ".jt") d.SaveAsJT(path);
        else d.SaveCopyAs(path);
        var r = new Dictionary<string, object>();
        r["path"] = path;
        r["exists"] = File.Exists(path);
        if (File.Exists(path)) r["bytes"] = new FileInfo(path).Length;
        return r;
    }

    static object Close(Dictionary<string, object> a)
    {
        dynamic d = ActiveDoc();
        string name = (string)d.Name;
        d.Close(B(a, "save", false));
        return "closed: " + name;
    }

    static object Activate(Dictionary<string, object> a)
    {
        string name = Require(a, "name");
        dynamic docs = App().Documents;
        for (int i = 1; i <= (int)docs.Count; i++) {
            dynamic d = docs.Item(i);
            if (string.Equals((string)d.Name, name, StringComparison.OrdinalIgnoreCase) ||
                string.Equals((string)d.FullName, name, StringComparison.OrdinalIgnoreCase)) { d.Activate(); return DocInfo(d); }
        }
        throw new BridgeException("Document not open: " + name);
    }

    // ---------- Commands / View ----------
    static object Command(Dictionary<string, object> a)
    {
        string name = S(a, "name");
        int id;
        if (name != null && !int.TryParse(name, out id)) {
            int? v = ConstantByName(name);
            if (v == null) throw new BridgeException("Unknown command name: " + name + " (search with 'constants')");
            id = v.Value;
        } else id = name != null ? int.Parse(name) : (int)D(a, "id");
        App().StartCommand(id);
        return new Dictionary<string, object> { { "started", id } };
    }

    static readonly Dictionary<string, int> Views = new Dictionary<string, int> {
        { "iso", 32810 }, { "front", 32811 }, { "right", 32812 }, { "top", 32813 }, { "left", 33109 },
        { "bottom", 33110 }, { "back", 45079 }, { "dimetric", 45078 }, { "trimetric", 45077 } };

    static object View(Dictionary<string, object> a)
    {
        dynamic view = App().ActiveWindow.View;
        string kind = (S(a, "kind", "fit") ?? "fit").ToLowerInvariant();
        if (Views.ContainsKey(kind)) {
            App().StartCommand(Views[kind]);
            App().DoIdle();
        } else if (kind == "rotate") {
            double lx, ly, lz, hx, hy, hz;
            view.GetModelRange(out lx, out ly, out lz, out hx, out hy, out hz);
            string axis = (S(a, "axis", "z") ?? "z").ToLowerInvariant();
            view.RotateCamera(D(a, "angle", 45),
                (lx + hx) / 2, (ly + hy) / 2, (lz + hz) / 2,
                axis == "x" ? 1.0 : 0.0, axis == "y" ? 1.0 : 0.0, axis == "z" ? 1.0 : 0.0);
        } else if (kind == "zoom") {
            view.ZoomCamera(D(a, "factor", 1.5));
        } else if (kind != "fit") {
            throw new BridgeException("Unknown view: " + kind + " (iso, front, back, top, bottom, left, right, dimetric, trimetric, fit, rotate, zoom)");
        }
        if (kind != "zoom" && B(a, "fit", true)) view.Fit();
        view.Update();
        return ReadCamera(view);
    }

    static object Bench(Dictionary<string, object> a)
    {
        dynamic view = App().ActiveWindow.View;
        int n = (int)D(a, "n", 36);
        if (n < 1) n = 1;
        double step = D(a, "angle", 10);
        double lx, ly, lz, hx, hy, hz;
        view.GetModelRange(out lx, out ly, out lz, out hx, out hy, out hz);
        double cx = (lx + hx) / 2.0, cy = (ly + hy) / 2.0, cz = (lz + hz) / 2.0;
        var t = new List<double>(n);
        var sw = new System.Diagnostics.Stopwatch();
        double sum = 0.0;
        for (int i = 0; i < n; i++) {
            sw.Restart();
            view.RotateCamera(step, cx, cy, cz, 0.0, 0.0, 1.0);
            view.Update();
            double ms = sw.Elapsed.TotalMilliseconds;
            t.Add(ms);
            sum += ms;
        }
        t.Sort();
        int p95Idx = Math.Min(n - 1, (int)(n * 0.95));
        return new Dictionary<string, object> {
            { "n", n },
            { "median_ms", Math.Round(t[n / 2], 2) },
            { "mean_ms", Math.Round(sum / n, 2) },
            { "p95_ms", Math.Round(t[p95Idx], 2) },
            { "max_ms", Math.Round(t[n - 1], 2) },
            { "total_ms", Math.Round(sum, 2) }
        };
    }

    static Dictionary<string, object> ReadCamera(dynamic view)
    {
        double ex, ey, ez, tx, ty, tz, ux, uy, uz, s; bool p;
        view.GetCamera(out ex, out ey, out ez, out tx, out ty, out tz, out ux, out uy, out uz, out p, out s);
        Func<double, double> mm = v => Math.Round(v / MM, 4);
        return new Dictionary<string, object> {
            { "eye_mm", new[] { mm(ex), mm(ey), mm(ez) } }, { "target_mm", new[] { mm(tx), mm(ty), mm(tz) } },
            { "up", new[] { Math.Round(ux, 5), Math.Round(uy, 5), Math.Round(uz, 5) } }, { "perspective", p }, { "scaleOrAngle", s } };
    }

    static object Camera(Dictionary<string, object> a)
    {
        dynamic view = App().ActiveWindow.View;
        if (a.ContainsKey("eye_mm")) {
            var cur = ReadCamera(view);
            Func<string, double[]> vec = k => {
                object v; if (!a.TryGetValue(k, out v) || v == null) return null;
                var l = ToList(v); return new[] { Convert.ToDouble(l[0]), Convert.ToDouble(l[1]), Convert.ToDouble(l[2]) };
            };
            double[] e = vec("eye_mm"), t = vec("target_mm") ?? (double[])cur["target_mm"], u = vec("up") ?? (double[])cur["up"];
            view.SetCamera(e[0] * MM, e[1] * MM, e[2] * MM, t[0] * MM, t[1] * MM, t[2] * MM, u[0], u[1], u[2],
                B(a, "perspective", (bool)cur["perspective"]), (double)cur["scaleOrAngle"]);
            if (B(a, "fit", false)) view.Fit();
            view.Update();
        }
        var r = ReadCamera(view);
        double lx, ly, lz, hx, hy, hz;
        try {
            view.GetModelRange(out lx, out ly, out lz, out hx, out hy, out hz);
            r["modelRange_mm"] = new[] { lx / MM, ly / MM, lz / MM, hx / MM, hy / MM, hz / MM };
        } catch { }
        return r;
    }

    static object Image(Dictionary<string, object> a)
    {
        dynamic view = App().ActiveWindow.View;
        string path = Require(a, "path");
        if (File.Exists(path)) File.Delete(path);
        if (a.ContainsKey("width")) view.SaveAsImage(path, (int)D(a, "width"), (int)D(a, "height"));
        else view.SaveAsImage(path);
        var r = new Dictionary<string, object> { { "path", path }, { "exists", File.Exists(path) } };
        if (File.Exists(path)) r["bytes"] = new FileInfo(path).Length;
        return r;
    }

    // ---------- Feature tree / Variables ----------
    static object Tree(Dictionary<string, object> a)
    {
        dynamic d = ActiveDoc();
        int type = (int)d.Type;
        var list = new List<object>();
        if (type == 3 || type == 7 || type == 10) {
            dynamic occ = d.Occurrences;
            for (int i = 1; i <= (int)occ.Count; i++) {
                dynamic o = occ.Item(i);
                var e = new Dictionary<string, object> { { "name", (string)o.Name } };
                try { e["file"] = (string)o.OccurrenceFileName; } catch { }
                try { e["visible"] = (bool)o.Visible; } catch { }
                list.Add(e);
            }
            return new Dictionary<string, object> { { "components", list } };
        }
        dynamic feats;
        try { feats = d.DesignEdgebarFeatures; } catch { throw new BridgeException("This document type has no feature tree."); }
        for (int i = 1; i <= (int)feats.Count; i++) {
            dynamic f = feats.Item(i);
            var e = new Dictionary<string, object>();
            try { e["name"] = (string)f.EdgebarName; } catch { try { e["name"] = (string)f.Name; } catch { e["name"] = "?"; } }
            try { e["systemName"] = (string)f.SystemName; } catch { }
            try { e["type"] = EnumName("FeatureTypeConstants", (int)f.Type); } catch { }
            try { object desc; e["status"] = EnumName("FeatureStatusConstants", (int)f.Status(out desc)); } catch { }
            list.Add(e);
        }
        return new Dictionary<string, object> { { "features", list } };
    }

    static object Variables(Dictionary<string, object> a)
    {
        dynamic d = ActiveDoc();
        dynamic vars = d.Variables;
        string filter = S(a, "filter", "*");
        dynamic list = vars.Query(filter, 2, 3, true);
        var r = new List<object>();
        for (int i = 1; i <= (int)list.Count; i++) {
            dynamic v = list.Item(i);
            var e = new Dictionary<string, object>();
            try { e["name"] = (string)vars.GetDisplayName(v); } catch { }
            try { e["systemName"] = (string)vars.GetSystemName(v); } catch { }
            try { e["value"] = (double)v.Value; } catch { }
            try { e["formula"] = (string)v.Formula; } catch { }
            try { e["unitsType"] = (int)v.UnitsType; } catch { }
            try { e["kind"] = (int)v.Type; } catch { }
            try { if (e.ContainsKey("unitsType") && (int)e["unitsType"] == 1) e["value_mm"] = Math.Round((double)e["value"] / MM, 6); } catch { }
            r.Add(e);
        }
        return new Dictionary<string, object> { { "note", "value in SI units (m, rad); unitsType 1 = length" }, { "variables", r } };
    }

    static object SetVariable(Dictionary<string, object> a)
    {
        dynamic d = ActiveDoc();
        dynamic vars = d.Variables;
        string name = Require(a, "name");
        dynamic list = vars.Query(name, 2, 3, true);
        if ((int)list.Count == 0) {
            if (B(a, "create", false)) { vars.Add(name, Require(a, "formula")); }
            else throw new BridgeException("Variable/dimension not found: " + name);
        } else {
            dynamic v = list.Item(1);
            if (a.ContainsKey("formula")) v.Formula = S(a, "formula");
            else if (a.ContainsKey("value_mm")) v.Value = D(a, "value_mm") * MM;
            else v.Value = D(a, "value");
        }
        try { App().DoIdle(); } catch { }
        return Variables(new Dictionary<string, object> { { "filter", name } });
    }

    // ---------- Modeling: sketch on plane + extrusion ----------
    static dynamic Plane(dynamic d, string plane)
    {
        dynamic planes = d.RefPlanes;
        int idx;
        switch ((plane ?? "xy").ToLowerInvariant()) {
            case "xy": case "top": idx = 1; break;
            case "yz": case "right": idx = 2; break;
            case "xz": case "front": idx = 3; break;
            default:
                if (!int.TryParse(plane, out idx)) {
                    for (int i = 1; i <= (int)planes.Count; i++) {
                        dynamic p = planes.Item(i);
                        try { if (string.Equals((string)p.Name, plane, StringComparison.OrdinalIgnoreCase)) return p; } catch { }
                    }
                    throw new BridgeException("Unknown plane: " + plane + " (xy, yz, xz, number, or name)");
                }
                break;
        }
        return planes.Item(idx);
    }

    static void Polyline(dynamic lines, dynamic rel, List<double[]> pts)
    {
        var obj = new List<dynamic>();
        for (int i = 0; i < pts.Count; i++) {
            double[] p = pts[i], q = pts[(i + 1) % pts.Count];
            obj.Add(lines.AddBy2Points(p[0] * MM, p[1] * MM, q[0] * MM, q[1] * MM));
        }
        for (int i = 0; i < obj.Count; i++) rel.AddKeypoint(obj[i], 1, obj[(i + 1) % obj.Count], 0);
    }

    static object Extrude(Dictionary<string, object> a)
    {
        dynamic d = ActiveDoc();
        int type = (int)d.Type;
        if (type != 1 && type != 4 && type != 8 && type != 9) throw new BridgeException("Extrude is only supported in part or sheet metal documents.");
        try { if ((int)d.ModelingMode != 2) d.ModelingMode = 2; } catch { }

        object raw; if (!a.TryGetValue("elements", out raw) || raw == null) throw new BridgeException("Missing parameter: elements");
        var elements = ToList(raw);
        dynamic ps = d.ProfileSets.Add();
        dynamic profile = ps.Profiles.Add(Plane(d, S(a, "plane", "xy")));
        dynamic lines = profile.Lines2d, circles = profile.Circles2d, rel = profile.Relations2d;
        foreach (object o in elements) {
            var e = (Dictionary<string, object>)o;
            string t = (S(e, "type", "") ?? "").ToLowerInvariant();
            if (t == "rectangle") {
                double x = D(e, "x", 0), y = D(e, "y", 0), w = D(e, "width"), h = D(e, "height");
                if (B(e, "centered", false)) { x -= w / 2; y -= h / 2; }
                Polyline(lines, rel, new List<double[]> { new[] { x, y }, new[] { x + w, y }, new[] { x + w, y + h }, new[] { x, y + h } });
            } else if (t == "circle") {
                circles.AddByCenterRadius(D(e, "x", 0) * MM, D(e, "y", 0) * MM, (e.ContainsKey("diameter") ? D(e, "diameter") / 2 : D(e, "radius")) * MM);
            } else if (t == "polygon" || t == "polyline") {
                var pts = new List<double[]>();
                foreach (object p in ToList(e["points"])) { var l = ToList(p); pts.Add(new[] { Convert.ToDouble(l[0]), Convert.ToDouble(l[1]) }); }
                if (pts.Count < 3) throw new BridgeException("Polygon requires at least 3 points.");
                Polyline(lines, rel, pts);
            } else throw new BridgeException("Unknown sketch element: " + t + " (rectangle, circle, polygon)");
        }
        int status = (int)profile.End(1 | 8192);
        if (status != 0) { try { profile.Delete(); } catch { } throw new BridgeException("Invalid profile (End status " + status + "): closed, non-intersecting contours required."); }

        string dir = (S(a, "direction", "normal") ?? "normal").ToLowerInvariant();
        int side = dir == "symmetric" ? 3 : dir == "reverse" ? 1 : 2;
        string kind = (S(a, "kind", "protrusion") ?? "protrusion").ToLowerInvariant();
        bool throughAll = B(a, "throughAll", false);
        double depth = throughAll ? 0 : D(a, "depth_mm") * MM;
        dynamic feature;
        dynamic models = d.Models;
        if (kind == "protrusion") {
            if ((int)models.Count == 0) {
                object N = new DispatchWrapper(null);
                dynamic model = RawInvoke(models, "AddExtrudedProtrusion", 1, new DispArray(profile), 2, 13, side, depth,
                    N, new RefInt(), N, 44, 0.0, 44, 44, 0.0, 0, 44, 44, 0.0, 0.0,
                    44, 44, 0.0, N, new RefInt(), N, 44, 0.0, 44, 44, 0.0, 0, 44, 44, 0.0, 0.0);
                feature = model.ExtrudedProtrusions.Item(1);
            }
            else feature = models.Item(1).ExtrudedProtrusions.AddFinite(profile, 2, side, depth);
        } else if (kind == "cutout") {
            if ((int)models.Count == 0) throw new BridgeException("Cutout requires an existing body.");
            dynamic cut = models.Item(1).ExtrudedCutouts;
            feature = throughAll ? cut.AddThroughAll(profile, 1, side) : cut.AddFinite(profile, 1, side, depth);
        } else throw new BridgeException("Unknown kind: " + kind + " (protrusion, cutout)");
        try { profile.Visible = false; } catch { }
        try { App().ActiveWindow.View.Fit(); } catch { }

        var r = new Dictionary<string, object>();
        try { r["feature"] = (string)feature.Name; } catch { }
        try { object desc; r["status"] = EnumName("FeatureStatusConstants", (int)feature.Status(out desc)); r["statusText"] = Convert.ToString(desc); } catch { }
        try { r["bodies"] = (int)d.Models.Count; } catch { }
        try { r["volume_mm3"] = Math.Round((double)d.Models.Item(1).Body.Volume * 1e9, 3); } catch { }
        try {
            double lx, ly, lz, hx, hy, hz;
            App().ActiveWindow.View.GetModelRange(out lx, out ly, out lz, out hx, out hy, out hz);
            r["modelRange_mm"] = new[] { lx / MM, ly / MM, lz / MM, hx / MM, hy / MM, hz / MM };
        } catch { }
        return r;
    }

    // ---------- Raw IDispatch::Invoke for SAFEARRAY(IDispatch) ----------
    class DispArray { public object[] Items; public DispArray(params object[] e) { Items = e; } }
    class RefInt { public int Value; }

    [ComImport, Guid("00020400-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IDispatchRaw
    {
        [PreserveSig] int GetTypeInfoCount(out uint c);
        [PreserveSig] int GetTypeInfo(uint i, uint lcid, out IntPtr ti);
        [PreserveSig] int GetIDsOfNames(ref Guid riid, [MarshalAs(UnmanagedType.LPArray, ArraySubType = UnmanagedType.LPWStr)] string[] names, uint n, uint lcid, out int dispId);
        [PreserveSig] int Invoke(int dispId, ref Guid riid, uint lcid, ushort flags, IntPtr dispParams, IntPtr result, IntPtr excepInfo, IntPtr argErr);
    }

    [DllImport("oleaut32.dll")] static extern IntPtr SafeArrayCreateVector(ushort vt, int lbound, uint n);
    [DllImport("oleaut32.dll")] static extern int SafeArrayPutElement(IntPtr psa, int[] idx, IntPtr pv);
    [DllImport("oleaut32.dll")] static extern int VariantClear(IntPtr v);

    static object RawInvoke(object obj, string name, params object[] args)
    {
        const int VS = 24;
        var disp = (IDispatchRaw)obj;
        Guid empty = Guid.Empty; int id;
        int hr = disp.GetIDsOfNames(ref empty, new[] { name }, 1, 0, out id);
        if (hr != 0) throw new COMException("Unknown method " + name, hr);
        int n = args.Length;
        IntPtr va = Marshal.AllocCoTaskMem(VS * Math.Max(n, 1)), ints = Marshal.AllocCoTaskMem(8 * Math.Max(n, 1));
        IntPtr dp = Marshal.AllocCoTaskMem(24), res = Marshal.AllocCoTaskMem(VS), ex = Marshal.AllocCoTaskMem(64), argErr = Marshal.AllocCoTaskMem(4);
        try {
            for (int b = 0; b < VS; b++) Marshal.WriteByte(res, b, 0);
            for (int b = 0; b < 64; b++) Marshal.WriteByte(ex, b, 0);
            for (int i = 0; i < n; i++) {
                IntPtr v = va + VS * (n - 1 - i);
                for (int b = 0; b < VS; b++) Marshal.WriteByte(v, b, 0);
                object a = args[i];
                if (a is DispArray) {
                    var el = ((DispArray)a).Items;
                    IntPtr psa = SafeArrayCreateVector(9, 0, (uint)el.Length);
                    for (int k = 0; k < el.Length; k++) {
                        IntPtr pd = Marshal.GetIDispatchForObject(el[k]);
                        SafeArrayPutElement(psa, new[] { k }, pd);
                        Marshal.Release(pd);
                    }
                    Marshal.WriteInt16(v, (short)(0x2000 | 9));
                    Marshal.WriteIntPtr(v + 8, psa);
                } else if (a is RefInt) {
                    Marshal.WriteInt32(ints + 8 * i, ((RefInt)a).Value);
                    Marshal.WriteInt16(v, (short)(0x4000 | 3));
                    Marshal.WriteIntPtr(v + 8, ints + 8 * i);
                } else Marshal.GetNativeVariantForObject(a, v);
            }
            Marshal.WriteIntPtr(dp, va); Marshal.WriteIntPtr(dp + 8, IntPtr.Zero); Marshal.WriteInt32(dp + 16, n); Marshal.WriteInt32(dp + 20, 0);
            hr = disp.Invoke(id, ref empty, 0, 1, dp, res, ex, argErr);
            if (hr == unchecked((int)0x80020009)) {
                IntPtr desc = Marshal.ReadIntPtr(ex, 16);
                int scode = Marshal.ReadInt32(ex, 56);
                string text = desc != IntPtr.Zero ? Marshal.PtrToStringBSTR(desc) : "";
                throw new COMException(name + " failed" + (text.Length > 0 ? ": " + text : ""), scode != 0 ? scode : hr);
            }
            if (hr != 0) throw new COMException(name + " failed (argument " + Marshal.ReadInt32(argErr) + ")", hr);
            object r = Marshal.GetObjectForNativeVariant(res);
            for (int i = 0; i < n; i++) if (args[i] is RefInt) ((RefInt)args[i]).Value = Marshal.ReadInt32(ints + 8 * i);
            return r;
        } finally {
            VariantClear(res);
            for (int i = 0; i < n; i++) if (!(args[i] is RefInt)) VariantClear(va + VS * (n - 1 - i));
            foreach (IntPtr p in new[] { va, ints, dp, res, ex, argErr }) Marshal.FreeCoTaskMem(p);
        }
    }

    // ---------- Constants from constant.tlb ----------
    [DllImport("oleaut32.dll", CharSet = CharSet.Unicode)]
    static extern int LoadTypeLibEx(string file, int regKind, out ITypeLib lib);

    static void LoadEnums()
    {
        if (enums != null) return;
        enums = new Dictionary<string, List<KeyValuePair<string, int>>>();
        string dir = null;
        try { dir = Path.GetDirectoryName((string)App().Path + "\\x"); } catch { }
        string[] candidates = { dir != null ? Path.Combine(dir, "constant.tlb") : null,
            @"C:\Program Files\Siemens\Solid Edge 2026\Program\constant.tlb" };
        foreach (string f in candidates) {
            if (f == null || !File.Exists(f)) continue;
            ITypeLib lib;
            if (LoadTypeLibEx(f, 0, out lib) != 0) continue;
            for (int i = 0; i < lib.GetTypeInfoCount(); i++) {
                ITypeInfo ti; lib.GetTypeInfo(i, out ti);
                IntPtr pa; ti.GetTypeAttr(out pa);
                var ta = (TYPEATTR)Marshal.PtrToStructure(pa, typeof(TYPEATTR));
                if (ta.typekind == TYPEKIND.TKIND_ENUM) {
                    string en, doc, hf; int hc; ti.GetDocumentation(-1, out en, out doc, out hc, out hf);
                    var l = new List<KeyValuePair<string, int>>();
                    for (int v = 0; v < ta.cVars; v++) {
                        IntPtr pv; ti.GetVarDesc(v, out pv);
                        var vd = (VARDESC)Marshal.PtrToStructure(pv, typeof(VARDESC));
                        string n; ti.GetDocumentation(vd.memid, out n, out doc, out hc, out hf);
                        try { l.Add(new KeyValuePair<string, int>(n, Convert.ToInt32(Marshal.GetObjectForNativeVariant(vd.desc.lpvarValue)))); } catch { }
                        ti.ReleaseVarDesc(pv);
                    }
                    enums[en] = l;
                }
                ti.ReleaseTypeAttr(pa);
            }
            return;
        }
        throw new BridgeException("constant.tlb not found.");
    }

    static object EnumName(string enumName, int val)
    {
        try {
            LoadEnums();
            List<KeyValuePair<string, int>> l;
            foreach (string en in new[] { enumName, "ObjectType" })
                if (enums.TryGetValue(en, out l)) foreach (var p in l) if (p.Value == val) return p.Key;
        } catch { }
        return val;
    }

    static int? ConstantByName(string name)
    {
        LoadEnums();
        foreach (var kv in enums)
            foreach (var p in kv.Value)
                if (string.Equals(p.Key, name, StringComparison.OrdinalIgnoreCase)) return p.Value;
        return null;
    }

    static object Constants(Dictionary<string, object> a)
    {
        LoadEnums();
        string filter = S(a, "filter", "");
        string enumFilter = S(a, "enum");
        int max = (int)D(a, "max", 200);
        var rx = new Regex(filter, RegexOptions.IgnoreCase);
        var matches = new List<object>();
        foreach (var kv in enums) {
            if (enumFilter != null && !Regex.IsMatch(kv.Key, enumFilter, RegexOptions.IgnoreCase)) continue;
            foreach (var p in kv.Value) {
                if (!rx.IsMatch(p.Key)) continue;
                matches.Add(new Dictionary<string, object> { { "enum", kv.Key }, { "name", p.Key }, { "value", p.Value } });
                if (matches.Count >= max) return new Dictionary<string, object> { { "matches", matches }, { "truncated", true } };
            }
        }
        if (filter == "" && enumFilter == null) {
            var names = new List<string>(enums.Keys); names.Sort();
            return new Dictionary<string, object> { { "enums", names } };
        }
        return new Dictionary<string, object> { { "matches", matches } };
    }

    // ---------- Generic COM access ----------
    static object Com(Dictionary<string, object> a)
    {
        string path = Require(a, "path");
        object cur = App();
        var parts = ParsePath(path);
        object args; a.TryGetValue("args", out args);
        object val; bool setProp = a.TryGetValue("set", out val);
        for (int i = 0; i < parts.Count; i++) {
            string name = parts[i].Key; object[] parm = parts[i].Value;
            bool last = i == parts.Count - 1;
            if (cur == null) throw new BridgeException("null at " + name);
            if (last && setProp) {
                cur.GetType().InvokeMember(name, BindingFlags.SetProperty, null, cur, new[] { val });
                return "set";
            }
            if (last && args != null) parm = ToList(args);
            cur = InvokeMember(cur, name, parm);
        }
        return FormatValue(cur, 0);
    }

    static object InvokeMember(object o, string name, object[] parm)
    {
        var t = o.GetType();
        try { return t.InvokeMember(name, BindingFlags.GetProperty | BindingFlags.InvokeMethod, null, o, parm); }
        catch (TargetInvocationException e) { throw e.InnerException ?? e; }
    }

    static List<KeyValuePair<string, object[]>> ParsePath(string path)
    {
        var r = new List<KeyValuePair<string, object[]>>();
        var rx = new Regex(@"\G\.?([A-Za-z_][A-Za-z0-9_]*)(\(([^()]*)\))?");
        int pos = 0;
        while (pos < path.Length) {
            var m = rx.Match(path, pos);
            if (!m.Success || m.Length == 0) throw new BridgeException("Path not readable starting at: " + path.Substring(pos));
            object[] parm = new object[0];
            if (m.Groups[2].Success) {
                string inner = m.Groups[3].Value.Trim();
                parm = inner.Length == 0 ? new object[0] : ToList(json.DeserializeObject("[" + inner + "]"));
            }
            r.Add(new KeyValuePair<string, object[]>(m.Groups[1].Value, parm));
            pos = m.Index + m.Length;
        }
        return r;
    }

    static object FormatValue(object v, int depth)
    {
        if (v == null || v is string || v is bool || v.GetType().IsPrimitive || v is decimal) return v;
        if (v is DateTime) return ((DateTime)v).ToString("o");
        if (v is Array) {
            var l = new List<object>(); foreach (object x in (Array)v) l.Add(FormatValue(x, depth + 1)); return l;
        }
        if (Marshal.IsComObject(v)) {
            var r = new Dictionary<string, object> { { "_com", true } };
            foreach (string p in new[] { "Name", "Count", "Type", "DisplayName", "FullName" }) {
                try { r[p] = FormatValue(v.GetType().InvokeMember(p, BindingFlags.GetProperty, null, v, null), depth + 1); } catch { }
            }
            return r;
        }
        return v.ToString();
    }
}
