// NBTemu USB: presents a Windows drive or folder to the emulated NBT as a USB stick.
//  - FatImage builds a read-only virtual FAT32 disk (MBR + one partition) from a directory tree; file data is
//    read from the real files on demand, so any size works and the host file system does not matter.
//  - NbdServer serves that disk to QEMU over the NBD protocol (127.0.0.1), QemuQmp hot-plugs it as a
//    usb-storage device on the emulated EHCI controller.
// C# 5 (Windows PowerShell's Add-Type compiler).
using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public class FatImage {
    class Node { public string Path; public bool Dir; public long Size; public DateTime Time; public string Long, Short;
                 public List<Node> Kids = new List<Node>(); public Node Parent; public uint Cluster; public uint Clusters; public byte[] DirData; }
    class Extent { public uint Start, Count; public Node N; }
    const int SecSize = 512;
    public const long PartStart = 2048;                 // partition LBA
    const int Reserved = 32;
    uint secPerClus, clusBytes, totalClus, fatSecs, partSecs; long dataStartLba;   // LBA relative to disk start
    readonly List<Extent> ext = new List<Extent>();
    readonly Node root; public long DiskBytes; public int Files, Dirs; public string Label;
    readonly Dictionary<string, FileStream> open = new Dictionary<string, FileStream>();
    DateTime lastUse = DateTime.MinValue;
    /* closes the cached file handles after a few idle seconds, so Windows can still eject the real stick */
    public void CloseIdle() { lock (open) if (open.Count > 0 && (DateTime.Now - lastUse).TotalSeconds > 3) { foreach (var v in open.Values) v.Dispose(); open.Clear(); } }

    public FatImage(string dir, string label) {
        Label = label;
        root = new Node { Path = dir, Dir = true, Time = DateTime.Now };
        Scan(root, 0);
        long data = 0; Measure(root, ref data);
        clusBytes = data > (32L << 30) ? 32768u : data > (8L << 30) ? 16384u : 4096u;
        secPerClus = clusBytes / SecSize;
        // assign clusters: directories first (breadth first), then files
        uint next = 2; var q = new Queue<Node>(); q.Enqueue(root);
        var files = new List<Node>();
        while (q.Count > 0) {
            var n = q.Dequeue(); BuildDir(n);                 // DirData size known after BuildDir (needs child clusters later)
            n.Clusters = (uint)Math.Max(1, (n.DirData.Length + clusBytes - 1) / clusBytes); n.Cluster = next; next += n.Clusters;
            ext.Add(new Extent { Start = n.Cluster, Count = n.Clusters, N = n });
            foreach (var k in n.Kids) if (k.Dir) q.Enqueue(k); else files.Add(k);
        }
        foreach (var f in files) {
            f.Clusters = (uint)((f.Size + clusBytes - 1) / clusBytes);
            if (f.Clusters == 0) { f.Cluster = 0; continue; }
            f.Cluster = next; next += f.Clusters; ext.Add(new Extent { Start = f.Cluster, Count = f.Clusters, N = f });
        }
        // directory entries refer to the clusters: build them again now that every cluster is known
        foreach (var e in ext) if (e.N.Dir) BuildDir(e.N);
        totalClus = Math.Max(next - 2 + 1024, 70000);       // >= 65525 clusters, or it would be FAT16 by definition
        fatSecs = (uint)(((totalClus + 2) * 4 + SecSize - 1) / SecSize);
        partSecs = (uint)(Reserved + 2 * fatSecs + (long)totalClus * secPerClus);
        dataStartLba = PartStart + Reserved + 2 * fatSecs;
        DiskBytes = (PartStart + partSecs) * (long)SecSize;
    }

    void Scan(Node n, int depth) {
        if (depth > 12) return;
        string[] dirs = new string[0], fls = new string[0];
        try { dirs = Directory.GetDirectories(n.Path); fls = Directory.GetFiles(n.Path); } catch { }
        Array.Sort(dirs, StringComparer.OrdinalIgnoreCase); Array.Sort(fls, StringComparer.OrdinalIgnoreCase);
        foreach (var d in dirs) {
            var di = new DirectoryInfo(d);
            if ((di.Attributes & (FileAttributes.Hidden | FileAttributes.System)) != 0) continue;
            var k = new Node { Path = d, Dir = true, Long = di.Name, Time = di.LastWriteTime, Parent = n };
            n.Kids.Add(k); Dirs++; Scan(k, depth + 1);
        }
        foreach (var f in fls) {
            var fi = new FileInfo(f);
            if ((fi.Attributes & (FileAttributes.Hidden | FileAttributes.System)) != 0) continue;
            if (fi.Length >= 0xFFFFFFFFL) continue;          // FAT32 limit
            n.Kids.Add(new Node { Path = f, Dir = false, Size = fi.Length, Long = fi.Name, Time = fi.LastWriteTime, Parent = n }); Files++;
        }
        // 8.3 names, unique within the directory
        var used = new HashSet<string>();
        foreach (var k in n.Kids) k.Short = ShortName(k.Long, used);
    }
    void Measure(Node n, ref long data) { foreach (var k in n.Kids) { if (k.Dir) Measure(k, ref data); else data += k.Size; } }

    static string Clean(string s, int max) {
        var sb = new StringBuilder();
        foreach (char c0 in s.ToUpperInvariant()) {
            char c = c0;
            if (c == ' ' || c == '.') continue;
            if (c > 127 || "\"*+,/:;<=>?[\\]|".IndexOf(c) >= 0) c = '_';
            sb.Append(c); if (sb.Length >= max) break;
        }
        return sb.ToString();
    }
    static string ShortName(string name, HashSet<string> used) {
        int dot = name.LastIndexOf('.');
        string b = Clean(dot > 0 ? name.Substring(0, dot) : name, 8), x = dot > 0 ? Clean(name.Substring(dot + 1), 3) : "";
        if (b == "") b = "_";
        string cand = b.PadRight(8) + x.PadRight(3);
        bool needTail = !(name.ToUpperInvariant() == (x == "" ? b : b + "." + x)) || used.Contains(cand);
        for (int i = 1; needTail && i < 1000000; i++) {
            string t = "~" + i; string bb = b.Length + t.Length > 8 ? b.Substring(0, 8 - t.Length) : b;
            cand = (bb + t).PadRight(8) + x.PadRight(3);
            if (!used.Contains(cand)) break;
        }
        used.Add(cand); return cand;
    }
    static byte Checksum(string sn) { byte s = 0; foreach (char c in sn) s = (byte)((((s & 1) << 7) | (s >> 1)) + (byte)c); return s; }
    static void PutTime(byte[] b, int o, DateTime t) {
        if (t.Year < 1980) t = new DateTime(1980, 1, 1);
        ushort tm = (ushort)((t.Hour << 11) | (t.Minute << 5) | (t.Second / 2)), dt = (ushort)(((t.Year - 1980) << 9) | (t.Month << 5) | t.Day);
        BitConverter.GetBytes(tm).CopyTo(b, o + 14); BitConverter.GetBytes(dt).CopyTo(b, o + 16); BitConverter.GetBytes(dt).CopyTo(b, o + 18);
        BitConverter.GetBytes(tm).CopyTo(b, o + 22); BitConverter.GetBytes(dt).CopyTo(b, o + 24);
    }
    static void Entry(List<byte[]> ents, string sn, byte attr, uint clus, uint size, DateTime t) {
        var e = new byte[32]; Encoding.ASCII.GetBytes(sn).CopyTo(e, 0); e[11] = attr;
        PutTime(e, 0, t);
        BitConverter.GetBytes((ushort)(clus >> 16)).CopyTo(e, 20); BitConverter.GetBytes((ushort)clus).CopyTo(e, 26);
        BitConverter.GetBytes(size).CopyTo(e, 28); ents.Add(e);
    }
    void BuildDir(Node n) {
        var ents = new List<byte[]>();
        if (n == root) { var v = new byte[32]; Encoding.ASCII.GetBytes(Label.PadRight(11).Substring(0, 11)).CopyTo(v, 0); v[11] = 0x08; ents.Add(v); }
        else {
            Entry(ents, ".          ", 0x10, n.Cluster, 0, n.Time);
            Entry(ents, "..         ", 0x10, n.Parent == root ? 0 : n.Parent.Cluster, 0, n.Time);
        }
        foreach (var k in n.Kids) {
            // long name entries (always, keeps case and characters)
            string ln = k.Long; int parts = (ln.Length + 12) / 13; byte ck = Checksum(k.Short);
            for (int p = parts; p >= 1; p--) {
                var e = new byte[32]; e[0] = (byte)(p | (p == parts ? 0x40 : 0)); e[11] = 0x0F; e[13] = ck;
                int[] pos = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
                for (int i = 0; i < 13; i++) {
                    int ci = (p - 1) * 13 + i; ushort ch = ci < ln.Length ? ln[ci] : ci == ln.Length ? (ushort)0 : (ushort)0xFFFF;
                    BitConverter.GetBytes(ch).CopyTo(e, pos[i]);
                }
                ents.Add(e);
            }
            Entry(ents, k.Short, (byte)(k.Dir ? 0x10 : 0x01), k.Cluster, k.Dir ? 0 : (uint)k.Size, k.Time);
        }
        var b = new byte[Math.Max(ents.Count * 32 + 32, (int)Math.Max(clusBytes, 512))];
        for (int i = 0; i < ents.Count; i++) ents[i].CopyTo(b, i * 32);
        if (n.DirData == null || n.DirData.Length != b.Length) n.DirData = b; else Buffer.BlockCopy(b, 0, n.DirData, 0, b.Length);
        if (clusBytes != 0 && n.DirData.Length % clusBytes != 0) { var bb = new byte[(n.DirData.Length + clusBytes - 1) / clusBytes * clusBytes]; n.DirData.CopyTo(bb, 0); n.DirData = bb; }
    }

    Extent Find(uint c) {
        int lo = 0, hi = ext.Count - 1;
        while (lo <= hi) { int m = (lo + hi) / 2; var e = ext[m]; if (c < e.Start) hi = m - 1; else if (c >= e.Start + e.Count) lo = m + 1; else return e; }
        return null;
    }

    void Sector(long lba, byte[] buf, int o) {
        Array.Clear(buf, o, SecSize);
        if (lba == 0) {                                       // MBR
            buf[o + 446 + 4] = 0x0C;
            BitConverter.GetBytes((uint)PartStart).CopyTo(buf, o + 446 + 8); BitConverter.GetBytes(partSecs).CopyTo(buf, o + 446 + 12);
            buf[o + 446] = 0x00; buf[o + 446 + 1] = 0xFE; buf[o + 446 + 2] = 0xFF; buf[o + 446 + 3] = 0xFF; buf[o + 446 + 5] = 0xFE; buf[o + 446 + 6] = 0xFF; buf[o + 446 + 7] = 0xFF;
            buf[o + 510] = 0x55; buf[o + 511] = 0xAA; return;
        }
        if (lba < PartStart) return;
        long rel = lba - PartStart;
        if (rel == 0 || rel == 6) { Boot(buf, o); return; }
        if (rel == 1 || rel == 7) {                           // FSInfo
            BitConverter.GetBytes(0x41615252u).CopyTo(buf, o); BitConverter.GetBytes(0x61417272u).CopyTo(buf, o + 484);
            BitConverter.GetBytes(0xFFFFFFFFu).CopyTo(buf, o + 488); BitConverter.GetBytes(0xFFFFFFFFu).CopyTo(buf, o + 492);
            buf[o + 510] = 0x55; buf[o + 511] = 0xAA; return;
        }
        if (rel < Reserved) return;
        long fs = rel - Reserved;
        if (fs < 2L * fatSecs) {                               // FAT (both copies identical)
            long idx0 = (fs % fatSecs) * (SecSize / 4);
            for (int i = 0; i < SecSize / 4; i++) {
                long c = idx0 + i; uint v = 0;
                if (c == 0) v = 0x0FFFFFF8; else if (c == 1) v = 0x0FFFFFFF;
                else if (c < totalClus + 2) { var e = Find((uint)c); if (e != null) v = c + 1 < e.Start + e.Count ? (uint)(c + 1) : 0x0FFFFFFF; }
                BitConverter.GetBytes(v).CopyTo(buf, o + i * 4);
            }
            return;
        }
        long ds = lba - dataStartLba; uint clus = (uint)(ds / secPerClus + 2); int inSec = (int)(ds % secPerClus);
        var x = Find(clus); if (x == null) return;
        long off = (long)(clus - x.Start) * clusBytes + inSec * SecSize;
        if (x.N.Dir) { if (off < x.N.DirData.Length) Buffer.BlockCopy(x.N.DirData, (int)off, buf, o, (int)Math.Min(SecSize, x.N.DirData.Length - off)); return; }
        ReadFile(x.N, off, buf, o, SecSize);
    }
    void Boot(byte[] b, int o) {
        b[o] = 0xEB; b[o + 1] = 0x58; b[o + 2] = 0x90; Encoding.ASCII.GetBytes("NBTEMU  ").CopyTo(b, o + 3);
        BitConverter.GetBytes((ushort)SecSize).CopyTo(b, o + 11); b[o + 13] = (byte)secPerClus;
        BitConverter.GetBytes((ushort)Reserved).CopyTo(b, o + 14); b[o + 16] = 2;
        b[o + 21] = 0xF8; BitConverter.GetBytes((ushort)63).CopyTo(b, o + 24); BitConverter.GetBytes((ushort)255).CopyTo(b, o + 26);
        BitConverter.GetBytes((uint)PartStart).CopyTo(b, o + 28); BitConverter.GetBytes(partSecs).CopyTo(b, o + 32);
        BitConverter.GetBytes(fatSecs).CopyTo(b, o + 36); BitConverter.GetBytes(2u).CopyTo(b, o + 44);
        BitConverter.GetBytes((ushort)1).CopyTo(b, o + 48); BitConverter.GetBytes((ushort)6).CopyTo(b, o + 50);
        b[o + 64] = 0x80; b[o + 66] = 0x29; BitConverter.GetBytes(0x4E42540Au).CopyTo(b, o + 67);
        Encoding.ASCII.GetBytes(Label.PadRight(11).Substring(0, 11)).CopyTo(b, o + 71); Encoding.ASCII.GetBytes("FAT32   ").CopyTo(b, o + 82);
        b[o + 510] = 0x55; b[o + 511] = 0xAA;
    }
    void ReadFile(Node n, long off, byte[] buf, int o, int len) {
        if (off >= n.Size) return;
        lock (open) {
            lastUse = DateTime.Now;
            FileStream f;
            if (!open.TryGetValue(n.Path, out f)) {
                if (open.Count > 16) { foreach (var v in open.Values) v.Dispose(); open.Clear(); }
                try { f = new FileStream(n.Path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete); } catch { return; }
                open[n.Path] = f;
            }
            try { f.Seek(off, SeekOrigin.Begin); int got = 0, want = (int)Math.Min(len, n.Size - off); while (got < want) { int r = f.Read(buf, o + got, want - got); if (r <= 0) break; got += r; } } catch { }
        }
    }
    public void Read(long offset, byte[] buf, int len) {
        long lba = offset / SecSize; int skip = (int)(offset % SecSize), done = 0; var sec = new byte[SecSize];
        while (done < len) {
            if (skip == 0 && lba >= dataStartLba && len - done >= SecSize) {      /* fast path: file data in one read */
                long ds = lba - dataStartLba; uint clus = (uint)(ds / secPerClus + 2); var x = Find(clus);
                if (x != null && !x.N.Dir) {
                    long off = (long)(clus - x.Start) * clusBytes + (ds % secPerClus) * SecSize;
                    long extEnd = (long)x.Count * clusBytes;
                    int n = (int)Math.Min((len - done) / SecSize * (long)SecSize, extEnd - off);
                    Array.Clear(buf, done, n); ReadFile(x.N, off, buf, done, n);
                    done += n; lba += n / SecSize; continue;
                }
            }
            Sector(lba, sec, 0); int m = Math.Min(SecSize - skip, len - done); Buffer.BlockCopy(sec, skip, buf, done, m); done += m; skip = 0; lba++;
        }
    }
    public void Close() { lock (open) { foreach (var v in open.Values) v.Dispose(); open.Clear(); } }
}

