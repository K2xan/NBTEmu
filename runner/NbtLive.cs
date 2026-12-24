// NBTemu LIVE window: HMI screen, iDrive controls, sound and USB sticks.  Compiled by runner\live.ps1 together with
// NbtUsb.cs (C# 5 - Windows PowerShell's Add-Type compiler).
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Forms;

/* the HMI screen: double buffered, 1:1 when it fits exactly, else fast bilinear scaling with the 1280:480 aspect kept */
public class HmiScreen : Control {
    public Bitmap Frame;
    public HmiScreen() {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.Opaque, true);
        BackColor = Color.Black;
    }
    protected override void OnPaint(PaintEventArgs e) {
        var g = e.Graphics;
        g.Clear(Color.Black);
        if (Frame == null) return;
        float sc = Math.Min((float)ClientSize.Width / Frame.Width, (float)ClientSize.Height / Frame.Height);
        int w = (int)(Frame.Width * sc), h = (int)(Frame.Height * sc), x = (ClientSize.Width - w) / 2, y = (ClientSize.Height - h) / 2;
        g.CompositingMode = CompositingMode.SourceCopy;
        if (w == Frame.Width && h == Frame.Height) { g.DrawImageUnscaled(Frame, x, y); return; }
        g.InterpolationMode = InterpolationMode.Bilinear;
        g.PixelOffsetMode = PixelOffsetMode.Half;
        g.DrawImage(Frame, new Rectangle(x, y, w, h));
    }
}

public class NbtLive : Form {
    readonly string disk; readonly System.Diagnostics.Process qemu;
    HmiScreen pic; Label status; Timer timer; Bitmap bmp; FileStream fs; byte[] hdr = new byte[512], px;
    uint lastSeq = 0; int frames = 0, wheelAcc = 0, fpsCount = 0; double fps = 0;
    DateTime started = DateTime.Now, lastFrame = DateTime.MinValue, fpsT0 = DateTime.Now, lastStatus = DateTime.MinValue;
    TcpClient tcp; NetworkStream net; string lastCmd = "";
    NbtAudio audio; NbtUsbManager usb; Button soundBtn, autoBtn, auxBtn;

    public NbtLive(string disk, System.Diagnostics.Process qemu, int qmpPort) {
        this.disk = disk; this.qemu = qemu;
        audio = new NbtAudio(disk); usb = new NbtUsbManager(qmpPort);
        Text = "NBTemu - BMW NBT live"; BackColor = Color.Black; KeyPreview = true; AllowDrop = true;
        ClientSize = new Size(1280, 480 + 76); StartPosition = FormStartPosition.CenterScreen;
        pic = new HmiScreen { Dock = DockStyle.Fill };
        pic.MouseDown += (s, e) => { if (e.Button == MouseButtons.Left) Send("PUSH"); else if (e.Button == MouseButtons.Right) Send("KEY BACK"); };
        var bar = new FlowLayoutPanel { Dock = DockStyle.Bottom, Height = 46, BackColor = Color.FromArgb(28, 28, 30), Padding = new Padding(6, 6, 6, 0), WrapContents = false };
        Add(bar, "MENU", "KEY MENU"); Add(bar, "BACK", "KEY BACK"); Add(bar, "OPTION", "KEY OPTION");
        Add(bar, "▲ rot", "ROT -1"); Add(bar, "PUSH", "PUSH"); Add(bar, "▼ rot", "ROT 1");
        Add(bar, "tilt ▲", "TILT 1"); Add(bar, "tilt ▼", "TILT 4"); Add(bar, "tilt ◀", "TILT 8"); Add(bar, "tilt ▶", "TILT 2");
        Add(bar, "K4", "KEY K4"); Add(bar, "K5", "KEY K5"); Add(bar, "K6", "KEY K6"); Add(bar, "K7", "KEY K7");
        bar.Controls.Add(new Label { Width = 14 });
        Tool(bar, "USB folder", 80, (s, e) => PickFolder());
        Tool(bar, "USB eject", 72, (s, e) => usb.EjectAll());
        autoBtn = Tool(bar, "auto USB: on", 88, (s, e) => { usb.Auto = !usb.Auto; autoBtn.Text = "auto USB: " + (usb.Auto ? "on" : "off"); });
        Tool(bar, "test tone", 68, (s, e) => Send("TONE"));
        auxBtn = Tool(bar, "AUX in: off", 92, (s, e) => PickAux());
        soundBtn = Tool(bar, "sound: on", 74, (s, e) => { audio.Muted = !audio.Muted; soundBtn.Text = "sound: " + (audio.Muted ? "off" : "on"); });
        status = new Label { Dock = DockStyle.Bottom, Height = 30, ForeColor = Color.Silver, BackColor = Color.FromArgb(18, 18, 20),
                             TextAlign = ContentAlignment.MiddleLeft, Padding = new Padding(8, 0, 0, 0), Font = new Font("Segoe UI", 9f) };
        Controls.Add(pic); Controls.Add(bar); Controls.Add(status);
        MouseWheel += (s, e) => {      /* 120 = one notch; smooth-scrolling mice send smaller steps */
            wheelAcc += e.Delta; int steps = wheelAcc / 120;
            if (steps != 0) { wheelAcc -= steps * 120; Send("ROT " + (-steps)); }
        };
        /* drop a folder (or a file, meaning its folder) on the window = plug it in as a USB stick */
        DragEnter += (s, e) => { if (e.Data.GetDataPresent(DataFormats.FileDrop)) e.Effect = DragDropEffects.Copy; };
        DragDrop += (s, e) => {
            var paths = e.Data.GetData(DataFormats.FileDrop) as string[];
            if (paths == null || paths.Length == 0) return;
            string p = Directory.Exists(paths[0]) ? paths[0] : Path.GetDirectoryName(paths[0]);
            usb.PlugAsync(p, NbtUsbManager.LabelOf(new DirectoryInfo(p).Name));
        };
        timer = new Timer { Interval = 15 }; timer.Tick += (s, e) => Poll(); timer.Start();
        FormClosed += (s, e) => { audio.Stop(); try { if (!qemu.HasExited) qemu.Kill(); } catch { } };
    }

