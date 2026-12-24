// NBTemu.exe : first start = setup (choose the psdzdata folder), afterwards = start the emulator.  "NBTemu.exe /setup" opens the setup again.
// Built with the C# compiler that is part of Windows (tools/setup/release.py).  The work is done by tools/setup/setup.py and runner/live.ps1.
using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;

static class Program {
    public static string Root = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
    // the QEMU that comes with NBTemu; an installed one only when started from the source folder
    public static string Qemu { get { string q = Path.Combine(Root, @"qemu\qemu-system-x86_64.exe"); return File.Exists(q) ? q : @"C:\Program Files\qemu\qemu-system-x86_64.exe"; } }
    public static bool Ready { get { return File.Exists(Path.Combine(Root, @"runner\live\setup.ok")); } }
    [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool DeleteFile(string name);

    [STAThread] static int Main(string[] args) {
        SetProcessDPIAware(); Application.EnableVisualStyles(); Application.SetCompatibleTextRenderingDefault(false);
        bool first; using (var one = new Mutex(true, "NBTemu-launcher", out first)) {
            if (!first) { MessageBox.Show("NBTemu is already running.", "NBTemu"); return 1; }
            // .NET refuses to load the window's two libraries while they carry the "from the internet" mark of a downloaded zip
            foreach (var f in new[] { "Microsoft.Web.WebView2.Core.dll", "Microsoft.Web.WebView2.WinForms.dll", "WebView2Loader.dll" })
                DeleteFile(Path.Combine(Root, @"runner\webview2", f) + ":Zone.Identifier");
            bool setup = Array.IndexOf(args, "/setup") >= 0;
            if (setup || !Ready) { var f = new SetupForm(); Application.Run(f); if (!f.StartNow) return 0; }
            return Start();
        }
    }
    static int Start() {
        var err = new StringBuilder();
        var p = new Process(); p.StartInfo = new ProcessStartInfo("powershell.exe", "-NoProfile -ExecutionPolicy Bypass -STA -File \"" + Path.Combine(Root, @"runner\live.ps1") + "\"") {
            WorkingDirectory = Root, UseShellExecute = false, CreateNoWindow = true, RedirectStandardError = true, RedirectStandardOutput = true };
        p.ErrorDataReceived += (s, e) => { if (e.Data != null) lock (err) err.AppendLine(e.Data); }; p.OutputDataReceived += (s, e) => { };
        p.Start(); p.BeginErrorReadLine(); p.BeginOutputReadLine(); p.WaitForExit();
        if (p.ExitCode != 0) MessageBox.Show("NBTemu could not start.\n\n" + err, "NBTemu", MessageBoxButtons.OK, MessageBoxIcon.Error);
        return p.ExitCode;
    }
}

class SetupForm : Form {
    public bool StartNow;
    [DllImport("WinHvPlatform.dll")] static extern int WHvGetCapability(int code, out int buffer, int size, IntPtr written);
    [DllImport("kernel32.dll")] static extern bool IsProcessorFeaturePresent(int f);
    readonly TextBox folder = new TextBox(), log = new TextBox();
    readonly Button browse = new Button(), go = new Button(), qemuBtn = new Button(), hvBtn = new Button();
    readonly ComboBox lang = new ComboBox(); readonly ProgressBar bar = new ProgressBar();
    readonly Label step = new Label(), qemuLbl = new Label(), hvLbl = new Label(), found = new Label();
    readonly System.Windows.Forms.Timer poll = new System.Windows.Forms.Timer(); Process proc; bool done; string error;