/* minimal read-only NBD server (fixed newstyle negotiation, simple replies) */
public class NbdServer {
    readonly FatImage img; readonly TcpListener lis; public readonly int Port; volatile bool stop;
    public NbdServer(FatImage img) {
        this.img = img; lis = new TcpListener(IPAddress.Loopback, 0); lis.Start(); Port = ((IPEndPoint)lis.LocalEndpoint).Port;
        var t = new Thread(Run) { IsBackground = true }; t.Start();
    }
    public void Stop() { stop = true; try { lis.Stop(); } catch { } img.Close(); }
    static void W64(Stream s, ulong v) { var b = BitConverter.GetBytes(v); Array.Reverse(b); s.Write(b, 0, 8); }
    static void W32(Stream s, uint v) { var b = BitConverter.GetBytes(v); Array.Reverse(b); s.Write(b, 0, 4); }
    static void W16(Stream s, ushort v) { var b = BitConverter.GetBytes(v); Array.Reverse(b); s.Write(b, 0, 2); }
    static byte[] R(Stream s, int n) { var b = new byte[n]; int g = 0; while (g < n) { int r = s.Read(b, g, n - g); if (r <= 0) throw new IOException("closed"); g += r; } return b; }
    static uint R32(Stream s) { var b = R(s, 4); Array.Reverse(b); return BitConverter.ToUInt32(b, 0); }
    static ulong R64(Stream s) { var b = R(s, 8); Array.Reverse(b); return BitConverter.ToUInt64(b, 0); }
    void Run() {
        while (!stop) {
            TcpClient c; try { c = lis.AcceptTcpClient(); } catch { return; }
            var t = new Thread(() => Serve(c)) { IsBackground = true }; t.Start();
        }
    }
    void OptReply(Stream s, uint opt, uint type, byte[] data) {
        W64(s, 0x3e889045565a9UL); W32(s, opt); W32(s, type); W32(s, (uint)(data == null ? 0 : data.Length)); if (data != null) s.Write(data, 0, data.Length);
    }
    byte[] InfoExport() { var m = new MemoryStream(); W16(m, 0); W64(m, (ulong)img.DiskBytes); W16(m, 1 | 2 | 4 /* has flags, read only, flush */); return m.ToArray(); }
    void Serve(TcpClient c) {
        try {
            c.NoDelay = true; var s = c.GetStream();
            s.Write(Encoding.ASCII.GetBytes("NBDMAGIC"), 0, 8); W64(s, 0x49484156454F5054UL); W16(s, 1 /* fixed newstyle */);
            R32(s);                                                    // client flags
            while (true) {                                             // option haggling
                ulong magic = R64(s); uint opt = R32(s), len = R32(s); var data = R(s, (int)len);
                if (opt == 1) {                                        // EXPORT_NAME
                    W64(s, (ulong)img.DiskBytes); W16(s, 1 | 2 | 4); s.Write(new byte[124], 0, 124); break;
                }
                if (opt == 7 || opt == 6) {                            // GO / INFO
                    OptReply(s, opt, 3 /* INFO */, InfoExport()); OptReply(s, opt, 1 /* ACK */, null);
                    if (opt == 7) break; continue;
                }
                if (opt == 2) { OptReply(s, opt, 1, null); c.Close(); return; }   // ABORT
                OptReply(s, opt, 0x80000001u /* ERR_UNSUP */, null);
            }
            var buf = new byte[1 << 20];
            while (true) {                                             // transmission
                uint magic = R32(s); var fl = R(s, 2); var ty = R(s, 2); var handle = R(s, 8); ulong off = R64(s); uint len = R32(s);
                int type = ty[0] << 8 | ty[1];
                if (type == 2) break;                                  // DISC
                uint err = 0; byte[] payload = null;
                if (type == 0) {                                       // READ
                    if (len > buf.Length) buf = new byte[len];
                    try { img.Read((long)off, buf, (int)len); } catch { err = 5; }
                    payload = buf;
                } else if (type == 1) { R(s, (int)len); err = 1; }     // WRITE -> EPERM (read only)
                else if (type == 3 || type == 4) err = 0;             // FLUSH / TRIM
                else err = 22;
                W32(s, 0x67446698u); W32(s, err); s.Write(handle, 0, 8);
                if (type == 0 && err == 0) s.Write(payload, 0, (int)len);
            }
            c.Close();
        } catch { try { c.Close(); } catch { } }
    }
}