    /* AUX input source: off -> WAV file -> recording device -> off.  Heard while the HU plays its AUX source. */
    void PickAux() {
        if (audio.Aux.Mode == NbtAux.OFF) {
            using (var d = new OpenFileDialog { Title = "Audio for the AUX input (WAV). Cancel = use the Windows recording device instead", Filter = "WAV files (*.wav)|*.wav|All files|*.*" }) {
                if (d.ShowDialog(this) == DialogResult.OK) audio.Aux.UseWav(d.FileName); else audio.Aux.UseRecordingDevice();
            }
        } else if (audio.Aux.Mode == NbtAux.WAV) audio.Aux.UseRecordingDevice();
        else audio.Aux.Off();
        auxBtn.Text = audio.Aux.Mode == NbtAux.OFF ? "AUX in: off" : audio.Aux.Mode == NbtAux.WAV ? "AUX in: WAV" : "AUX in: rec";
    }

    void PickFolder() {
        using (var d = new FolderBrowserDialog { Description = "Folder to plug into the NBT as a USB stick (e.g. your music folder)", ShowNewFolderButton = false }) {
            if (d.ShowDialog(this) == DialogResult.OK) usb.PlugAsync(d.SelectedPath, NbtUsbManager.LabelOf(new DirectoryInfo(d.SelectedPath).Name));
        }
        pic.Focus();
    }

    Button Btn(FlowLayoutPanel bar, string label, int w) {
        var b = new Button { Text = label, Width = w, Height = 32, FlatStyle = FlatStyle.Flat, ForeColor = Color.White,
                             BackColor = Color.FromArgb(52, 52, 56), TabStop = false, Margin = new Padding(2, 0, 2, 0) };
        b.FlatAppearance.BorderColor = Color.FromArgb(90, 90, 96);
        bar.Controls.Add(b); return b;
    }
    void Add(FlowLayoutPanel bar, string label, string cmd) { var b = Btn(bar, label, 56); b.Click += (s, e) => { Send(cmd); pic.Focus(); }; }
    Button Tool(FlowLayoutPanel bar, string label, int w, EventHandler h) {
        var b = Btn(bar, label, w); b.BackColor = Color.FromArgb(40, 56, 72); b.Click += h; b.Click += (s, e) => pic.Focus(); return b;
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys k) {
        string c = null;
        switch (k) {
            case Keys.Up: case Keys.Left: c = "ROT -1"; break;
            case Keys.Down: case Keys.Right: c = "ROT 1"; break;
            case Keys.Enter: case Keys.Space: c = "PUSH"; break;
            case Keys.Back: case Keys.Escape: c = "KEY BACK"; break;
            case Keys.M: case Keys.Home: c = "KEY MENU"; break;
            case Keys.O: c = "KEY OPTION"; break;
            case Keys.W: c = "TILT 1"; break;
            case Keys.S: c = "TILT 4"; break;
            case Keys.A: c = "TILT 8"; break;
            case Keys.D: c = "TILT 2"; break;
            case Keys.D4: c = "KEY K4"; break; case Keys.D5: c = "KEY K5"; break;
            case Keys.D6: c = "KEY K6"; break; case Keys.D7: c = "KEY K7"; break;
        }
        if (c != null) { Send(c); return true; }
        return base.ProcessCmdKey(ref msg, k);
    }

