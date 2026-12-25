// "Make log" in the NBTemu window: one zip with everything that helps to find out what went wrong, in the folder logs.
// No BMW files go in.  The Windows user name, the computer name and VINs are taken out of the texts.
using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using Microsoft.Win32;

public static class NbtReport {
    const int Most = 4 << 20;                                     // of each log: the start and the end, 4 MB together
    [StructLayout(LayoutKind.Sequential)] class MemStatus { public uint Length = 64, Load; public ulong Total, Free, a, b, c, d, e; }
    [DllImport("kernel32.dll")] static extern bool GlobalMemoryStatusEx([In, Out] MemStatus m);

    public static string Version(string root) { try { return File.ReadAllText(Path.Combine(root, "VERSION")).Trim(); } catch { return "unknown"; } }

    /* state = lines about the running emulator, picture = PNG of the window or null; returns the path of the zip */
    public static string Make(string root, string state, byte[] picture) {
        string dir = Path.Combine(root, "logs"), live = Path.Combine(root, "runner", "live"); Directory.CreateDirectory(dir);
        string name = Path.Combine(dir, "NBTemu-log-" + DateTime.Now.ToString("yyyyMMdd-HHmmss") + ".zip"), part = name + ".part";
        var files = new List<string>();
        foreach (var f in new[] { "console.log", "console-stuck.log", "stuck.txt", "one-core.txt", "qemu.txt", "qemu-first.txt", "nbtemu-host.log", "serial-ser3.log", "serial-ser4.log", "hud.log" }) files.Add(Path.Combine(live, f));
        files.Add(Path.Combine(root, "disk", "install.log"));
        using (var z = new ZipArchive(File.Create(part), ZipArchiveMode.Create)) {
            var list = new StringBuilder();
            foreach (var f in files) {
                string n = Path.GetFileName(f);
                if (!File.Exists(f)) { list.Append("  " + n + ": not there\r\n"); continue; }
                try {
                    string t = Read(f, n == "hud.log" ? Most / 16 : Most);
                    list.Append("  " + n + ": " + new FileInfo(f).Length + " bytes, " + File.GetLastWriteTime(f).ToString("yyyy-MM-dd HH:mm:ss") + "\r\n"); Add(z, n, Encoding.UTF8.GetBytes(Clean(t)));
                } catch (Exception e) { list.Append("  " + n + ": " + e.Message + "\r\n"); }
            }
            if (picture != null) Add(z, "window.png", picture);
            Add(z, "report.txt", Encoding.UTF8.GetBytes(Clean("NBTemu " + Version(root) + "\r\nMade " + DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss") + "\r\n\r\n" + Computer(root) + "\r\n" + state + "\r\nFiles\r\n" + list)));
        }
        File.Move(part, name); return name;
    }
    static void Add(ZipArchive z, string name, byte[] b) { using (var s = z.CreateEntry(name).Open()) s.Write(b, 0, b.Length); }
    static string Read(string path, int most) {
        using (var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
            if (f.Length <= most) return Part(f, 0, (int)f.Length);
            return Part(f, 0, most / 4) + "\r\n\r\n[... " + (f.Length - most) + " bytes left out ...]\r\n\r\n" + Part(f, f.Length - most * 3L / 4, most / 4 * 3);
        }
    }
    static string Part(FileStream f, long at, int n) {
        var b = new byte[n]; int got = 0; f.Seek(at, SeekOrigin.Begin);
        while (got < n) { int r = f.Read(b, got, n - got); if (r <= 0) break; got += r; }
        return Encoding.UTF8.GetString(b, 0, got);
    }
    public static string Clean(string t) {
        t = Regex.Replace(t, @"([\\/]Users[\\/]+)[^\\/\r\n""]+", "$1(user)", RegexOptions.IgnoreCase);
        foreach (var w in new[] { new[] { Environment.UserName, "(user)" }, new[] { Environment.MachineName, "(computer)" } })
            if (w[0].Length >= 3) t = Regex.Replace(t, @"(?<!\w)" + Regex.Escape(w[0]) + @"(?!\w)", w[1], RegexOptions.IgnoreCase);
        return Regex.Replace(t, @"(?<![A-Za-z0-9])W[BM][A-Z][A-HJ-NPR-Z0-9]{14}(?![A-Za-z0-9])", "(VIN)", RegexOptions.IgnoreCase);
    }
    static string Reg(string key, string value) { try { using (var k = Registry.LocalMachine.OpenSubKey(key)) return k == null ? "" : Convert.ToString(k.GetValue(value)).Trim(); } catch { return ""; } }
    static string Computer(string root) {
        const string nt = @"SOFTWARE\Microsoft\Windows NT\CurrentVersion", cpu = @"HARDWARE\DESCRIPTION\System\CentralProcessor\0", gpu = @"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}\";
        var s = new StringBuilder("Computer\r\n"); int build; int.TryParse(Reg(nt, "CurrentBuildNumber"), out build);
        s.Append("  Windows: " + (build >= 22000 ? "11" : "10") + " " + Reg(nt, "EditionID") + " " + Reg(nt, "DisplayVersion") + ", build " + build + "." + Reg(nt, "UBR") + "\r\n");      // ProductName still says 10 on Windows 11
        s.Append("  Processor: " + Reg(cpu, "ProcessorNameString") + " (" + Reg(cpu, "Identifier") + "), " + Environment.ProcessorCount + " threads\r\n");
        var m = new MemStatus(); if (GlobalMemoryStatusEx(m)) s.Append("  Memory: " + (m.Total >> 20) + " MB, " + (m.Free >> 20) + " MB free\r\n");
        for (int i = 0; i < 4; i++) { string g = Reg(gpu + i.ToString("0000"), "DriverDesc"); if (g != "") s.Append("  Graphics: " + g + ", driver " + Reg(gpu + i.ToString("0000"), "DriverVersion") + "\r\n"); }
        try { s.Append("  Free disk space: " + (new DriveInfo(Path.GetPathRoot(root)).AvailableFreeSpace >> 30) + " GB\r\n"); } catch { }
        return s.ToString();
    }
}