/* QEMU QMP client for USB hot plug */
public class QemuQmp {
    readonly int port; TcpClient c; StreamReader rd; Stream s; public string Last = "";
    public QemuQmp(int port) { this.port = port; }
    bool Connect() {
        if (c != null && c.Connected) return true;
        try {
            c = new TcpClient(); c.Connect("127.0.0.1", port); s = c.GetStream(); rd = new StreamReader(s, Encoding.UTF8);
            rd.ReadLine();
            var b = Encoding.UTF8.GetBytes("{\"execute\":\"qmp_capabilities\"}\n"); s.Write(b, 0, b.Length);
            while (true) { var l = rd.ReadLine(); if (l == null) { c = null; return false; } if (l.StartsWith("{\"return\"")) return true; }
        } catch { c = null; return false; }
    }
    public string Cmd(string json) {
        lock (this) {
            try {
                if (c == null && !Connect()) return Last = "error: no QMP connection";
                var b = Encoding.UTF8.GetBytes(json + "\n"); s.Write(b, 0, b.Length);
                while (true) { var l = rd.ReadLine(); if (l == null) { c = null; return Last = "error: QMP closed"; }
                               if (l.StartsWith("{\"return\"") || l.StartsWith("{\"error\"")) return Last = l; }
            } catch (Exception e) { c = null; return Last = "error: " + e.Message; }
        }
    }
}

