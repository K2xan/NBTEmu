// NBTemu window (WebView2): hosts the HTML interface in runner\ui and connects it to the emulator.
// Compiled by runner\live.ps1 together with NbtUsb.cs (C# 5, Windows PowerShell's Add-Type compiler).
//   frames : guest emu-live -> raw live disk (runner\live\live.disk) -> FrameWatcher thread -> two WebView2 shared
//            buffers (RGB565) -> page draws them with WebGL.  The page gets {"t":"frame","slot":n,...} per frame.
//   input  : page -> chrome.webview.postMessage("cmd ROT 1") -> TCP 127.0.0.1:5556 -> QEMU serial 2 -> emu-live ->
//            emu-jacinto (controller emulation).
//   status : every 250 ms {"t":"status",...} (fps, latency, sound, USB, AUX ...).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;

public class NbtHost : Form {
    readonly string disk, root, live; readonly Process qemu;
    readonly WebView2 web = new WebView2 { Dock = DockStyle.Fill };
    readonly NbtAudio audio; readonly NbtUsbManager usb;
    readonly JavaScriptSerializer js = new JavaScriptSerializer();
    CoreWebView2Environment env; CoreWebView2SharedBuffer[] fb = new CoreWebView2SharedBuffer[2];
    int fbW, fbH; volatile bool ready, closing;
    TcpClient tcp; NetworkStream net; readonly object netLock = new object();
    readonly System.Windows.Forms.Timer statusTimer = new System.Windows.Forms.Timer { Interval = 250 };
    readonly DateTime started = DateTime.Now;
    // stats (written by the frame thread, read by the status timer)
    long frames; uint lastSeq; double fps; readonly Queue<double> frameTimes = new Queue<double>();
    readonly Stopwatch clock = Stopwatch.StartNew();
    double pendingInputT = -1; string pendingInput = ""; double lastLatency = -1; readonly List<double> latencies = new List<double>();
    string lastCmd = "";

    public NbtHost(string disk, Process qemu, int qmpPort, string root) {
        this.disk = disk; this.qemu = qemu; this.root = root; live = Path.GetDirectoryName(disk);
        audio = new NbtAudio(disk); usb = new NbtUsbManager(qmpPort);
        Text = "NBTemu"; BackColor = Color.FromArgb(28, 28, 30); StartPosition = FormStartPosition.CenterScreen;
        ClientSize = new Size(1500, 900); MinimumSize = new Size(960, 640);
        try { Icon = Icon.ExtractAssociatedIcon(Path.Combine(root, "runner", "ui", "nbtemu.ico")); } catch { }
        Controls.Add(web);
        Load += async (s, e) => await InitWeb();
        FormClosing += (s, e) => { closing = true; NavStop(); audio.Stop(); try { if (!qemu.HasExited) qemu.Kill(); } catch { } };
        statusTimer.Tick += (s, e) => PostStatus(); statusTimer.Start();
        var t = new Thread(FrameWatcher) { IsBackground = true, Priority = ThreadPriority.AboveNormal, Name = "frames" }; t.Start();
        var tg = new Thread(GlWatcher) { IsBackground = true, Priority = ThreadPriority.AboveNormal, Name = "glstream" }; tg.Start();
        var thu = new Thread(HudWatcher) { IsBackground = true, Name = "hud" }; thu.Start();
        if (File.Exists(Path.Combine(root, "kombi", "kombi-emu.exe"))) { var tk = new Thread(KombiReader) { IsBackground = true, Name = "kombi" }; tk.Start(); }
        StartSerial();
    }

    /* ---- the NBT's UARTs: guest /dev/ser3, /dev/ser4 = QEMU ISA UARTs, TCP 5563/5564 (runner\live.ps1, emu/emu-serpl011) ---- */
    class SerialPort5 { public int Unit; public TcpClient Tcp; public NetworkStream Net; public long Rx, Tx; public readonly object Lock = new object(); }
    readonly SerialPort5[] uarts = new SerialPort5[2];      // guest /dev/ser3, /dev/ser4 (ISA UARTs, TCP 5563/5564)
    void StartSerial() {
        for (int i = 0; i < 2; i++) {
            var u = uarts[i] = new SerialPort5 { Unit = 3 + i };
            var th = new Thread(() => SerialReader(u)) { IsBackground = true, Name = "ser" + u.Unit }; th.Start();
        }
    }
    void SerialReader(SerialPort5 u) {
        var buf = new byte[4096];
        while (!closing) {
            try {
                if (u.Tcp == null) { var t = new TcpClient { NoDelay = true }; t.Connect("127.0.0.1", 5560 + u.Unit); lock (u.Lock) { u.Tcp = t; u.Net = t.GetStream(); } }
                int n = u.Net.Read(buf, 0, buf.Length);
                if (n <= 0) throw new IOException("closed");
                u.Rx += n; SerialData(u, buf, n, false);
            } catch { lock (u.Lock) { try { if (u.Tcp != null) u.Tcp.Close(); } catch { } u.Tcp = null; u.Net = null; } Thread.Sleep(1000); }
        }
    }
    List<object> SerialStatus() {
        var l = new List<object>();
        foreach (var u in uarts) if (u != null) l.Add(new Dictionary<string, object> { { "unit", u.Unit }, { "connected", u.Tcp != null }, { "rx", u.Rx }, { "tx", u.Tx } });
        return l;
    }
    void SerialSend(int unit, byte[] data) {
        var u = Array.Find(uarts, x => x != null && x.Unit == unit); if (u == null) return;
        lock (u.Lock) { try { if (u.Net != null) { u.Net.Write(data, 0, data.Length); u.Tx += data.Length; } else return; } catch { return; } }
        SerialData(u, data, data.Length, true);
    }
    /* every chunk: log file (timestamp, direction, hex + text) and the page (base64) */
    void SerialData(SerialPort5 u, byte[] b, int n, bool tx) {
        var hex = new StringBuilder(); var txt = new StringBuilder();
        for (int i = 0; i < n; i++) { hex.Append(b[i].ToString("x2")).Append(' '); txt.Append(b[i] >= 32 && b[i] < 127 ? (char)b[i] : '.'); }
        try { File.AppendAllText(Path.Combine(live, "serial-ser" + u.Unit + ".log"), DateTime.Now.ToString("HH:mm:ss.fff ") + (tx ? "TX " : "RX ") + hex + " | " + txt + "\r\n"); } catch { }
        PostUi("{\"t\":\"serial\",\"unit\":" + u.Unit + ",\"dir\":\"" + (tx ? "tx" : "rx") + "\",\"b64\":\"" + Convert.ToBase64String(b, 0, n) + "\"}");
    }

