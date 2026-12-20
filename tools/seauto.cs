// Controls the running Solid Edge instance via its COM automation interface (SolidEdge.Application).
// Usage: seauto.exe info | image <output.png> [width height] | command <id>
using System;
using System.Runtime.InteropServices;

class SeAuto
{
    static int Main(string[] a)
    {
        dynamic app;
        try { app = Marshal.GetActiveObject("SolidEdge.Application"); }
        catch (Exception e) { Console.Error.WriteLine("Solid Edge unreachable: " + e.Message); return 1; }
        string cmd = a.Length > 0 ? a[0] : "info";
        if (cmd == "info") {
            Console.WriteLine("Version: " + app.Version);
            Console.WriteLine("Documents: " + app.Documents.Count);
            if (app.Documents.Count > 0) Console.WriteLine("Active: " + app.ActiveDocument.Name);
        } else if (cmd == "image") {
            dynamic view = app.ActiveWindow.View;
            if (a.Length > 3) view.SaveAsImage(a[1], int.Parse(a[2]), int.Parse(a[3]));
            else view.SaveAsImage(a[1]);
            Console.WriteLine("saved: " + a[1]);
        } else if (cmd == "command") {
            app.StartCommand(int.Parse(a[1]));
            Console.WriteLine("started: " + a[1]);
        }
        return 0;
    }
}