/* one plugged stick */
public class UsbStick {
    public string Source, Id; public FatImage Img; public NbdServer Nbd; public string Result;
    static int counter;
    public static UsbStick Plug(QemuQmp q, string dir, string label) {
        var u = new UsbStick { Source = dir, Id = "usb" + (++counter) };
        u.Img = new FatImage(dir, label); u.Nbd = new NbdServer(u.Img);
        string r1 = q.Cmd("{\"execute\":\"blockdev-add\",\"arguments\":{\"driver\":\"nbd\",\"node-name\":\"" + u.Id + "\",\"read-only\":true," +
                          "\"server\":{\"type\":\"inet\",\"host\":\"127.0.0.1\",\"port\":\"" + u.Nbd.Port + "\"}}}");
        string r2 = q.Cmd("{\"execute\":\"device_add\",\"arguments\":{\"driver\":\"usb-storage\",\"bus\":\"ehci.0\",\"drive\":\"" + u.Id +
                          "\",\"id\":\"" + u.Id + "dev\",\"removable\":true}}");
        u.Result = r1 + " / " + r2; return u;
    }
    public void Unplug(QemuQmp q) {
        q.Cmd("{\"execute\":\"device_del\",\"arguments\":{\"id\":\"" + Id + "dev\"}}");
        for (int i = 0; i < 20; i++) {          /* the device goes away asynchronously; the node is busy until then */
            Thread.Sleep(250);
            if (!q.Cmd("{\"execute\":\"blockdev-del\",\"arguments\":{\"node-name\":\"" + Id + "\"}}").Contains("error")) break;
        }
        Nbd.Stop();
    }
}