    /* ---- GPU rendering: the HMI's GL command stream (graphics/sgl/sgl_remote.c -> emu-live -> live disk ring) ---- */
    const long GL_HDR = 0x700000, GL_DATA = 0x1000000; const uint GL_RING = 96u << 20; const int JSRING = 64 << 20;
    CoreWebView2SharedBuffer glbuf; IntPtr glbufPtr = IntPtr.Zero; volatile bool glbufReady;
    long jsWritten, jsAck; uint glSession; long glFrames; volatile bool glActive;
    void GlWatcher() {
        FileStream fs = null; var hdr = new byte[512]; uint consumed = 0, acked = 0; long lastAckT = 0;
        byte[] pend = new byte[8 << 20]; int pendLen = 0, scanned = 0, lastSwap = 0;
        while (!closing) {
            bool busy = false;
            try {
                if (fs == null) fs = new FileStream(disk, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete, 1, FileOptions.RandomAccess);
                fs.Seek(GL_HDR, SeekOrigin.Begin); ReadFull(fs, hdr, 512);
                if (glbufReady && hdr[0] == 'N' && hdr[1] == 'B' && hdr[2] == 'T' && hdr[3] == 'G') {
                    uint sess = BitConverter.ToUInt32(hdr, 4), wpos = BitConverter.ToUInt32(hdr, 8);
                    if (sess != glSession) {                            // new HMI process: start over
                        glSession = sess; consumed = acked = 0; pendLen = scanned = lastSwap = 0; glActive = true;
                        lock (latencies) jsWritten = jsAck = 0;
                        PostUi("{\"t\":\"glreset\"}");
                        SendRaw("GLACK 0");
                    }
                    uint n = wpos - consumed;
                    if (n > 0 && n <= GL_RING) {
                        if (n > (8u << 20)) n = 8u << 20;
                        if (pendLen + (int)n > pend.Length) Array.Resize(ref pend, Math.Max(pend.Length * 2, pendLen + (int)n));
                        long o = consumed % GL_RING; uint first = (uint)Math.Min(n, GL_RING - o);
                        fs.Seek(GL_DATA + o, SeekOrigin.Begin); ReadFullAt(fs, pend, pendLen, (int)first);
                        if (first < n) { fs.Seek(GL_DATA, SeekOrigin.Begin); ReadFullAt(fs, pend, pendLen + (int)first, (int)(n - first)); }
                        pendLen += (int)n; consumed += n; busy = true;
                        while (scanned + 4 <= pendLen) {                 // command boundaries; frames end at SWAP (op 100)
                            uint h = BitConverter.ToUInt32(pend, scanned); int size = 4 * (1 + (int)(h & 0xffffff));
                            if (scanned + size > pendLen) break;
                            scanned += size;
                            if ((h >> 24) == 100) { lastSwap = scanned; glFrames++; OnGlFrame(); }
                        }
                        int cut = lastSwap > 0 ? lastSwap : (scanned >= (4 << 20) ? scanned : 0);
                        if (cut > 0) {
                            DeliverGl(pend, cut);
                            Buffer.BlockCopy(pend, cut, pend, 0, pendLen - cut); pendLen -= cut; scanned -= cut; lastSwap = 0;
                        }
                    }
                    long now = clock.ElapsedMilliseconds;
                    if (consumed != acked && (consumed - acked > (1u << 20) || now - lastAckT > 30)) { SendRaw("GLACK " + consumed); acked = consumed; lastAckT = now; }
                }
            } catch (IOException) { try { if (fs != null) fs.Dispose(); } catch { } fs = null; Thread.Sleep(200); }
              catch (ObjectDisposedException) { return; } catch (InvalidOperationException) { Thread.Sleep(50); }
            if (!busy) Thread.Sleep(1);
        }
    }
    static void ReadFullAt(FileStream f, byte[] b, int off, int n) { int got = 0; while (got < n) { int r = f.Read(b, off + got, n - got); if (r <= 0) break; got += r; } }
    readonly List<double> glIntervals = new List<double>(); double lastGlFrameT = -1, lastStatLogT;
    void OnGlFrame() {
        double now = clock.Elapsed.TotalMilliseconds;
        lock (glIntervals) {                                   // frame statistics in runner\live\nbtemu-host.log every 5 s
            if (lastGlFrameT >= 0 && now - lastGlFrameT < 1000) glIntervals.Add(now - lastGlFrameT);
            lastGlFrameT = now;
            if (now - lastStatLogT > 5000 && glIntervals.Count > 5) {
                var l = new List<double>(glIntervals); l.Sort(); glIntervals.Clear(); lastStatLogT = now;
                AppendLog(string.Format("gl frames: {0} in animation, interval median {1:0} ms p90 {2:0} ms, latency median {3:0} ms",
                          l.Count, l[l.Count / 2], l[l.Count * 9 / 10], LatencyMedian()));
            }
        }
        lock (frameTimes) { frameTimes.Enqueue(now); while (frameTimes.Count > 0 && now - frameTimes.Peek() > 1000) frameTimes.Dequeue(); fps = frameTimes.Count; }
        frames++;
        lock (latencies) if (pendingInputT >= 0) { lastLatency = now - pendingInputT; latencies.Add(lastLatency); if (latencies.Count > 50) latencies.RemoveAt(0); pendingInputT = -1; }
    }
    /* copy a chunk into the page's shared ring (waits while the page is behind), then tell the page */
    void DeliverGl(byte[] data, int len) {
        int off = 0;
        while (off < len && !closing) {
            int n = Math.Min(len - off, 16 << 20);
            if (n < len - off) {                                       // split only at a command boundary
                int p = off, lastOk = off;
                while (p + 4 <= off + n) { int size = 4 * (1 + (int)(BitConverter.ToUInt32(data, p) & 0xffffff)); if (p + size > off + n) break; p += size; lastOk = p; }
                if (lastOk == off) { int size = 4 * (1 + (int)(BitConverter.ToUInt32(data, off) & 0xffffff)); n = size; } else n = lastOk - off;
            }
            long pos;
            for (;;) {
                long w, a; lock (latencies) { w = jsWritten; a = jsAck; }
                long ro = w % JSRING; long pad = ro + n > JSRING ? JSRING - ro : 0;
                if (w + pad + n - a <= JSRING) { pos = w + pad; break; }
                Thread.Sleep(1);
                if (closing) return;
            }
            Marshal.Copy(data, off, new IntPtr(glbufPtr.ToInt64() + pos % JSRING), n);
            long end = pos + n; lock (latencies) jsWritten = end;
            PostUi("{\"t\":\"gl\",\"off\":" + (pos % JSRING) + ",\"len\":" + n + ",\"end\":" + end + "}");
            off += n;
        }
    }
    void PostUi(string json) { try { BeginInvoke((Action)(() => { try { if (web.CoreWebView2 != null) web.CoreWebView2.PostWebMessageAsJson(json); } catch { } })); } catch { } }
    void SendRaw(string line) {
        ThreadPool.QueueUserWorkItem(_ => {
            lock (netLock) {
                try {
                    if (tcp == null || !tcp.Connected) { tcp = new TcpClient { NoDelay = true }; tcp.Connect("127.0.0.1", 5556); net = tcp.GetStream(); }
                    byte[] b = Encoding.ASCII.GetBytes(line + "\n"); net.Write(b, 0, b.Length);
                } catch { try { if (tcp != null) tcp.Close(); } catch { } tcp = null; }
            }
        });
    }
    /* page setup after (re)load: the GL shared ring and the GLSL sources of all HMI shader binaries */
    void SetupGlPage() {
        var c = web.CoreWebView2;
        if (glbuf == null) { glbuf = env.CreateSharedBuffer((ulong)JSRING); glbufPtr = glbuf.Buffer; }
        c.PostSharedBufferToScript(glbuf, CoreWebView2SharedBufferAccess.ReadOnly, "{\"t\":\"glbuf\"}");
        var list = new List<object>(); string dir = Path.Combine(root, "graphics", "shaders");
        try {
            foreach (var line in File.ReadAllLines(Path.Combine(dir, "index.tsv"))) {
                var f = line.Split('\t'); if (f.Length < 4 || f[0] == "hash") continue;
                string p = Path.Combine(dir, f[3]); if (!File.Exists(p)) continue;
                list.Add(new Dictionary<string, object> { { "key", f[0] + "_" + f[1] }, { "src", File.ReadAllText(p) } });
            }
        } catch (Exception e) { lastCmd = "shader db: " + e.Message; }
        js.MaxJsonLength = 64 << 20;
        c.PostWebMessageAsJson(js.Serialize(new Dictionary<string, object> { { "t", "shaders" }, { "list", list } }));
        if (glActive) PostUi("{\"t\":\"glreset\"}");     // page reloaded mid-session: objects are gone, wait for the next HMI start
        glbufReady = true;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr LoadLibrary(string path);

    async Task InitWeb() {
        string wv = Path.Combine(root, "runner", "webview2");
        LoadLibrary(Path.Combine(wv, "WebView2Loader.dll"));                  // powershell.exe's folder has no loader: preload ours
        env = await CoreWebView2Environment.CreateAsync(null, Path.Combine(live, "webview2-data"));
        await web.EnsureCoreWebView2Async(env);
        web.AllowExternalDrop = false;                                          // a dropped file must not navigate the page away
        var c = web.CoreWebView2;
        c.Settings.AreDefaultContextMenusEnabled = false; c.Settings.IsZoomControlEnabled = false;
        c.Settings.AreBrowserAcceleratorKeysEnabled = false; c.Settings.IsStatusBarEnabled = false;
        c.SetVirtualHostNameToFolderMapping("nbtemu.ui", Path.Combine(root, "runner", "ui"), CoreWebView2HostResourceAccessKind.Allow);
        c.WebMessageReceived += (s, e) => { string m = null; try { m = e.TryGetWebMessageAsString(); } catch { } if (m != null) OnMessage(m); };
        c.NavigationCompleted += (s, e) => { fbW = 0; ready = true; SetupGlPage(); };   // (re)loaded page: re-send the buffers
        c.Navigate("https://nbtemu.ui/index.html");
    }

    /* ---- page -> host ---- */
    void OnMessage(string m) {
        int sp = m.IndexOf(' '); string verb = sp < 0 ? m : m.Substring(0, sp), arg = sp < 0 ? "" : m.Substring(sp + 1);
        switch (verb) {
            case "cmd": Send(arg); break;                                      // controller / emulator command
            case "usb-folder": PickFolder(); break;
            case "usb-eject": usb.EjectAll(); break;
            case "usb-auto": usb.Auto = arg == "1"; break;
            case "aux": SetAux(arg); break;
            case "mute": audio.Muted = arg == "1"; break;
            case "nav": try { NavSend(Convert.FromBase64String(arg)); } catch (FormatException) { } break;
            case "nav-stop": NavStop(); break;
            case "report": MakeReport(); break;
            case "report-show": try { if (report != null) Process.Start("explorer.exe", "/select,\"" + report + "\""); } catch { } break;
            case "stop": Close(); break;
            case "fullscreen": ToggleFullscreen(); break;
            case "open-folder": try { Process.Start("explorer.exe", live); } catch { } break;
            case "serial-send": {      // "serial-send <unit> <base64>"
                var f = arg.Split(' '); int unit;
                if (f.Length == 2 && int.TryParse(f[0], out unit)) { try { SerialSend(unit, Convert.FromBase64String(f[1])); } catch { } }
                break; }
            case "glack": { long v; if (long.TryParse(arg, out v)) lock (latencies) jsAck = v; break; }
            case "jslog": AppendLog("page: " + arg); break;
            case "log": PostJson(new Dictionary<string, object> { { "t", "log" }, { "text", Tail(Path.Combine(live, "console.log"), 400) } }); break;
        }
    }
    /* ---- directions for nbt-aacp: one SSH session runs tools/mods/nav_guest.sh, every block of lines + "." is one update ---- */
    Process nav; readonly object navLock = new object();
    void NavSend(byte[] block) {
        lock (navLock) {
            if (nav == null) {
                try {
                    string ssh = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.System), "OpenSSH", "ssh.exe");
                    string guest = File.ReadAllText(Path.Combine(root, "tools", "mods", "nav_guest.sh")).Replace("\r", "").Replace("\"", "\\\"");
                    var p = new Process { EnableRaisingEvents = true, StartInfo = new ProcessStartInfo(File.Exists(ssh) ? ssh : "ssh", "-q -o BatchMode=yes -o ConnectTimeout=10 -F runner/ssh/config nbt \"" + guest + "\"")
                        { WorkingDirectory = root, UseShellExecute = false, CreateNoWindow = true, RedirectStandardInput = true } };
                    p.Exited += (s, e) => {
                        bool mine; lock (navLock) { mine = nav == p; if (mine) nav = null; }
                        if (mine) PostUi("{\"t\":\"nav\",\"code\":" + p.ExitCode + "}");       // ended by itself; 3 = aacp is not running
                    };
                    p.Start(); nav = p;
                } catch (Exception e) { AppendLog("directions: " + e.Message); PostUi("{\"t\":\"nav\",\"code\":255}"); return; }
            }
            try { var o = nav.StandardInput.BaseStream; o.Write(block, 0, block.Length); o.Write(new byte[] { 10, 46, 10 }, 0, 3); o.Flush(); } catch (IOException) { }
        }
    }
    void NavStop() { lock (navLock) { var p = nav; nav = null; if (p != null) try { p.StandardInput.BaseStream.Close(); } catch (IOException) { } } }   // end of input: the head unit cleans up
    /* ---- "Make log": NbtReport.cs collects the logs, this adds the state of the window ---- */
    string report; bool reporting;
    async void MakeReport() {
        if (reporting) return; reporting = true;
        try {
            byte[] png = null;
            try { using (var ms = new MemoryStream()) { var shot = web.CoreWebView2.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png, ms); if (await Task.WhenAny(shot, Task.Delay(5000)) == shot) { await shot; png = ms.ToArray(); } } } catch { }
            var s = new StringBuilder("Head unit\r\n"); bool run = !qemu.HasExited;
            s.Append("  Running: " + (run ? "yes" : "no, exit code " + ExitCode()) + ", window open for " + (int)(DateTime.Now - started).TotalSeconds + " s\r\n");
            s.Append("  Pictures from iDrive: " + frames + ", GPU rendering: " + (glActive ? "yes" : "no") + "\r\n  Cluster software: " + (kombiUp ? "running" : "not running") + "\r\n");
            s.Append("  One processor core: " + (File.Exists(Path.Combine(live, "one-core.txt")) ? "yes" : "no") + "\r\n  Last command: " + lastCmd + "\r\n");
            string text = s.ToString(); report = await Task.Run(() => NbtReport.Make(root, text, png));
            PostJson(new Dictionary<string, object> { { "t", "report" }, { "file", Path.GetFileName(report) } });
        } catch (Exception e) { PostJson(new Dictionary<string, object> { { "t", "report" }, { "error", e.Message } }); }
        reporting = false;
    }
    void SetAux(string mode) {
        if (mode == "wav") {
            using (var d = new OpenFileDialog { Title = "Audio for the AUX input", Filter = "WAV files (*.wav)|*.wav|All files|*.*" })
                if (d.ShowDialog(this) == DialogResult.OK) audio.Aux.UseWav(d.FileName);
        } else if (mode == "rec") audio.Aux.UseRecordingDevice();
        else audio.Aux.Off();
    }
    void PickFolder() {
        using (var d = new FolderBrowserDialog { Description = "Folder to plug into the NBT as a USB stick (e.g. your music folder)", ShowNewFolderButton = false })
            if (d.ShowDialog(this) == DialogResult.OK) usb.PlugAsync(d.SelectedPath, NbtUsbManager.LabelOf(new DirectoryInfo(d.SelectedPath).Name));
    }
    FormWindowState prevState; FormBorderStyle prevBorder;
    void ToggleFullscreen() {
        if (FormBorderStyle != FormBorderStyle.None) { prevState = WindowState; prevBorder = FormBorderStyle; FormBorderStyle = FormBorderStyle.None; WindowState = FormWindowState.Normal; WindowState = FormWindowState.Maximized; }
        else { FormBorderStyle = prevBorder; WindowState = prevState; }
    }

    void Send(string cmd) {
        lastCmd = cmd;
        if (cmd.StartsWith("ROT") || cmd.StartsWith("PUSH") || cmd.StartsWith("KEY") || cmd.StartsWith("TILT")) {
            lock (latencies) if (pendingInputT < 0) { pendingInputT = clock.Elapsed.TotalMilliseconds; pendingInput = cmd; }
        }
        lock (sendQ) {                    // one sender, in order (a thread-pool item per command could reorder them)
            sendQ.Enqueue(cmd);
            if (!sending) { sending = true; ThreadPool.QueueUserWorkItem(_ => SendPump()); }
        }
    }
    readonly Queue<string> sendQ = new Queue<string>(); bool sending;
    void SendPump() {
        for (;;) {
            string cmd;
            lock (sendQ) { if (sendQ.Count == 0) { sending = false; return; } cmd = sendQ.Dequeue(); }
            lock (netLock) {
                bool ok = false;
                for (int attempt = 0; attempt < 2 && !ok; attempt++) {
                    try {
                        if (tcp == null || !tcp.Connected) { tcp = new TcpClient { NoDelay = true }; tcp.Connect("127.0.0.1", 5556); net = tcp.GetStream(); }
                        byte[] b = Encoding.ASCII.GetBytes(cmd + "\n"); net.Write(b, 0, b.Length); ok = true;
                    } catch { try { if (tcp != null) tcp.Close(); } catch { } tcp = null; }
                }
                if (!ok) lastCmd = cmd + " (not sent: emulator not reachable)";
            }
        }
    }

    /* ---- virtual cluster/HUD: HUD_Terminal telegrams (emu-jacinto -> /dev/shmem/emu-hud -> emu-live -> live disk) ----
     * header 0x680000 "NBTH" u32 wpos, u32 size, u32 session; ring 0x690000; records u32 (len | tx<<31) + telegram.
     * Every telegram goes to the page as {"t":"hud","tx":0|1,"b64":...} and is logged in runner\live\hud.log. */
    void HudWatcher() {
        FileStream fs = null; var hdr = new byte[512]; uint done = 0, session = 0; var buf = new List<byte>();
        while (!closing) {
            try {
                if (fs == null) fs = new FileStream(disk, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete, 1, FileOptions.RandomAccess);
                fs.Seek(0x680000, SeekOrigin.Begin); ReadFull(fs, hdr, 512);
                if (ready && hdr[0] == 'N' && hdr[1] == 'B' && hdr[2] == 'T' && hdr[3] == 'H') {
                    uint w = BitConverter.ToUInt32(hdr, 4), size = BitConverter.ToUInt32(hdr, 8), sess = BitConverter.ToUInt32(hdr, 12);
                    if (sess != session) { session = sess; done = 0; buf.Clear(); kombiRing = ""; PostUi("{\"t\":\"hudreset\"}"); if (!kombiUp) Send("KOMBI 0"); }
                    if (size > 0 && size <= (1u << 20) && w != done) {
                        if (w - done > size) { done = w - size; buf.Clear(); }
                        uint n = w - done; var b = new byte[n]; long o = done % size; uint first = (uint)Math.Min(n, size - o);
                        fs.Seek(0x690000 + o, SeekOrigin.Begin); ReadFullAt(fs, b, 0, (int)first);
                        if (first < n) { fs.Seek(0x690000, SeekOrigin.Begin); ReadFullAt(fs, b, (int)first, (int)(n - first)); }
                        done = w; buf.AddRange(b);
                        var log = new StringBuilder(); var kombi = new StringBuilder();
                        while (buf.Count >= 4) {
                            var a = buf.GetRange(0, 4).ToArray(); uint l = BitConverter.ToUInt32(a, 0); int len = (int)(l & 0x7fffffff);
                            if (len < 0x1c || len > (int)size) { buf.Clear(); break; }
                            if (buf.Count < 4 + len) break;
                            var tel = buf.GetRange(4, len).ToArray(); buf.RemoveRange(0, 4 + len);
                            bool tx = (l & 0x80000000u) != 0; if (!tx) { kombi.Append(KombiLine(tel)); if (kombi.Length > 60000) { KombiPost(kombi.ToString()); kombi.Clear(); } }
                            PostUi("{\"t\":\"hud\",\"tx\":" + (tx ? 1 : 0) + ",\"b64\":\"" + Convert.ToBase64String(tel) + "\"}");
                            log.Append(DateTime.Now.ToString("HH:mm:ss.fff ")).Append(tx ? "<- " : "-> ")
                               .AppendFormat("{0:X4}->{1:X4} {2:X2}.{3:X2}.{4:X3} op {5:X}:", BitConverter.ToUInt16(tel, 0xe), BitConverter.ToUInt16(tel, 0xc), tel[0x10], tel[0x11], BitConverter.ToUInt16(tel, 0x12), tel[0x14]);
                            for (int i = 0x1c; i < tel.Length; i++) log.Append(' ').Append(tel[i].ToString("x2"));
                            log.Append("\r\n");
                        }
                        KombiPost(kombi.ToString());
                        if (log.Length > 0) try { File.AppendAllText(Path.Combine(live, "hud.log"), log.ToString()); } catch { }
                    }
                }
            } catch (IOException) { try { if (fs != null) fs.Dispose(); } catch { } fs = null; Thread.Sleep(200); }
              catch (ObjectDisposedException) { return; } catch (InvalidOperationException) { Thread.Sleep(50); }
            Thread.Sleep(20);
        }
    }

    /* ---- BMW's cluster + HUD (kombi\, http://127.0.0.1:5570) on the head unit's MOST ring ----
     * head unit -> cluster: the telegrams HudWatcher reads; cluster -> head unit: KombiReader sends them as raw MOST lines.
     * Cluster message: ff kind(0 short, 10 long) address(2, of the other side) FBlock inst fkt/op(2) len(2) data. */
    const string KombiUrl = "http://127.0.0.1:5570/most";
    volatile bool kombiUp; volatile string kombiRing = ""; volatile int listAsked; long kombiIn, kombiOut;
    static readonly Encoding Ascii = Encoding.ASCII;
    string KombiHttp(string url, string body, int timeout) {
        var rq = (System.Net.HttpWebRequest)System.Net.WebRequest.Create(url); rq.Proxy = null; rq.Timeout = timeout; rq.ReadWriteTimeout = timeout; rq.ServicePoint.ConnectionLimit = 8; rq.ServicePoint.Expect100Continue = false;
        if (body != null) { var b = Ascii.GetBytes(body); rq.Method = "POST"; rq.ContentLength = b.Length; using (var s = rq.GetRequestStream()) s.Write(b, 0, b.Length); }
        using (var rs = rq.GetResponse()) using (var r = new StreamReader(rs.GetResponseStream(), Ascii)) return r.ReadToEnd();
    }
    void KombiPost(string body) { if (!kombiUp || body.Length == 0) return; try { KombiHttp(KombiUrl, body, 2000); } catch (Exception) { } }
    readonly System.Collections.Concurrent.ConcurrentDictionary<int, int> kombiAddr = new System.Collections.Concurrent.ConcurrentDictionary<int, int>();   // client, FBlock, instance -> the address it used for the cluster (0100 or 0101): the answers come from there
    static void Hex(StringBuilder s, byte[] b, int from) { for (int i = from; i < b.Length; i++) s.Append(b[i].ToString("x2")); }
    /* one telegram of the head unit -> a line for the cluster ("" = not for it) */
    string KombiLine(byte[] tel) {
        int src = BitConverter.ToUInt16(tel, 0xe), fkt = BitConverter.ToUInt16(tel, 0x12), dl = tel.Length - 0x1c;
        if (tel[0x10] == 0x02 && fkt == 0xF02) {             // registry {u16 n, (u16 address, u16 FBlock<<8|inst)...}, all little endian
            var ring = new StringBuilder("ring");
            for (int i = 0x1c + 2; i + 3 < tel.Length; i += 4) {
                int addr = tel[i] | tel[i + 1] << 8, fb = tel[i + 3], inst = tel[i + 2];
                if (addr == 0x0100 || addr == 0x0101 || fb == 0) continue;   // the cluster's own, and what the emulator stands in for
                ring.Append(' ').Append(addr.ToString("x4")).Append(fb.ToString("x2")).Append(inst.ToString("x2"));
            }
            string r = ring.ToString(); if (r == kombiRing || r == "ring") return ""; kombiRing = r; return r + "\n";      // KombiReader repeats it when the cluster (re)starts
        }
        if (dl > 0xffff || tel[0x10] == 0x15) return "";      // 15 = steering wheel, only for the log
        if (tel[0x10] == 0xCA) listAsked = 0;
        kombiAddr[src << 16 | tel[0x10] << 8 | tel[0x11]] = BitConverter.ToUInt16(tel, 0xc);
        if (fkt == 1 && (tel[0x14] & 15) == 0 && dl >= 3 && tel[0x1d] == 0xff && tel[0x1e] == 0xff) { tel = (byte[])tel.Clone(); tel[0x1d] = (byte)(src >> 8); tel[0x1e] = (byte)src; }   // Notification.Set: ffff = "me", filled in by the network chip in the car
        var s = new StringBuilder(24 + 2 * dl); s.Append(dl > 12 ? "ff10" : "ff00").Append(src.ToString("x4")).Append(tel[0x10].ToString("x2")).Append(tel[0x11].ToString("x2"))
            .Append(fkt.ToString("x3")).Append((tel[0x14] & 15).ToString("x")).Append(dl.ToString("x4")); Hex(s, tel, 0x1c); kombiIn++; return s.Append('\n').ToString();
    }
    void KombiReader() {
        long last = 0; bool told = false;
        while (!closing) {
            string txt; try { txt = KombiHttp(KombiUrl + "?after=" + last, null, 5000); } catch (Exception) { kombiUp = false; last = 0; Thread.Sleep(1000); continue; }
            if (!kombiUp) { kombiUp = true; told = false; string r = kombiRing; if (r.Length > 0) KombiPost(r + "\n"); }
            if (listAsked != 0 && Environment.TickCount - listAsked > 6000) {      // the cluster subscribes the list once per ring change; the booting HMI may miss it
                listAsked = 0; string r = kombiRing; var a = new List<string>(r.Split(' ')); a.RemoveAll(x => x.Length == 8 && x.Substring(4, 2) == "ca");
                KombiPost(string.Join(" ", a.ToArray()) + "\n"); Thread.Sleep(500); KombiPost(r + "\n");
            }
            while (!ready && !closing) Thread.Sleep(50);       // window page still loading: keep what the cluster asks at start (list service), it asks only once
            if (!told) { told = true; Send("KOMBI 1"); }
            foreach (var l in txt.Split('\n')) {
                int sp = l.IndexOf(' '), g = l.IndexOf('>'); long n; if (sp < 1 || !long.TryParse(l.Substring(0, sp), out n)) continue; if (n > last) last = n; if (g < 0) g = sp;
                string h = l.Substring(g + 1).Trim(); if (h.Length < 20) continue;
                // raw line of emu-jacinto: target source FBlock inst fkt op data
                if (h.Substring(8, 2) == "ca" && h.Substring(12, 4) == "0010") listAsked = Environment.TickCount | 1;
                int ad; if (!kombiAddr.TryGetValue(Convert.ToInt32(h.Substring(4, 4), 16) << 16 | Convert.ToInt32(h.Substring(8, 4), 16), out ad)) ad = 0x0100;
                Send(h.Substring(4, 4) + " " + ad.ToString("X4") + " " + h.Substring(8, 2) + " " + h.Substring(10, 2) + " " + h.Substring(12, 3) + " " + h.Substring(15, 1) + " " + h.Substring(20)); kombiOut++;
                try { File.AppendAllText(Path.Combine(live, "hud.log"), DateTime.Now.ToString("HH:mm:ss.fff ") + "<= cluster " + h + "\r\n"); } catch { }
            }
        }
    }

    /* ---- frames: poll the live disk header every 2 ms on a background thread (cheap 512-byte read) ---- */
    void FrameWatcher() {
        FileStream fs = null; var hdr = new byte[512]; byte[] px = null; int slot = 0;
        while (!closing) {
            try {
                if (fs == null) fs = new FileStream(disk, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete, 1, FileOptions.RandomAccess);
                fs.Seek(0, SeekOrigin.Begin); ReadFull(fs, hdr, 512);
                if (ready && hdr[0] == 'N' && hdr[1] == 'B' && hdr[2] == 'T' && hdr[3] == 'L') {
                    uint seq = BitConverter.ToUInt32(hdr, 4); int w = BitConverter.ToUInt16(hdr, 8), h = BitConverter.ToUInt16(hdr, 10);
                    int dslot = (int)BitConverter.ToUInt32(hdr, 12);
                    if (seq != lastSeq && w > 0 && h > 0 && w <= 2048 && h <= 2048) {
                        int n = w * h * 2;
                        if (px == null || px.Length != n) px = new byte[n];
                        fs.Seek(0x10000 + (long)dslot * 0x200000, SeekOrigin.Begin); ReadFull(fs, px, n);
                        lastSeq = seq; slot ^= 1;
                        double now = clock.Elapsed.TotalMilliseconds;
                        lock (frameTimes) { frameTimes.Enqueue(now); while (frameTimes.Count > 0 && now - frameTimes.Peek() > 1000) frameTimes.Dequeue(); fps = frameTimes.Count; }
                        frames++;
                        lock (latencies) if (pendingInputT >= 0) { lastLatency = now - pendingInputT; latencies.Add(lastLatency); if (latencies.Count > 50) latencies.RemoveAt(0); pendingInputT = -1; }
                        byte[] copy = px; int ss = slot, ww = w, hh = h; uint sq = seq;
                        var done = new ManualResetEventSlim(false);
                        BeginInvoke((Action)(() => { try { PostFrame(copy, ss, ww, hh, sq); } finally { done.Set(); } }));
                        done.Wait(200);                                    // the buffer is reused: wait until it was copied
                        continue;
                    }
                }
            } catch (IOException) { try { if (fs != null) fs.Dispose(); } catch { } fs = null; Thread.Sleep(200); }
              catch (ObjectDisposedException) { return; } catch (InvalidOperationException) { Thread.Sleep(50); }
            Thread.Sleep(2);
        }
    }
    static void ReadFull(FileStream f, byte[] b, int n) { int got = 0; while (got < n) { int r = f.Read(b, got, n - got); if (r <= 0) break; got += r; } }

    void PostFrame(byte[] px, int slot, int w, int h, uint seq) {
        var c = web.CoreWebView2; if (c == null || env == null) return;
        if (w != fbW || h != fbH) {                                             // new size or reloaded page: new buffers
            for (int i = 0; i < 2; i++) {
                if (fb[i] != null) fb[i].Dispose();
                fb[i] = env.CreateSharedBuffer((ulong)(w * h * 2));
                c.PostSharedBufferToScript(fb[i], CoreWebView2SharedBufferAccess.ReadOnly, js.Serialize(new Dictionary<string, object> { { "t", "fb" }, { "slot", i }, { "w", w }, { "h", h } }));
            }
            fbW = w; fbH = h;
        }
        Marshal.Copy(px, 0, fb[slot].Buffer, w * h * 2);
        c.PostWebMessageAsJson("{\"t\":\"frame\",\"slot\":" + slot + ",\"seq\":" + seq + "}");
    }

    /* ---- status ---- */
    string ExitCode() { try { return qemu.ExitCode.ToString(); } catch (InvalidOperationException) { return "unknown"; } }      // PowerShell started it: Windows may not tell
    void PostStatus() {
        try {   /* automation inbox: lines in runner\live\cmd.txt are sent like UI input (tests, scripted demos) */
            string inbox = Path.Combine(live, "cmd.txt");
            if (File.Exists(inbox)) {
                string[] lines = File.ReadAllLines(inbox); File.Delete(inbox);
                ThreadPool.QueueUserWorkItem(_ => {
                    foreach (var l in lines) {
                        var s = l.Trim(); int ms;
                        if (s.StartsWith("WAIT ") && int.TryParse(s.Substring(5), out ms)) Thread.Sleep(ms);
                        else if (s.StartsWith("UI ")) BeginInvoke((Action)(() => OnMessage(s.Substring(3))));   // window action, e.g. "UI serial-send 3 <base64>"
                        else if (s.Length > 0) BeginInvoke((Action)(() => Send(s)));
                    }
                });
            }
        } catch { }
        if (web.CoreWebView2 == null) return;
        bool running = !qemu.HasExited; double up = (DateTime.Now - started).TotalSeconds;
        double latMed = -1; lock (latencies) if (latencies.Count > 0) { var l = new List<double>(latencies); l.Sort(); latMed = l[l.Count / 2]; }
        var sticks = new List<object>(); lock (usb.Sticks) foreach (var u in usb.Sticks) sticks.Add(u.Source);
        PostJson(new Dictionary<string, object> {
            { "t", "status" }, { "running", running }, { "exit", running ? "0" : ExitCode() }, { "uptime", (int)up },
            { "frames", frames }, { "fps", fps }, { "seq", lastSeq }, { "latency", lastLatency }, { "latencyMedian", latMed },
            { "lastCmd", lastCmd }, { "sound", audio.State }, { "soundFrames", audio.Frames }, { "level", audio.Level }, { "muted", audio.Muted },
            { "aux", audio.Aux.Status }, { "auxMode", audio.Aux.Mode }, { "auxActive", audio.AuxActive }, { "labels", audio.ActiveLabels },
            { "usb", usb.Status }, { "usbAuto", usb.Auto }, { "sticks", sticks }, { "serial", SerialStatus() } });
    }
    double LatencyMedian() { lock (latencies) { if (latencies.Count == 0) return -1; var l = new List<double>(latencies); l.Sort(); return l[l.Count / 2]; } }
    void AppendLog(string s) { try { File.AppendAllText(Path.Combine(live, "nbtemu-host.log"), DateTime.Now.ToString("HH:mm:ss.fff ") + s + "\r\n"); } catch { } }
    void PostJson(object o) { try { if (web.CoreWebView2 != null) web.CoreWebView2.PostWebMessageAsJson(js.Serialize(o)); } catch { } }
    static string Tail(string path, int lines) {
        try {
            using (var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
                long start = Math.Max(0, f.Length - 64 * 1024); f.Seek(start, SeekOrigin.Begin);
                var all = new StreamReader(f, Encoding.UTF8).ReadToEnd().Replace("\r", "").Split('\n');
                int s = Math.Max(0, all.Length - lines); return string.Join("\n", all, s, all.Length - s);
            }
        } catch (Exception e) { return "(" + e.Message + ")"; }
    }
}