    void Send(string cmd) {
        lastCmd = cmd;
        for (int attempt = 0; attempt < 2; attempt++) {
            try {
                if (tcp == null || !tcp.Connected) { tcp = new TcpClient(); tcp.NoDelay = true; tcp.Connect("127.0.0.1", 5556); net = tcp.GetStream(); }
                byte[] b = Encoding.ASCII.GetBytes(cmd + "\n"); net.Write(b, 0, b.Length); return;
            } catch { try { if (tcp != null) tcp.Close(); } catch { } tcp = null; }
        }
        lastCmd = cmd + " (not sent - emulator not reachable)";
    }

    void ReadFull(byte[] b, int n) { int got = 0; while (got < n) { int r = fs.Read(b, got, n - got); if (r <= 0) break; got += r; } }

    void Poll() {
        try {
            if (qemu.HasExited) { status.Text = "  emulator stopped (exit code " + qemu.ExitCode + ") - see runner\\live\\console.log"; timer.Stop(); return; }
            if (fs == null) fs = new FileStream(disk, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete, 4096, FileOptions.RandomAccess);
            fs.Seek(0, SeekOrigin.Begin); ReadFull(hdr, 512);
            if (hdr[0] == 'N' && hdr[1] == 'B' && hdr[2] == 'T' && hdr[3] == 'L') {
                uint seq = BitConverter.ToUInt32(hdr, 4); int w = BitConverter.ToUInt16(hdr, 8), hh = BitConverter.ToUInt16(hdr, 10);
                int slot = (int)BitConverter.ToUInt32(hdr, 12);
                if (seq != lastSeq && w > 0 && hh > 0 && w <= 2048 && hh <= 2048) {
                    if (px == null || px.Length != w * hh * 2) px = new byte[w * hh * 2];
                    fs.Seek(0x10000 + (long)slot * 0x200000, SeekOrigin.Begin); ReadFull(px, px.Length);
                    if (bmp == null || bmp.Width != w || bmp.Height != hh) { bmp = new Bitmap(w, hh, PixelFormat.Format16bppRgb565); pic.Frame = bmp; }
                    var bd = bmp.LockBits(new Rectangle(0, 0, w, hh), ImageLockMode.WriteOnly, PixelFormat.Format16bppRgb565);
                    if (bd.Stride == w * 2) Marshal.Copy(px, 0, bd.Scan0, px.Length);
                    else for (int y = 0; y < hh; y++) Marshal.Copy(px, y * w * 2, bd.Scan0 + y * bd.Stride, w * 2);
                    bmp.UnlockBits(bd);
                    pic.Invalidate();
                    lastSeq = seq; frames++; fpsCount++; lastFrame = DateTime.Now;
                }
            }
        } catch (IOException) { try { if (fs != null) fs.Dispose(); } catch { } fs = null; }
        var now = DateTime.Now;
        if ((now - fpsT0).TotalSeconds >= 1) { fps = fpsCount / (now - fpsT0).TotalSeconds; fpsCount = 0; fpsT0 = now; }
        if ((now - lastStatus).TotalMilliseconds < 250) return;
        lastStatus = now;
        int up = (int)(now - started).TotalSeconds;
        string fr = frames == 0 ? (up < 90 ? "booting... (the HMI needs about 60-90 s)" : "no frames yet") :
                    string.Format("{0:0.0} fps, frame {1}", fps, lastSeq);
        string snd = audio.Frames == 0 ? "no sound yet" : (audio.Muted ? "muted" : "sound " + new string('|', (int)Math.Min(10, audio.Level * 40)));
        if (audio.AuxActive) snd += audio.Aux.Mode == NbtAux.OFF ? "  (AUX playing - choose 'AUX in')" : "  (" + audio.Aux.Status + ")";
        string us = usb.Status != "" && (now - started).TotalSeconds > 0 ? usb.Status : usb.Summary();
        status.Text = string.Format("  {0}   |   up {1} s   |   {2}   |   {3}   |   last input: {4}   |   drop a folder here = USB stick",
                                    fr, up, snd, us, lastCmd == "" ? "-" : lastCmd);
    }
}