/* plays the guest's audio: emu-live copies emu-ioamp's 48 kHz s16 stereo mix to the live disk
   (0x500000 header "NBTA" rate, ringframes, wpos; 0x510000 ring), this feeds it to waveOut with ~80-150 ms latency */
public class NbtAudio {
    [StructLayout(LayoutKind.Sequential)] struct WAVEFORMATEX { public ushort tag, ch; public uint rate, bps; public ushort align, bits, cb; }
    [DllImport("winmm.dll")] static extern int waveOutOpen(out IntPtr h, uint dev, ref WAVEFORMATEX f, IntPtr cb, IntPtr inst, uint flags);
    [DllImport("winmm.dll")] static extern int waveOutPrepareHeader(IntPtr h, IntPtr hdr, int size);
    [DllImport("winmm.dll")] static extern int waveOutUnprepareHeader(IntPtr h, IntPtr hdr, int size);
    [DllImport("winmm.dll")] static extern int waveOutWrite(IntPtr h, IntPtr hdr, int size);
    [DllImport("winmm.dll")] static extern int waveOutReset(IntPtr h);
    [DllImport("winmm.dll")] static extern int waveOutClose(IntPtr h);
    const long HDR = 0x500000, DATA = 0x510000; const int NBUF = 16, BUFFR = 480;
    readonly string disk; volatile bool stop; public volatile bool Muted; public string State = "no audio yet";
    public long Frames; public double Level;
    public readonly NbtAux Aux = new NbtAux(); public volatile bool AuxActive; public string ActiveLabels = "";
    public NbtAudio(string disk) { this.disk = disk; var t = new Thread(Run) { IsBackground = true, Priority = ThreadPriority.AboveNormal }; t.Start(); }
    public void Stop() { stop = true; }
    void Run() {
        FileStream fs = null; IntPtr wo = IntPtr.Zero; uint rate = 0, ringFr = 0, rd = 0; bool synced = false;
        int hsz = IntPtr.Size == 8 ? 48 : 32, flOff = IntPtr.Size == 8 ? 24 : 16;
        IntPtr[] hdr = new IntPtr[NBUF]; IntPtr[] dat = new IntPtr[NBUF]; bool[] busy = new bool[NBUF];
        var fifo = new short[48000 * 2 * 2]; int fh = 0, fn = 0;   /* fifo of interleaved samples (2 s) */
        var h = new byte[512]; var blk = new byte[0x40000 * 4]; var pcm = new short[BUFFR * 2];
        while (!stop) {
            Thread.Sleep(5);
            try {
                if (fs == null) fs = new FileStream(disk, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete, 4096, FileOptions.RandomAccess);
                fs.Seek(HDR, SeekOrigin.Begin); if (fs.Read(h, 0, 512) != 512) continue;
                if (h[0] != 'N' || h[1] != 'B' || h[2] != 'T' || h[3] != 'A') continue;
                uint r = BitConverter.ToUInt32(h, 4), rf = BitConverter.ToUInt32(h, 8), wp = BitConverter.ToUInt32(h, 12);
                {   /* active audio connections (labels) -> is an AUX connection up? */
                    uint nl = BitConverter.ToUInt32(h, 16); bool aux = false; var sbl = new StringBuilder();
                    for (int i = 0; i < nl && i < 16; i++) { int lb = BitConverter.ToUInt16(h, 20 + 2 * i); sbl.Append(i > 0 ? " " : "").Append("0x" + lb.ToString("x3")); if (NbtAux.Labels.Contains(lb)) aux = true; }
                    AuxActive = aux; ActiveLabels = sbl.ToString();
                }
                if (r < 8000 || r > 192000 || rf == 0 || rf > 0x40000) continue;
                if (wo == IntPtr.Zero || r != rate) {
                    if (wo != IntPtr.Zero) { waveOutReset(wo); for (int i = 0; i < NBUF; i++) waveOutUnprepareHeader(wo, hdr[i], hsz); waveOutClose(wo); wo = IntPtr.Zero; }
                    var f = new WAVEFORMATEX { tag = 1, ch = 2, rate = r, bits = 16, align = 4, bps = r * 4, cb = 0 };
                    if (waveOutOpen(out wo, 0xFFFFFFFF, ref f, IntPtr.Zero, IntPtr.Zero, 0) != 0) { State = "no audio device"; wo = IntPtr.Zero; Thread.Sleep(2000); continue; }
                    for (int i = 0; i < NBUF; i++) {
                        if (hdr[i] == IntPtr.Zero) { hdr[i] = Marshal.AllocHGlobal(hsz); dat[i] = Marshal.AllocHGlobal(BUFFR * 4); }
                        for (int k = 0; k < hsz; k += 4) Marshal.WriteInt32(hdr[i], k, 0);
                        Marshal.WriteIntPtr(hdr[i], 0, dat[i]); Marshal.WriteInt32(hdr[i], IntPtr.Size, BUFFR * 4);
                        waveOutPrepareHeader(wo, hdr[i], hsz); busy[i] = false;
                    }
                    rate = r; State = "audio " + r + " Hz";
                }
                ringFr = rf;
                if (!synced || wp - rd > ringFr / 2) { rd = wp; synced = true; }      /* start / fell behind: jump to now */
                uint n = wp - rd; if (n > (uint)(blk.Length / 4)) n = (uint)(blk.Length / 4);
                if (n > 0) {
                    uint st = rd % ringFr, first = Math.Min(n, ringFr - st);
                    fs.Seek(DATA + (long)st * 4, SeekOrigin.Begin); ReadAll(fs, blk, 0, (int)first * 4);
                    if (first < n) { fs.Seek(DATA, SeekOrigin.Begin); ReadAll(fs, blk, (int)first * 4, (int)(n - first) * 4); }
                    rd += n; Frames += n;
                    double pk = 0;
                    for (int i = 0; i < n * 2; i++) {
                        short v = (short)(blk[2 * i] | blk[2 * i + 1] << 8); if (Math.Abs((int)v) > pk) pk = Math.Abs((int)v);
                        if (fn < fifo.Length) { fifo[(fh + fn) % fifo.Length] = v; fn++; }
                    }
                    Level = Level * 0.7 + pk / 32768.0 * 0.3;
                }
                int maxFifo = (int)rate * 2 * 15 / 100;                      /* > 150 ms buffered: drop the excess */
                if (fn > maxFifo) { int drop = (fn - maxFifo / 2) & ~1; fh = (fh + drop) % fifo.Length; fn -= drop; }
                int queued = 0;
                for (int i = 0; i < NBUF; i++) { if (busy[i] && (Marshal.ReadInt32(hdr[i], flOff) & 1) != 0) busy[i] = false; if (busy[i]) queued++; }
                for (int i = 0; i < NBUF && queued < 8; i++) {
                    if (busy[i]) continue;
                    if (fn < BUFFR * 2 && queued >= 3) break;                 /* enough queued: wait for real data */
                    for (int k = 0; k < BUFFR * 2; k++) {
                        short v = 0; if (fn > 0) { v = fifo[fh]; fh = (fh + 1) % fifo.Length; fn--; }
                        pcm[k] = v;
                    }
                    if (AuxActive && Aux.Mode != NbtAux.OFF) Aux.MixInto(pcm, BUFFR, (int)rate);
                    if (Muted) Array.Clear(pcm, 0, pcm.Length);
                    Marshal.Copy(pcm, 0, dat[i], BUFFR * 2);
                    Marshal.WriteInt32(hdr[i], flOff, 2);                    /* keep PREPARED, clear DONE */
                    waveOutWrite(wo, hdr[i], hsz); busy[i] = true; queued++;
                }
            } catch (IOException) { try { if (fs != null) fs.Dispose(); } catch { } fs = null; }
        }
        if (wo != IntPtr.Zero) { waveOutReset(wo); for (int i = 0; i < NBUF; i++) waveOutUnprepareHeader(wo, hdr[i], hsz); waveOutClose(wo); }
    }
    static void ReadAll(FileStream f, byte[] b, int o, int n) { int g = 0; while (g < n) { int r = f.Read(b, o + g, n - g); if (r <= 0) break; g += r; } }
}