    public SetupForm() {
        Text = "NBTemu setup"; Font = new Font("Segoe UI", 9.5f); AutoScaleMode = AutoScaleMode.Dpi; AutoScaleDimensions = new SizeF(96, 96);
        FormBorderStyle = FormBorderStyle.FixedSingle; MaximizeBox = false; StartPosition = FormStartPosition.CenterScreen; ClientSize = new Size(640, 520); BackColor = Color.White;
        int y = 18;
        Add(new Label { Text = "NBTemu", Font = new Font("Segoe UI Semibold", 17f) }, 20, y, 600, 34); y += 40;
        Add(new Label { Text = "Builds a virtual BMW NBT head unit with 6WB cluster and head-up display from your own psdzdata folder. Your files are only read, and nothing is uploaded.", ForeColor = Color.DimGray }, 20, y, 600, 42); y += 52;
        Add(new Label { Text = "1.  psdzdata folder" }, 20, y, 300, 22); y += 24;
        Add(folder, 40, y, 470, 26); browse.Text = "Browse..."; Add(browse, 520, y - 1, 100, 28); y += 30;
        found.ForeColor = Color.DimGray; found.Text = "Only 15 files from it are used (see README). ISTA: PSdZ\\Data_swi\\psdzdata."; Add(found, 40, y, 580, 22); y += 32;
        Add(new Label { Text = "2.  Language" }, 20, y + 3, 110, 22); lang.DropDownStyle = ComboBoxStyle.DropDownList; lang.Items.AddRange(new object[] { "English", "German", "Dutch", "French" }); lang.SelectedIndex = 0; Add(lang, 140, y, 150, 26); y += 38;
        Add(new Label { Text = "3.  This PC" }, 20, y + 3, 110, 22);
        Add(qemuLbl, 140, y + 3, 330, 22); qemuBtn.Text = "Get QEMU"; Add(qemuBtn, 480, y - 1, 140, 28); y += 32;
        Add(hvLbl, 140, y + 3, 330, 22); hvBtn.Text = "Turn on"; Add(hvBtn, 480, y - 1, 140, 28); y += 44;
        go.Text = "Set up"; go.BackColor = Color.FromArgb(28, 105, 212); go.ForeColor = Color.White; go.FlatStyle = FlatStyle.Flat; Add(go, 20, y, 140, 34);
        Add(step, 175, y + 7, 445, 22); y += 44; Add(bar, 20, y, 600, 10); y += 20;
        log.Multiline = true; log.ReadOnly = true; log.ScrollBars = ScrollBars.Vertical; log.BackColor = Color.WhiteSmoke; log.BorderStyle = BorderStyle.FixedSingle; log.Font = new Font("Consolas", 8.5f); Add(log, 20, y, 600, ClientSize.Height - y - 16);
        browse.Click += (s, e) => { using (var d = new FolderBrowserDialog { Description = "Choose your psdzdata folder", SelectedPath = folder.Text, ShowNewFolderButton = false }) if (d.ShowDialog(this) == DialogResult.OK) { folder.Text = d.SelectedPath; } };
        qemuBtn.Click += (s, e) => Process.Start("https://www.qemu.org/download/#windows");
        hvBtn.Click += (s, e) => TurnOn(); go.Click += (s, e) => { if (done) { StartNow = true; Close(); } else Run(); };
        poll.Interval = 2000; poll.Tick += (s, e) => Check(); poll.Start(); Check();
        FormClosing += Closing_;
    }
    void Add(Control c, int x, int y, int w, int h) { c.SetBounds(x, y, w, h); Controls.Add(c); }
    static bool HasHv() { int v; try { return WHvGetCapability(0, out v, 4, IntPtr.Zero) == 0 && v != 0; } catch (DllNotFoundException) { return false; } catch (EntryPointNotFoundException) { return false; } }
    void Check() {
        bool q = File.Exists(Program.Qemu), h = HasHv();
        qemuLbl.Text = q ? "QEMU is ready" : "QEMU is missing: unpack the whole zip"; qemuBtn.Visible = !q;
        hvLbl.Text = h ? "Windows Hypervisor Platform is on" : "Windows Hypervisor Platform is off"; hvBtn.Visible = !h;
        go.Enabled = done || (proc == null && q && h);
    }
    void TurnOn() {
        if (MessageBox.Show(this, "This turns on the Windows feature \"Windows Hypervisor Platform\", which QEMU needs to run fast enough. Windows asks for administrator rights, and the PC must be restarted afterwards.\n\nVirtualisation (Intel VT-x or AMD-V) must also be on in the BIOS.", "NBTemu", MessageBoxButtons.OKCancel) != DialogResult.OK) return;
        try {
            using (var p = Process.Start(new ProcessStartInfo("dism.exe", "/online /enable-feature /featurename:HypervisorPlatform /all /norestart") { Verb = "runas", UseShellExecute = true })) p.WaitForExit();
            MessageBox.Show(this, "Restart Windows, then start NBTemu again.", "NBTemu");
        } catch (System.ComponentModel.Win32Exception) { }     // the user said no
    }
    Process Py(string args, Action<string> line, Action<int> end) {
        string py = Path.Combine(Program.Root, @"python\python.exe"); if (!File.Exists(py)) py = "py.exe";
        var p = new Process { EnableRaisingEvents = true, StartInfo = new ProcessStartInfo(py, "-u \"" + Path.Combine(Program.Root, @"tools\setup\setup.py") + "\" " + args) {
            WorkingDirectory = Program.Root, UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true, StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8 } };
        p.StartInfo.EnvironmentVariables["PYTHONUTF8"] = "1"; p.StartInfo.EnvironmentVariables["PYTHONDONTWRITEBYTECODE"] = "1";
        DataReceivedEventHandler h = (s, e) => { if (e.Data != null) Ui(() => line(e.Data)); }; p.OutputDataReceived += h; p.ErrorDataReceived += h;
        p.Start(); p.BeginOutputReadLine(); p.BeginErrorReadLine();
        new Thread(() => { p.WaitForExit(); int c = p.ExitCode; Ui(() => end(c)); }) { IsBackground = true }.Start();
        return p;
    }
    void Ui(Action a) { try { if (IsHandleCreated) BeginInvoke(a); } catch (InvalidOperationException) { } }
    void Run() {
        if (folder.Text.Trim() == "") { MessageBox.Show(this, "Choose your psdzdata folder first.", "NBTemu"); return; }
        if (Process.GetProcessesByName("kombi-emu").Length > 0) { MessageBox.Show(this, "Close the running NBTemu window first.", "NBTemu"); return; }
        error = null; log.Clear(); bar.Value = 0; step.ForeColor = Color.Black; step.Text = "Checking the folder..."; int n = 0, total = 6;
        Lock(false);
        // no quoting tricks: a Windows path cannot contain a quote; a final backslash would escape the closing one
        string f = folder.Text.Trim().Trim('"').TrimEnd('\\'); if (f.EndsWith(":")) f += "\\.";
        try { proc = Py("--psdz \"" + f + "\" --language " + lang.Text.ToLowerInvariant(), l => {
            if (l.StartsWith("@STEP ")) { var a = l.Split(new[] { ' ' }, 4); n = int.Parse(a[1]); total = int.Parse(a[2]); step.Text = n + " of " + total + ":  " + a[3]; log.AppendText(a[3] + "\r\n"); }
            else if (l.StartsWith("@PCT ")) bar.Value = Math.Min(100, Math.Max(0, ((n - 1) * 100 + int.Parse(l.Substring(5))) / total));
            else if (l.StartsWith("@ERROR ")) { error = l.Substring(7).Replace(" | ", "\r\n"); log.AppendText("\r\n" + error + "\r\n"); }
            else if (l != "@DONE") log.AppendText(l + "\r\n");
        }, c => {
            proc = null; Lock(true);
            if (c == 0) { done = true; bar.Value = 100; step.Text = "Ready."; go.Text = "Start NBTemu"; }
            else { step.ForeColor = Color.Firebrick; step.Text = "The setup did not finish: see below."; }
            Check();
        }); }
        catch (System.ComponentModel.Win32Exception) { proc = null; Lock(true); step.ForeColor = Color.Firebrick; step.Text = "The python folder is missing: unpack the whole zip."; }
    }
    void Lock(bool on) { folder.Enabled = browse.Enabled = lang.Enabled = go.Enabled = on; }
    void Closing_(object s, FormClosingEventArgs e) {
        if (proc == null) return;
        if (MessageBox.Show(this, "Stop the setup?", "NBTemu", MessageBoxButtons.YesNo) != DialogResult.Yes) { e.Cancel = true; return; }
        try { if (proc != null && !proc.HasExited) using (var k = Process.Start(new ProcessStartInfo("taskkill.exe", "/T /F /PID " + proc.Id) { CreateNoWindow = true, UseShellExecute = false })) k.WaitForExit(); } catch (InvalidOperationException) { }
    }
}