/* USB sticks for the emulator: removable Windows drives are plugged in automatically, folders on request */
public class NbtUsbManager {
    readonly QemuQmp qmp; public readonly List<UsbStick> Sticks = new List<UsbStick>(); public string Status = "";
    public bool Auto = true; readonly HashSet<string> autoSeen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
    public NbtUsbManager(int qmpPort) {
        qmp = new QemuQmp(qmpPort);
        var t = new Thread(() => { Thread.Sleep(4000); while (true) { PollDrives(); Thread.Sleep(2000); } }) { IsBackground = true }; t.Start();
    }
    public string Summary() {
        lock (Sticks) {
            if (Sticks.Count == 0) return "no USB stick";
            var sb = new StringBuilder("USB: ");
            for (int i = 0; i < Sticks.Count; i++) { if (i > 0) sb.Append(", "); sb.Append(Sticks[i].Source); }
            return sb.ToString();
        }
    }
    public void PlugAsync(string dir, string label) {
        var t = new Thread(() => {
            try {
                Status = "USB: reading " + dir + " ...";
                var u = UsbStick.Plug(qmp, dir, label);
                if (u.Result.Contains("error")) {
                    Status = "USB: plug failed: " + u.Result; u.Nbd.Stop();
                    if (u.Result.Contains("QMP")) lock (autoSeen) autoSeen.Remove(dir);     /* emulator not up yet: retry */
                    return;
                }
                lock (Sticks) Sticks.Add(u);
                Status = string.Format("USB: {0} plugged in ({1} files, {2} folders)", dir, u.Img.Files, u.Img.Dirs);
            } catch (Exception e) { Status = "USB: " + e.Message; }
        }) { IsBackground = true };
        t.Start();
    }
    public void Eject(UsbStick u) {
        lock (Sticks) Sticks.Remove(u);
        var t = new Thread(() => { u.Unplug(qmp); Status = "USB: " + u.Source + " removed"; }) { IsBackground = true }; t.Start();
    }
    public void EjectAll() { List<UsbStick> l; lock (Sticks) l = new List<UsbStick>(Sticks); foreach (var u in l) Eject(u); }
    /* called every couple of seconds: follows removable drives coming and going */
    public void PollDrives() {
        var now = new HashSet<string>(StringComparer.OrdinalIgnoreCase); var labels = new Dictionary<string, string>();
        try {
            foreach (var d in DriveInfo.GetDrives()) {
                if (d.DriveType != DriveType.Removable) continue;
                bool ready = false; string lab = "";
                try { ready = d.IsReady; if (ready) lab = d.VolumeLabel; } catch { }
                if (ready) { now.Add(d.RootDirectory.FullName); labels[d.RootDirectory.FullName] = lab; }
            }
        } catch { return; }
        List<UsbStick> l; lock (Sticks) l = new List<UsbStick>(Sticks);
        foreach (var u in l) if (u.Source.Length == 3 && !now.Contains(u.Source)) Eject(u);
        foreach (var u in l) u.Img.CloseIdle();
        lock (autoSeen) foreach (var r in new List<string>(autoSeen)) if (!now.Contains(r)) autoSeen.Remove(r);
        if (!Auto) return;
        foreach (var r in now) {
            lock (autoSeen) { if (autoSeen.Contains(r)) continue; autoSeen.Add(r); }
            string lab = labels[r]; if (string.IsNullOrEmpty(lab)) lab = "USB " + r.Substring(0, 1);
            PlugAsync(r, LabelOf(lab));
        }
    }
    public static string LabelOf(string s) {
        var sb = new StringBuilder();
        foreach (char c in s.ToUpperInvariant()) if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '-') sb.Append(c);
        var r = sb.ToString(); if (r.Length > 11) r = r.Substring(0, 11); return r == "" ? "NBTUSB" : r;
    }
}

/* AUX input (the MMI-box path): while the head unit has an AUX connection in its HighSyncConnectionTable (emu-live
   publishes the active labels in the audio header, +16 u32 n, +20 u16 label[n]), host audio is mixed into the HU
   output, the way the real amplifier plays the analog AUX jack.  Source: a looping WAV file or a Windows recording
   device (Line-In, "Stereo Mix", a virtual cable...).  Labels: NBT_AUX_LABELS="0x...,0x..." overrides the default. */
public class NbtAux {
    [StructLayout(LayoutKind.Sequential)] struct WAVEFORMATEX { public ushort tag, ch; public uint rate, bps; public ushort align, bits, cb; }
    [DllImport("winmm.dll")] static extern int waveInOpen(out IntPtr h, uint dev, ref WAVEFORMATEX f, IntPtr cb, IntPtr inst, uint flags);
    [DllImport("winmm.dll")] static extern int waveInPrepareHeader(IntPtr h, IntPtr hdr, int size);
    [DllImport("winmm.dll")] static extern int waveInUnprepareHeader(IntPtr h, IntPtr hdr, int size);
    [DllImport("winmm.dll")] static extern int waveInAddBuffer(IntPtr h, IntPtr hdr, int size);
    [DllImport("winmm.dll")] static extern int waveInStart(IntPtr h);
    [DllImport("winmm.dll")] static extern int waveInReset(IntPtr h);
    [DllImport("winmm.dll")] static extern int waveInClose(IntPtr h);

    public static readonly HashSet<int> Labels = new HashSet<int>();
    public const int OFF = 0, WAV = 1, REC = 2;
    public volatile int Mode = OFF; public string Status = "AUX: off";
    readonly object lk = new object();
    short[] wav; int wavRate = 48000, wavCh = 2; double wavPos;               /* WAV source */
    IntPtr wi = IntPtr.Zero; IntPtr[] whdr = new IntPtr[8], wdat = new IntPtr[8];   /* recording source */
    short[] rfifo = new short[48000 * 2]; int rh, rn; const int RECFR = 960;

    static NbtAux() {
        string e = Environment.GetEnvironmentVariable("NBT_AUX_LABELS");
        if (string.IsNullOrEmpty(e)) e = DefaultLabels;
        foreach (string t in e.Split(new[] { ',', ' ', ';' }, StringSplitOptions.RemoveEmptyEntries)) {
            try { Labels.Add(Convert.ToInt32(t.Trim(), t.Trim().StartsWith("0x") ? 16 : 10)); } catch { }
        }
    }
    public const string DefaultLabels = "0x0bb";   /* "AUX vorn": HMI builds HighSyncConnection 0x0BB (EAudioSource 21) */

    public bool UseWav(string path) {
        try {
            var b = File.ReadAllBytes(path); int p = 12, fmt = 0, ch = 0, rate = 0, bits = 0; short[] data = null;
            if (b.Length < 44 || Encoding.ASCII.GetString(b, 0, 4) != "RIFF" || Encoding.ASCII.GetString(b, 8, 4) != "WAVE") { Status = "AUX: not a WAV file"; return false; }
            while (p + 8 <= b.Length) {
                string id = Encoding.ASCII.GetString(b, p, 4); int len = BitConverter.ToInt32(b, p + 4); int d = p + 8;
                if (len < 0 || d + len > b.Length) len = b.Length - d;
                if (id == "fmt ") { fmt = BitConverter.ToUInt16(b, d); ch = BitConverter.ToUInt16(b, d + 2); rate = BitConverter.ToInt32(b, d + 4); bits = BitConverter.ToUInt16(b, d + 14);
                                    if (fmt == 0xFFFE && len >= 26) fmt = BitConverter.ToUInt16(b, d + 24); }
                else if (id == "data" && ch > 0) {
                    int bps = bits / 8, n = len / (bps * ch); data = new short[n * ch];
                    for (int i = 0; i < n * ch; i++) {
                        int o = d + i * bps;
                        if (fmt == 1 && bits == 16) data[i] = BitConverter.ToInt16(b, o);
                        else if (fmt == 1 && bits == 24) data[i] = (short)((b[o + 1]) | (b[o + 2] << 8));
                        else if (fmt == 1 && bits == 8) data[i] = (short)((b[o] - 128) << 8);
                        else if (fmt == 3 && bits == 32) { float f = BitConverter.ToSingle(b, o); data[i] = (short)Math.Max(-32768, Math.Min(32767, f * 32767)); }
                        else { Status = "AUX: unsupported WAV (" + fmt + "/" + bits + " bit)"; return false; }
                    }
                }
                p = d + len + (len & 1);
            }
            if (data == null || rate <= 0) { Status = "AUX: WAV has no audio"; return false; }
            StopRec();
            lock (lk) { wav = data; wavRate = rate; wavCh = ch; wavPos = 0; }
            Mode = WAV; Status = "AUX: " + Path.GetFileName(path); return true;
        } catch (Exception ex) { Status = "AUX: " + ex.Message; return false; }
    }
    public bool UseRecordingDevice() {
        StopRec();
        var f = new WAVEFORMATEX { tag = 1, ch = 2, rate = 48000, bits = 16, align = 4, bps = 48000 * 4, cb = 0 };
        if (waveInOpen(out wi, 0xFFFFFFFF, ref f, IntPtr.Zero, IntPtr.Zero, 0) != 0) { wi = IntPtr.Zero; Status = "AUX: no recording device"; return false; }
        int hsz = IntPtr.Size == 8 ? 48 : 32;
        for (int i = 0; i < whdr.Length; i++) {
            whdr[i] = Marshal.AllocHGlobal(hsz); wdat[i] = Marshal.AllocHGlobal(RECFR * 4);
            for (int k = 0; k < hsz; k += 4) Marshal.WriteInt32(whdr[i], k, 0);
            Marshal.WriteIntPtr(whdr[i], 0, wdat[i]); Marshal.WriteInt32(whdr[i], IntPtr.Size, RECFR * 4);
            waveInPrepareHeader(wi, whdr[i], hsz); waveInAddBuffer(wi, whdr[i], hsz);
        }
        waveInStart(wi);
        lock (lk) { rh = rn = 0; }
        Mode = REC; Status = "AUX: recording device"; return true;
    }
    public void Off() { StopRec(); Mode = OFF; Status = "AUX: off"; }
    void StopRec() {
        if (wi == IntPtr.Zero) return;
        int hsz = IntPtr.Size == 8 ? 48 : 32; waveInReset(wi);
        for (int i = 0; i < whdr.Length; i++) { waveInUnprepareHeader(wi, whdr[i], hsz); Marshal.FreeHGlobal(whdr[i]); Marshal.FreeHGlobal(wdat[i]); }
        waveInClose(wi); wi = IntPtr.Zero;
    }
    /* collect finished recording buffers (called from the audio thread) */
    void PollRec() {
        if (wi == IntPtr.Zero) return;
        int hsz = IntPtr.Size == 8 ? 48 : 32, flOff = IntPtr.Size == 8 ? 24 : 16, recOff = IntPtr.Size + 4;
        var tmp = new short[RECFR * 2];
        for (int i = 0; i < whdr.Length; i++) {
            if ((Marshal.ReadInt32(whdr[i], flOff) & 1) == 0) continue;          /* WHDR_DONE */
            int got = Marshal.ReadInt32(whdr[i], recOff) / 2;
            Marshal.Copy(wdat[i], tmp, 0, Math.Min(got, tmp.Length));
            lock (lk) for (int k = 0; k < got; k++) {
                if (rn == rfifo.Length) { rh = (rh + 2) % rfifo.Length; rn -= 2; }  /* overflow: drop the oldest */
                rfifo[(rh + rn) % rfifo.Length] = tmp[k]; rn++;
            }
            Marshal.WriteInt32(whdr[i], flOff, 2); waveInAddBuffer(wi, whdr[i], hsz);
        }
    }
    /* add `frames` stereo frames of AUX audio at `rate` into dst (interleaved) */
    public void MixInto(short[] dst, int frames, int rate) {
        if (Mode == REC) PollRec();
        lock (lk) {
            for (int i = 0; i < frames; i++) {
                int l = 0, r = 0;
                if (Mode == WAV && wav != null && wav.Length >= wavCh) {
                    int n = wav.Length / wavCh, i0 = (int)wavPos % n, i1 = (i0 + 1) % n; double fr = wavPos - Math.Floor(wavPos);
                    int a0 = wav[i0 * wavCh], a1 = wav[i1 * wavCh], b0 = wavCh > 1 ? wav[i0 * wavCh + 1] : a0, b1 = wavCh > 1 ? wav[i1 * wavCh + 1] : a1;
                    l = (int)(a0 + (a1 - a0) * fr); r = (int)(b0 + (b1 - b0) * fr);
                    wavPos += (double)wavRate / rate; if (wavPos >= n) wavPos -= n;
                } else if (Mode == REC && rn >= 2) {                                   /* device runs at 48 kHz like the output */
                    l = rfifo[rh]; r = rfifo[(rh + 1) % rfifo.Length]; rh = (rh + 2) % rfifo.Length; rn -= 2;
                }
                dst[2 * i] = (short)Math.Max(-32768, Math.Min(32767, dst[2 * i] + l));
                dst[2 * i + 1] = (short)Math.Max(-32768, Math.Min(32767, dst[2 * i + 1] + r));
            }
            if (Mode == REC && rn > 48000) { int drop = (rn - 9600) & ~1; rh = (rh + drop) % rfifo.Length; rn -= drop; }   /* keep latency low */
        }
    }
}
