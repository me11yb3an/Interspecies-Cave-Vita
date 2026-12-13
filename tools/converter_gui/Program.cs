using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace UdongeConverter
{
    internal static class Program
    {
        [STAThread]
        private static void Main(string[] args)
        {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);

            Options options = Options.Parse(args);
            if (options.Help)
            {
                MessageBox.Show(
                    "Interspecies Cave Converter\r\n\r\n" +
                    "GUI:\r\n" +
                    "  Run the exe with no arguments.\r\n\r\n" +
                    "Command line:\r\n" +
                    "  \"Interspecies Cave Converter.exe\" --input \"<game folder>\" " +
                    "--output \"<parent folder>\" [--skip stage2,...] [--force] " +
                    "[--log \"<file>\"]\r\n\r\n" +
                    "The converter creates \"<parent folder>\\Interspecies Cave\". " +
                    "Copy that folder to ux0:/data/ on the Vita.",
                    "Interspecies Cave Converter",
                    MessageBoxButtons.OK,
                    MessageBoxIcon.Information);
                return;
            }

            if (options.Headless)
            {
                Environment.Exit(HeadlessRunner.Run(options));
                return;
            }

            GameFont font = null;
            try
            {
                font = GameFont.LoadRequired(ProjectRoot.Find());
            }
            catch (Exception ex)
            {
                MessageBox.Show(ex.Message, "Interspecies Cave Converter",
                    MessageBoxButtons.OK, MessageBoxIcon.Error);
                return;
            }
            Application.Run(new ConverterForm(options, font));
        }
    }

    internal sealed class Options
    {
        public string Input = "";
        public string Output = "";
        public string Skip = "";
        public string LogPath = "";
        public bool Force;
        public bool Help;
        public bool Headless;
        public bool Gui;

        public static Options Parse(string[] args)
        {
            Options o = new Options();
            for (int i = 0; i < args.Length; i++)
            {
                string a = args[i].ToLowerInvariant();
                if (a == "--input" && i + 1 < args.Length) o.Input = args[++i];
                else if (a == "--output" && i + 1 < args.Length) o.Output = args[++i];
                else if (a == "--skip" && i + 1 < args.Length) o.Skip = args[++i];
                else if (a == "--log" && i + 1 < args.Length) o.LogPath = args[++i];
                else if (a == "--force") o.Force = true;
                else if (a == "--gui") o.Gui = true;
                else if (a == "--help" || a == "-h" || a == "/?") o.Help = true;
            }
            o.Headless = !o.Gui && o.Input.Length > 0 && o.Output.Length > 0;
            return o;
        }
    }

    internal static class ProjectRoot
    {
        public static string Find()
        {
            // The release EXE carries its own fixed tools, gallery inputs and
            // GUI font.  Prefer them so an old source folder cannot make a new
            // EXE run the old converter.
            string embedded = EmbeddedBundle.EnsureExtracted();
            if (embedded != null) return embedded;
            List<string> starts = new List<string>();
            starts.Add(AppDomain.CurrentDomain.BaseDirectory);
            starts.Add(Environment.CurrentDirectory);
            foreach (string start in starts)
            {
                try
                {
                    DirectoryInfo dir = new DirectoryInfo(start);
                    for (int i = 0; i < 6 && dir != null; i++)
                    {
                        string script = Path.Combine(dir.FullName, "tools", "udonge_pack.py");
                        if (File.Exists(script)) return dir.FullName;
                        dir = dir.Parent;
                    }
                }
                catch
                {
                }
            }
            return null;
        }
    }

    internal static class EmbeddedBundle
    {
        private const string ResourceName = "UdongeConverter.ConverterBundle.zip";

        public static string EnsureExtracted()
        {
            try
            {
                Assembly assembly = Assembly.GetExecutingAssembly();
                using (Stream input = assembly.GetManifestResourceStream(ResourceName))
                {
                    if (input == null) return null;
                    byte[] data;
                    using (MemoryStream buffer = new MemoryStream())
                    {
                        input.CopyTo(buffer);
                        data = buffer.ToArray();
                    }
                    string hash;
                    using (SHA256 sha = SHA256.Create())
                    {
                        byte[] digest = sha.ComputeHash(data);
                        StringBuilder sb = new StringBuilder();
                        for (int i = 0; i < 8; i++) sb.Append(digest[i].ToString("x2"));
                        hash = sb.ToString();
                    }
                    string root = Path.Combine(
                        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                        "InterspeciesCaveConverter", "bundle-" + hash);
                    string script = Path.Combine(root, "tools", "udonge_pack.py");
                    string marker = Path.Combine(root, ".complete");
                    if (File.Exists(script) && File.Exists(marker)) return root;

                    string parent = Path.GetDirectoryName(root);
                    Directory.CreateDirectory(parent);
                    if (Directory.Exists(root))
                    {
                        try { Directory.Delete(root, true); }
                        catch { return null; }
                    }
                    string zip = Path.Combine(Path.GetTempPath(),
                        "udonge-converter-" + Guid.NewGuid().ToString("N") + ".zip");
                    string temp = root + ".tmp-" + Guid.NewGuid().ToString("N");
                    try
                    {
                        File.WriteAllBytes(zip, data);
                        ZipFile.ExtractToDirectory(zip, temp);
                        Directory.Move(temp, root);
                        File.WriteAllText(marker, "ok");
                    }
                    finally
                    {
                        try { File.Delete(zip); } catch { }
                        try { if (Directory.Exists(temp)) Directory.Delete(temp, true); } catch { }
                    }
                    return File.Exists(script) ? root : null;
                }
            }
            catch
            {
                return null;
            }
        }
    }

    internal sealed class PythonInfo
    {
        public string FileName = "";
        public string Prefix = "";
        public int Major;
        public int Minor;
        public string Version = "";
    }

    internal static class PythonFinder
    {
        public static PythonInfo Find(out string error)
        {
            error = null;
            string[][] candidates = new string[][]
            {
                new string[] { "py", "-3" },
                new string[] { "python", "" },
                new string[] { "python3", "" }
            };
            string oldVersion = null;
            foreach (string[] candidate in candidates)
            {
                PythonInfo info = Probe(candidate[0], candidate[1]);
                if (info == null) continue;
                if (info.Major == 3 && info.Minor >= 10) return info;
                oldVersion = info.Version;
            }
            if (oldVersion != null)
                error = "Python " + oldVersion + " is too old. Install Python 3.10 or newer.";
            else
                error = "Python 3.10 or newer was not found. Install it from python.org " +
                        "and enable \"Add Python to PATH\".";
            return null;
        }

        private static PythonInfo Probe(string file, string prefix)
        {
            try
            {
                ProcessStartInfo psi = new ProcessStartInfo();
                psi.FileName = file;
                psi.Arguments = prefix + " -c \"import sys; print(sys.version_info[0]); " +
                                "print(sys.version_info[1])\"";
                psi.UseShellExecute = false;
                psi.CreateNoWindow = true;
                psi.RedirectStandardOutput = true;
                psi.RedirectStandardError = true;
                using (Process p = Process.Start(psi))
                {
                    if (p == null) return null;
                    if (!p.WaitForExit(10000))
                    {
                        try { p.Kill(); } catch { }
                        return null;
                    }
                    string stdout = p.StandardOutput.ReadToEnd();
                    p.StandardError.ReadToEnd();
                    if (p.ExitCode != 0) return null;
                    string[] lines = stdout.Split(
                        new char[] { '\r', '\n' },
                        StringSplitOptions.RemoveEmptyEntries);
                    if (lines.Length < 2) return null;
                    int major;
                    int minor;
                    if (!int.TryParse(lines[0].Trim(), out major)) return null;
                    if (!int.TryParse(lines[1].Trim(), out minor)) return null;
                    PythonInfo info = new PythonInfo();
                    info.FileName = file;
                    info.Prefix = prefix;
                    info.Major = major;
                    info.Minor = minor;
                    info.Version = major + "." + minor;
                    return info;
                }
            }
            catch
            {
                return null;
            }
        }
    }

    internal static class ConverterRunner
    {
        public static int Run(
            string projectRoot,
            PythonInfo python,
            string input,
            string output,
            string skip,
            Action<string> log,
            Action<Process> started)
        {
            string script = Environment.GetEnvironmentVariable("UDONGE_CONVERTER_SCRIPT");
            if (string.IsNullOrEmpty(script))
                script = Path.Combine(projectRoot, "tools", "udonge_pack.py");

            List<string> args = new List<string>();
            if (!string.IsNullOrEmpty(python.Prefix)) args.Add(python.Prefix);
            args.Add(Quote(script));
            args.Add("--game");
            args.Add(Quote(input));
            args.Add("--out");
            args.Add(Quote(output));
            if (!string.IsNullOrEmpty(skip))
            {
                args.Add("--skip");
                args.Add(Quote(skip));
            }

            ProcessStartInfo psi = new ProcessStartInfo();
            psi.FileName = python.FileName;
            psi.Arguments = string.Join(" ", args.ToArray());
            psi.WorkingDirectory = projectRoot;
            psi.UseShellExecute = false;
            psi.CreateNoWindow = true;
            psi.RedirectStandardOutput = true;
            psi.RedirectStandardError = true;

            log("Running: " + psi.FileName + " " + psi.Arguments);
            using (Process p = new Process())
            {
                p.StartInfo = psi;
                p.OutputDataReceived += delegate(object sender, DataReceivedEventArgs e)
                {
                    if (e.Data != null) log(e.Data);
                };
                p.ErrorDataReceived += delegate(object sender, DataReceivedEventArgs e)
                {
                    if (e.Data != null) log(e.Data);
                };
                p.Start();
                if (started != null) started(p);
                p.BeginOutputReadLine();
                p.BeginErrorReadLine();
                p.WaitForExit();
                return p.ExitCode;
            }
        }

        private static string Quote(string value)
        {
            return "\"" + value.Replace("\"", "\\\"") + "\"";
        }
    }

    internal static class OutputCheck
    {
        public static List<string> Missing(string output, string skip)
        {
            List<string> missing = new List<string>();
            RequireFile(output, "manifest.json", missing);
            RequireFile(output, "stats.dat", missing);
            RequireFile(output, "actors.udp", missing);
            RequireFile(output, "e12_stage.udp", missing);
            RequireFile(output, "e13_stage.udp", missing);
            RequireFile(output, "e14_stage.udp", missing);
            RequireFile(output, "stage2_shot.udp", missing);
            RequireFile(output, "e9_ball.udp", missing);

            HashSet<string> skipped = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (string s in (skip ?? "").Split(','))
            {
                string t = s.Trim();
                if (t.Length > 0) skipped.Add(t);
            }
            string[] stages = new string[] { "stage1", "stage2", "stage3", "boss1", "boss2", "boss3" };
            foreach (string stage in stages)
            {
                if (skipped.Contains(stage)) continue;
                RequireFile(output, Path.Combine("stages", stage + ".udp"), missing);
            }

            string[] dirs = new string[] { "audio", "ui", "gallery", "h", "hg", "story" };
            foreach (string dir in dirs)
            {
                if (!Directory.Exists(Path.Combine(output, dir)))
                    missing.Add(dir + "\\");
            }
            return missing;
        }

        private static void RequireFile(string output, string relative, List<string> missing)
        {
            string path = Path.Combine(output, relative);
            if (!File.Exists(path) || new FileInfo(path).Length == 0)
                missing.Add(relative);
        }
    }

    internal static class HeadlessRunner
    {
        public static int Run(Options o)
        {
            string logPath = o.LogPath;
            if (string.IsNullOrEmpty(logPath))
                logPath = Path.Combine(Path.GetTempPath(),
                    "InterspeciesCaveConverter-" + DateTime.Now.Ticks + ".log");
            try
            {
                Directory.CreateDirectory(o.Output);
            }
            catch
            {
                return 2;
            }

            using (StreamWriter writer = new StreamWriter(logPath, false, Encoding.UTF8))
            {
                writer.AutoFlush = true;
                object gate = new object();
                Action<string> log = delegate(string line)
                {
                    lock (gate) writer.WriteLine(line);
                };

                log("Interspecies Cave Converter");
                log("Input: " + o.Input);
                log("Output parent: " + o.Output);

                string root = ProjectRoot.Find();
                if (root == null)
                {
                    log("ERROR: tools\\udonge_pack.py was not found. Put the exe in the " +
                        "project folder, or in dist\\ inside it.");
                    return 3;
                }
                log("Project: " + root);

                string pyError;
                PythonInfo python = PythonFinder.Find(out pyError);
                if (python == null)
                {
                    log("ERROR: " + pyError);
                    return 4;
                }
                log("Python: " + python.Version + " (" + python.FileName + " " + python.Prefix + ")");

                string trimmedOutput = o.Output.TrimEnd(Path.DirectorySeparatorChar,
                    Path.AltDirectorySeparatorChar);
                string output;
                if (string.Equals(Path.GetFileName(trimmedOutput), "Interspecies Cave",
                    StringComparison.OrdinalIgnoreCase))
                {
                    output = trimmedOutput;
                }
                else
                {
                    output = Path.Combine(o.Output, "Interspecies Cave");
                }
                if (Directory.Exists(output))
                {
                    if (!o.Force)
                    {
                        log("ERROR: output folder already exists: " + output);
                        log("Pass --force to replace it.");
                        return 5;
                    }
                    try
                    {
                        Directory.Delete(output, true);
                    }
                    catch (Exception ex)
                    {
                        log("ERROR: cannot remove " + output + ": " + ex.Message);
                        return 6;
                    }
                }

                int code;
                try
                {
                    code = ConverterRunner.Run(root, python, o.Input, output, o.Skip, log, null);
                }
                catch (Exception ex)
                {
                    log("ERROR: " + ex.Message);
                    return 7;
                }
                if (code != 0)
                {
                    log("Converter failed with exit code " + code + ".");
                    return 8;
                }

                List<string> missing = OutputCheck.Missing(output, o.Skip);
                if (missing.Count > 0)
                {
                    log("WARNING: missing items: " + string.Join(", ", missing.ToArray()));
                    return 9;
                }
                log("Done: " + output);
                return 0;
            }
        }
    }

    internal sealed class GameFont : IDisposable
    {
        public const int CellW = 10;
        public const int CellH = 24;
        private const int First = 32;
        private const int Last = 126;

        private readonly Image atlas;
        private readonly Dictionary<Color, ImageAttributes> attributes = new Dictionary<Color, ImageAttributes>();

        public static GameFont Load(string projectRoot)
        {
            List<string> paths = new List<string>();
            if (!string.IsNullOrEmpty(projectRoot))
            {
                paths.Add(Path.Combine(projectRoot, "dist", "Interspecies Cave", "ui", "fate_font.png"));
                paths.Add(Path.Combine(projectRoot, "vita", "sce_sys", "fate_font.png"));
            }
            string baseDir = AppDomain.CurrentDomain.BaseDirectory;
            paths.Add(Path.Combine(baseDir, "Interspecies Cave", "ui", "fate_font.png"));
            paths.Add(Path.Combine(baseDir, "..", "vita", "sce_sys", "fate_font.png"));
            paths.Add(Path.Combine(Environment.CurrentDirectory, "vita", "sce_sys", "fate_font.png"));
            foreach (string path in paths)
            {
                try
                {
                    if (File.Exists(path)) return new GameFont(Image.FromFile(path));
                }
                catch
                {
                }
            }
            return null;
        }

        public static GameFont LoadRequired(string projectRoot)
        {
            GameFont font = Load(projectRoot);
            if (font == null)
                throw new FileNotFoundException(
                    "fate_font.png was not found. Put the exe in the project folder, or in dist inside it.");
            return font;
        }

        private GameFont(Image image)
        {
            if (image == null) throw new ArgumentNullException("image");
            atlas = image;
        }

        public float Measure(string text, float scale)
        {
            if (string.IsNullOrEmpty(text)) return 0f;
            return text.Length * CellW * scale;
        }

        public void DrawText(Graphics g, string text, float x, float y, float scale, Color color)
        {
            if (string.IsNullOrEmpty(text)) return;
            g.InterpolationMode = InterpolationMode.NearestNeighbor;
            g.PixelOffsetMode = PixelOffsetMode.Half;
            g.SmoothingMode = SmoothingMode.None;
            g.CompositingQuality = CompositingQuality.HighSpeed;
            ImageAttributes ia = Attributes(color);
            float cw = CellW * scale;
            float ch = CellH * scale;
            for (int i = 0; i < text.Length; i++)
            {
                char c = text[i];
                if (c < First || c > Last) c = '?';
                int cell = c - First;
                RectangleF src = new RectangleF(cell * CellW, 0, CellW, CellH);
                Rectangle dst = new Rectangle(
                    (int)Math.Round(x + i * cw),
                    (int)Math.Round(y),
                    (int)Math.Round(cw),
                    (int)Math.Round(ch));
                g.DrawImage(atlas, dst, src.X, src.Y, src.Width, src.Height,
                    GraphicsUnit.Pixel, ia);
            }
        }

        public void DrawTextCentered(Graphics g, string text, float centerX, float y,
                                     float scale, Color color)
        {
            DrawText(g, text, centerX - Measure(text, scale) * 0.5f, y, scale, color);
        }

        public void DrawTextClipped(Graphics g, string text, float x, float y,
                                    float maxWidth, float scale, Color color,
                                    bool fromEnd)
        {
            if (string.IsNullOrEmpty(text)) return;
            if (Measure(text, scale) <= maxWidth)
            {
                DrawText(g, text, x, y, scale, color);
                return;
            }
            string ellipsis = "...";
            if (Measure(ellipsis, scale) > maxWidth) return;
            int n = text.Length;
            string candidate = "";
            while (n > 0)
            {
                candidate = fromEnd
                    ? ellipsis + text.Substring(text.Length - n)
                    : text.Substring(0, n) + ellipsis;
                if (Measure(candidate, scale) <= maxWidth) break;
                n--;
            }
            if (n > 0) DrawText(g, candidate, x, y, scale, color);
        }

        public List<string> WrapText(string text, float maxWidth, float scale)
        {
            List<string> lines = new List<string>();
            if (text == null) return lines;
            string[] paragraphs = text.Replace("\r\n", "\n").Replace('\r', '\n').Split('\n');
            foreach (string paragraph in paragraphs)
            {
                if (paragraph.Length == 0)
                {
                    lines.Add("");
                    continue;
                }
                string[] words = paragraph.Split(new char[] { ' ' }, StringSplitOptions.RemoveEmptyEntries);
                string line = "";
                foreach (string word in words)
                {
                    string candidate = line.Length == 0 ? word : line + " " + word;
                    if (Measure(candidate, scale) <= maxWidth)
                    {
                        line = candidate;
                        continue;
                    }
                    if (line.Length > 0)
                    {
                        lines.Add(line);
                        line = "";
                    }
                    string rest = word;
                    while (Measure(rest, scale) > maxWidth)
                    {
                        int n = rest.Length;
                        while (n > 1 && Measure(rest.Substring(0, n), scale) > maxWidth) n--;
                        lines.Add(rest.Substring(0, n));
                        rest = rest.Substring(n);
                    }
                    line = rest;
                }
                if (line.Length > 0) lines.Add(line);
            }
            return lines;
        }

        private ImageAttributes Attributes(Color color)
        {
            ImageAttributes ia;
            if (attributes.TryGetValue(color, out ia)) return ia;
            float r = color.R / 255f;
            float g = color.G / 255f;
            float b = color.B / 255f;
            float a = color.A / 255f;
            ColorMatrix cm = new ColorMatrix(new float[][]
            {
                new float[] { r, 0, 0, 0, 0 },
                new float[] { 0, g, 0, 0, 0 },
                new float[] { 0, 0, b, 0, 0 },
                new float[] { 0, 0, 0, a, 0 },
                new float[] { 0, 0, 0, 0, 1 }
            });
            ia = new ImageAttributes();
            ia.SetColorMatrix(cm, ColorMatrixFlag.Default, ColorAdjustType.Bitmap);
            attributes[color] = ia;
            return ia;
        }

        public void Dispose()
        {
            if (atlas != null) atlas.Dispose();
            foreach (ImageAttributes ia in attributes.Values) ia.Dispose();
            attributes.Clear();
        }
    }

    internal enum ProgressState
    {
        Idle,
        Running,
        Success,
        Error,
        Cancelled
    }

    internal static class GameDraw
    {
        public static readonly Color Background = Color.FromArgb(8, 6, 12);
        public static readonly Color Card = Color.FromArgb(18, 14, 26);
        public static readonly Color Accent = Color.FromArgb(170, 80, 210);
        public static readonly Color TitleRed = Color.FromArgb(255, 130, 130);
        public static readonly Color Body = Color.FromArgb(210, 210, 225);
        public static readonly Color Path = Color.FromArgb(255, 255, 255);
        public static readonly Color Note = Color.FromArgb(175, 175, 195);
        public static readonly Color Success = Color.FromArgb(200, 200, 215);
        public static readonly Color Error = Color.FromArgb(240, 180, 160);
        public static readonly Color ErrorSoft = Color.FromArgb(220, 180, 160);
        public static readonly Color Field = Color.FromArgb(10, 8, 16);
        public static readonly Color FieldBorder = Color.FromArgb(60, 50, 80);
        public static readonly Color Button = Color.FromArgb(30, 24, 42);
        public static readonly Color ButtonHover = Color.FromArgb(45, 35, 60);
        public static readonly Color ButtonPress = Color.FromArgb(20, 16, 30);
        public static readonly Color ButtonPrimary = Color.FromArgb(40, 28, 52);
        public static readonly Color ButtonPrimaryHover = Color.FromArgb(60, 40, 78);
        public static readonly Color ButtonBorder = Color.FromArgb(90, 70, 120);
        public static readonly Color ButtonDisabled = Color.FromArgb(24, 20, 32);
        public static readonly Color ButtonDisabledBorder = Color.FromArgb(50, 42, 62);
        public static readonly Color ButtonDisabledText = Color.FromArgb(110, 105, 125);
        public static readonly Color Placeholder = Color.FromArgb(120, 115, 135);

        public static void DrawCard(Graphics g, Rectangle rect)
        {
            using (SolidBrush b = new SolidBrush(Color.FromArgb(245, Card)))
                g.FillRectangle(b, rect);
            using (SolidBrush b = new SolidBrush(Accent))
                g.FillRectangle(b, new Rectangle(rect.X, rect.Y, rect.Width, 5));
        }

        public static void DrawField(Graphics g, Rectangle rect, string text,
                                     string placeholder, GameFont font)
        {
            using (SolidBrush b = new SolidBrush(Field)) g.FillRectangle(b, rect);
            using (Pen p = new Pen(FieldBorder))
                g.DrawRectangle(p, rect.X, rect.Y, rect.Width - 1, rect.Height - 1);
            if (string.IsNullOrEmpty(text))
                font.DrawTextClipped(g, placeholder, rect.X + 8, rect.Y + 5,
                    rect.Width - 16, 1.0f, Placeholder, false);
            else
                font.DrawTextClipped(g, text, rect.X + 8, rect.Y + 5,
                    rect.Width - 16, 1.0f, Path, true);
        }

        public static void DrawPanel(Graphics g, Rectangle rect)
        {
            using (SolidBrush b = new SolidBrush(Field)) g.FillRectangle(b, rect);
            using (Pen p = new Pen(FieldBorder))
                g.DrawRectangle(p, rect.X, rect.Y, rect.Width - 1, rect.Height - 1);
        }

        public static void DrawButton(Graphics g, Rectangle rect, string text,
                                      GameFont font, bool hover, bool pressed,
                                      bool enabled, bool primary)
        {
            Color fill;
            Color border;
            Color textColor;
            if (!enabled)
            {
                fill = ButtonDisabled;
                border = ButtonDisabledBorder;
                textColor = ButtonDisabledText;
            }
            else if (pressed)
            {
                fill = ButtonPress;
                border = Accent;
                textColor = Path;
            }
            else if (hover)
            {
                fill = primary ? ButtonPrimaryHover : ButtonHover;
                border = primary ? Color.FromArgb(200, 120, 240) : Accent;
                textColor = Path;
            }
            else
            {
                fill = primary ? ButtonPrimary : Button;
                border = primary ? Accent : ButtonBorder;
                textColor = Path;
            }
            using (SolidBrush b = new SolidBrush(fill)) g.FillRectangle(b, rect);
            using (Pen p = new Pen(border))
                g.DrawRectangle(p, rect.X, rect.Y, rect.Width - 1, rect.Height - 1);
            font.DrawTextCentered(g, text, rect.X + rect.Width * 0.5f,
                rect.Y + (rect.Height - GameFont.CellH) * 0.5f, 1.0f, textColor);
        }

        public static void DrawProgress(Graphics g, Rectangle rect,
                                        ProgressState state, float phase)
        {
            using (SolidBrush b = new SolidBrush(Field)) g.FillRectangle(b, rect);
            using (Pen p = new Pen(FieldBorder))
                g.DrawRectangle(p, rect.X, rect.Y, rect.Width - 1, rect.Height - 1);
            Rectangle inner = new Rectangle(rect.X + 2, rect.Y + 2,
                rect.Width - 4, rect.Height - 4);
            if (state == ProgressState.Running)
            {
                int w = Math.Min(120, inner.Width);
                int x = inner.X + (int)(phase * (inner.Width - w));
                using (SolidBrush b = new SolidBrush(Accent))
                    g.FillRectangle(b, x, inner.Y, w, inner.Height);
            }
            else if (state == ProgressState.Success)
            {
                using (SolidBrush b = new SolidBrush(Accent)) g.FillRectangle(b, inner);
            }
            else if (state == ProgressState.Error)
            {
                using (SolidBrush b = new SolidBrush(TitleRed)) g.FillRectangle(b, inner);
            }
            else if (state == ProgressState.Cancelled)
            {
                using (SolidBrush b = new SolidBrush(ErrorSoft)) g.FillRectangle(b, inner);
            }
        }
    }

    internal sealed class GameCanvas : Control
    {
        private enum Button
        {
            None,
            BrowseInput,
            BrowseOutput,
            Convert,
            Cancel,
            Open,
            ViewLog
        }

        private readonly GameFont font;
        private string inputPath = "";
        private string outputPath = "";
        private string statusText = "Ready.";
        private Color statusColor = GameDraw.Success;
        private List<string> logLines = new List<string>();
        private bool running;
        private bool canOpen;
        private bool canViewLog;
        private ProgressState progressState = ProgressState.Idle;
        private float progressPhase;
        private Button hover = Button.None;
        private Button pressed = Button.None;

        public event EventHandler BrowseInputClicked;
        public event EventHandler BrowseOutputClicked;
        public event EventHandler ConvertClicked;
        public event EventHandler CancelClicked;
        public event EventHandler OpenClicked;
        public event EventHandler ViewLogClicked;

        public GameCanvas(GameFont font)
        {
            this.font = font;
            SetStyle(ControlStyles.AllPaintingInWmPaint |
                     ControlStyles.UserPaint |
                     ControlStyles.OptimizedDoubleBuffer |
                     ControlStyles.ResizeRedraw |
                     ControlStyles.Selectable, true);
            BackColor = GameDraw.Background;
            TabStop = true;
            Size = new Size(768, 600);
        }

        public void SetInputPath(string value)
        {
            if (IsDisposed) return;
            inputPath = value ?? "";
            Invalidate();
        }

        public void SetOutputPath(string value)
        {
            if (IsDisposed) return;
            outputPath = value ?? "";
            Invalidate();
        }

        public void SetStatus(string text, Color color)
        {
            if (IsDisposed) return;
            statusText = text ?? "";
            statusColor = color;
            Invalidate();
        }

        public void SetRunning(bool value)
        {
            if (IsDisposed) return;
            running = value;
            if (value)
            {
                hover = Button.None;
                pressed = Button.None;
            }
            Invalidate();
        }

        public void SetCanOpen(bool value)
        {
            if (IsDisposed) return;
            canOpen = value;
            Invalidate();
        }

        public void SetCanViewLog(bool value)
        {
            if (IsDisposed) return;
            canViewLog = value;
            Invalidate();
        }

        public void SetProgress(ProgressState state, float phase)
        {
            if (IsDisposed) return;
            progressState = state;
            progressPhase = phase;
            Invalidate();
        }

        public void SetLogLines(List<string> lines)
        {
            if (IsDisposed) return;
            logLines = lines ?? new List<string>();
            Invalidate();
        }

        public void Render(Graphics g)
        {
            g.Clear(GameDraw.Background);
            GameDraw.DrawCard(g, new Rectangle(0, 0, Width, Height));

            font.DrawTextCentered(g, "INTERSPECIES CAVE", Width * 0.5f, 28f,
                2.6f, GameDraw.TitleRed);
            font.DrawTextCentered(g, "Data Converter", Width * 0.5f, 94f,
                1.2f, GameDraw.Body);

            font.DrawText(g, "Select the Steam game folder (contains UdonGame_Data).",
                48f, 132f, 1.1f, GameDraw.Body);
            GameDraw.DrawField(g, new Rectangle(48, 160, 588, 34), inputPath,
                "No folder selected.", font);
            GameDraw.DrawButton(g, new Rectangle(648, 160, 72, 34), "BROWSE",
                font, hover == Button.BrowseInput, pressed == Button.BrowseInput,
                !running, false);

            font.DrawText(g, "Select where to save the converted folder.",
                48f, 204f, 1.1f, GameDraw.Body);
            GameDraw.DrawField(g, new Rectangle(48, 232, 588, 34), outputPath,
                "No folder selected.", font);
            GameDraw.DrawButton(g, new Rectangle(648, 232, 72, 34), "BROWSE",
                font, hover == Button.BrowseOutput, pressed == Button.BrowseOutput,
                !running, false);

            font.DrawText(g, "The converter creates a folder named",
                48f, 276f, 0.9f, GameDraw.Note);
            font.DrawText(g, "\"Interspecies Cave\" inside this location.",
                48f, 296f, 0.9f, GameDraw.Note);

            font.DrawTextClipped(g, statusText, 48f, 328f, 672f, 1.0f,
                statusColor, false);
            GameDraw.DrawProgress(g, new Rectangle(48, 360, 672, 8),
                progressState, progressPhase);

            GameDraw.DrawButton(g, new Rectangle(84, 380, 150, 36), "CONVERT",
                font, hover == Button.Convert, pressed == Button.Convert,
                !running, true);
            GameDraw.DrawButton(g, new Rectangle(246, 380, 120, 36), "CANCEL",
                font, hover == Button.Cancel, pressed == Button.Cancel,
                running, false);
            GameDraw.DrawButton(g, new Rectangle(378, 380, 170, 36), "OPEN FOLDER",
                font, hover == Button.Open, pressed == Button.Open,
                canOpen && !running, false);
            GameDraw.DrawButton(g, new Rectangle(560, 380, 124, 36), "VIEW LOG",
                font, hover == Button.ViewLog, pressed == Button.ViewLog,
                canViewLog, false);

            GameDraw.DrawPanel(g, new Rectangle(48, 432, 672, 128));
            if (logLines == null || logLines.Count == 0)
            {
                font.DrawText(g, "Converter output will appear here.",
                    56f, 440f, 0.8f, GameDraw.Placeholder);
            }
            else
            {
                int start = Math.Max(0, logLines.Count - 6);
                for (int i = start; i < logLines.Count; i++)
                {
                    font.DrawTextClipped(g, logLines[i], 56f,
                        440f + (i - start) * 19f, 656f, 0.8f,
                        GameDraw.Note, false);
                }
            }

            font.DrawText(g, "Copy the Interspecies Cave folder to ux0:/data/.",
                48f, 570f, 0.9f, GameDraw.Note);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            base.OnPaint(e);
            Render(e.Graphics);
        }

        protected override void OnMouseMove(MouseEventArgs e)
        {
            base.OnMouseMove(e);
            Button b = HitTest(e.Location);
            if (b != hover)
            {
                hover = b;
                Cursor = b != Button.None && IsEnabled(b)
                    ? Cursors.Hand : Cursors.Default;
                Invalidate();
            }
        }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            Button b = HitTest(e.Location);
            if (b != Button.None && IsEnabled(b))
            {
                pressed = b;
                Focus();
                Invalidate();
            }
        }

        protected override void OnMouseUp(MouseEventArgs e)
        {
            base.OnMouseUp(e);
            Button b = HitTest(e.Location);
            Button was = pressed;
            pressed = Button.None;
            Invalidate();
            if (b == was && b != Button.None && IsEnabled(b)) Raise(b);
        }

        protected override void OnMouseLeave(EventArgs e)
        {
            base.OnMouseLeave(e);
            hover = Button.None;
            pressed = Button.None;
            Cursor = Cursors.Default;
            Invalidate();
        }

        private Button HitTest(Point p)
        {
            if (new Rectangle(48, 160, 588, 34).Contains(p)) return Button.BrowseInput;
            if (new Rectangle(648, 160, 72, 34).Contains(p)) return Button.BrowseInput;
            if (new Rectangle(48, 232, 588, 34).Contains(p)) return Button.BrowseOutput;
            if (new Rectangle(648, 232, 72, 34).Contains(p)) return Button.BrowseOutput;
            if (new Rectangle(84, 380, 150, 36).Contains(p)) return Button.Convert;
            if (new Rectangle(246, 380, 120, 36).Contains(p)) return Button.Cancel;
            if (new Rectangle(378, 380, 170, 36).Contains(p)) return Button.Open;
            if (new Rectangle(560, 380, 124, 36).Contains(p)) return Button.ViewLog;
            return Button.None;
        }

        private bool IsEnabled(Button b)
        {
            if (b == Button.BrowseInput || b == Button.BrowseOutput || b == Button.Convert)
                return !running;
            if (b == Button.Cancel) return running;
            if (b == Button.Open) return canOpen && !running;
            if (b == Button.ViewLog) return canViewLog;
            return false;
        }

        private void Raise(Button b)
        {
            if (b == Button.BrowseInput && BrowseInputClicked != null)
                BrowseInputClicked(this, EventArgs.Empty);
            else if (b == Button.BrowseOutput && BrowseOutputClicked != null)
                BrowseOutputClicked(this, EventArgs.Empty);
            else if (b == Button.Convert && ConvertClicked != null)
                ConvertClicked(this, EventArgs.Empty);
            else if (b == Button.Cancel && CancelClicked != null)
                CancelClicked(this, EventArgs.Empty);
            else if (b == Button.Open && OpenClicked != null)
                OpenClicked(this, EventArgs.Empty);
            else if (b == Button.ViewLog && ViewLogClicked != null)
                ViewLogClicked(this, EventArgs.Empty);
        }
    }

    internal static class GameDialog
    {
        public static void Info(IWin32Window owner, GameFont font, string title, string message)
        {
            using (GameDialogForm f = new GameDialogForm(font, title, message, false,
                GameDraw.Path, GameDraw.Success))
                f.ShowDialog(owner);
        }

        public static void Warn(IWin32Window owner, GameFont font, string title, string message)
        {
            using (GameDialogForm f = new GameDialogForm(font, title, message, false,
                GameDraw.Error, GameDraw.Body))
                f.ShowDialog(owner);
        }

        public static void Error(IWin32Window owner, GameFont font, string title, string message)
        {
            using (GameDialogForm f = new GameDialogForm(font, title, message, false,
                GameDraw.TitleRed, GameDraw.Body))
                f.ShowDialog(owner);
        }

        public static bool Confirm(IWin32Window owner, GameFont font, string title, string message)
        {
            using (GameDialogForm f = new GameDialogForm(font, title, message, true,
                GameDraw.TitleRed, GameDraw.Body))
            {
                f.ShowDialog(owner);
                return f.Result;
            }
        }
    }

    internal sealed class GameDialogForm : Form
    {
        private readonly GameDialogCanvas canvas;
        private bool result;

        public bool Result { get { return result; } }

        public GameDialogForm(GameFont font, string title, string message,
                              bool confirm, Color titleColor, Color bodyColor)
        {
            Text = "Interspecies Cave Converter";
            FormBorderStyle = FormBorderStyle.FixedDialog;
            StartPosition = FormStartPosition.CenterParent;
            BackColor = GameDraw.Background;
            ShowInTaskbar = false;
            MinimizeBox = false;
            MaximizeBox = false;
            KeyPreview = true;
            AutoScaleMode = AutoScaleMode.None;

            List<string> lines = font.WrapText(message, 520f, 0.9f);
            int cardWidth = 600;
            int cardHeight = Math.Max(260, 80 + lines.Count * 22 + 70);
            ClientSize = new Size(cardWidth + 40, cardHeight + 40);

            canvas = new GameDialogCanvas(font, title, lines, titleColor, bodyColor,
                confirm, cardWidth, cardHeight);
            canvas.Location = new Point(20, 20);
            canvas.Size = new Size(cardWidth, cardHeight);
            canvas.Accept += delegate { Accept(); };
            canvas.Cancel += delegate { Cancel(); };
            Controls.Add(canvas);

            KeyDown += delegate(object sender, KeyEventArgs e)
            {
                if (e.KeyCode == Keys.Enter)
                {
                    Accept();
                    e.Handled = true;
                }
                else if (e.KeyCode == Keys.Escape)
                {
                    Cancel();
                    e.Handled = true;
                }
            };
        }

        private void Accept()
        {
            result = true;
            DialogResult = DialogResult.OK;
            Close();
        }

        private void Cancel()
        {
            result = false;
            DialogResult = DialogResult.Cancel;
            Close();
        }
    }

    internal sealed class GameDialogCanvas : Control
    {
        private readonly GameFont font;
        private readonly string title;
        private readonly List<string> lines;
        private readonly Color titleColor;
        private readonly Color bodyColor;
        private readonly bool confirm;
        private readonly Rectangle acceptRect;
        private readonly Rectangle cancelRect;
        private int hover = -1;
        private int pressed = -1;

        public event EventHandler Accept;
        public event EventHandler Cancel;

        public GameDialogCanvas(GameFont font, string title, List<string> lines,
                                Color titleColor, Color bodyColor,
                                bool confirm, int width, int height)
        {
            this.font = font;
            this.title = title;
            this.lines = lines;
            this.titleColor = titleColor;
            this.bodyColor = bodyColor;
            this.confirm = confirm;
            SetStyle(ControlStyles.AllPaintingInWmPaint |
                     ControlStyles.UserPaint |
                     ControlStyles.OptimizedDoubleBuffer |
                     ControlStyles.ResizeRedraw |
                     ControlStyles.Selectable, true);
            BackColor = GameDraw.Background;
            TabStop = true;
            Size = new Size(width, height);

            int y = height - 56;
            if (confirm)
            {
                int x = (width - 260) / 2;
                acceptRect = new Rectangle(x, y, 120, 36);
                cancelRect = new Rectangle(x + 140, y, 120, 36);
            }
            else
            {
                acceptRect = new Rectangle((width - 140) / 2, y, 140, 36);
                cancelRect = Rectangle.Empty;
            }
        }

        public void Render(Graphics g)
        {
            g.Clear(GameDraw.Background);
            GameDraw.DrawCard(g, new Rectangle(0, 0, Width, Height));
            font.DrawTextCentered(g, title, Width * 0.5f, 24f, 1.8f, titleColor);
            for (int i = 0; i < lines.Count; i++)
            {
                font.DrawTextCentered(g, lines[i], Width * 0.5f,
                    80f + i * 22f, 0.9f, bodyColor);
            }
            GameDraw.DrawButton(g, acceptRect, confirm ? "YES" : "OK", font,
                hover == 0, pressed == 0, true, true);
            if (confirm)
            {
                GameDraw.DrawButton(g, cancelRect, "NO", font,
                    hover == 1, pressed == 1, true, false);
            }
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            base.OnPaint(e);
            Render(e.Graphics);
        }

        protected override void OnMouseMove(MouseEventArgs e)
        {
            base.OnMouseMove(e);
            int hit = HitTest(e.Location);
            if (hit != hover)
            {
                hover = hit;
                Cursor = hit >= 0 ? Cursors.Hand : Cursors.Default;
                Invalidate();
            }
        }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            int hit = HitTest(e.Location);
            if (hit >= 0)
            {
                pressed = hit;
                Focus();
                Invalidate();
            }
        }

        protected override void OnMouseUp(MouseEventArgs e)
        {
            base.OnMouseUp(e);
            int hit = HitTest(e.Location);
            int was = pressed;
            pressed = -1;
            Invalidate();
            if (hit == was && hit >= 0)
            {
                if (hit == 0 && Accept != null) Accept(this, EventArgs.Empty);
                else if (hit == 1 && Cancel != null) Cancel(this, EventArgs.Empty);
            }
        }

        protected override void OnMouseLeave(EventArgs e)
        {
            base.OnMouseLeave(e);
            hover = -1;
            pressed = -1;
            Cursor = Cursors.Default;
            Invalidate();
        }

        private int HitTest(Point p)
        {
            if (acceptRect.Contains(p)) return 0;
            if (confirm && cancelRect.Contains(p)) return 1;
            return -1;
        }
    }

    internal sealed class ConverterForm : Form
    {
        private readonly GameFont gameFont;
        private readonly GameCanvas canvas;
        private readonly Timer progressTimer;
        private readonly List<string> logLines = new List<string>();
        private readonly object logGate = new object();
        private string inputPath = "";
        private string outputPath = "";
        private string lastOutput = "";
        private string logPath = "";
        private StreamWriter logWriter;
        private bool running;
        private bool cancelled;
        private bool closing;
        private Process currentProcess;
        private float progressPhase;

        public ConverterForm(Options options, GameFont font)
        {
            Text = "Interspecies Cave Converter";
            try
            {
                Icon = System.Drawing.Icon.ExtractAssociatedIcon(Application.ExecutablePath);
            }
            catch
            {
            }
            ClientSize = new Size(900, 660);
            MinimumSize = new Size(820, 680);
            StartPosition = FormStartPosition.CenterScreen;
            BackColor = GameDraw.Background;
            FormBorderStyle = FormBorderStyle.FixedSingle;
            MaximizeBox = false;
            KeyPreview = true;
            AutoScaleMode = AutoScaleMode.None;
            DoubleBuffered = true;

            gameFont = font;
            canvas = new GameCanvas(font);
            canvas.Size = new Size(768, 600);
            canvas.Location = new Point((ClientSize.Width - canvas.Width) / 2,
                                        (ClientSize.Height - canvas.Height) / 2);
            canvas.BrowseInputClicked += delegate { BrowseInput(); };
            canvas.BrowseOutputClicked += delegate { BrowseOutput(); };
            canvas.ConvertClicked += delegate { ConvertClicked(); };
            canvas.CancelClicked += delegate { CancelClicked(); };
            canvas.OpenClicked += delegate { OpenClicked(); };
            canvas.ViewLogClicked += delegate { ViewLogClicked(); };
            Controls.Add(canvas);

            progressTimer = new Timer();
            progressTimer.Interval = 30;
            progressTimer.Tick += delegate
            {
                progressPhase += 0.02f;
                if (progressPhase > 1f) progressPhase -= 1f;
                canvas.SetProgress(ProgressState.Running, progressPhase);
            };

            canvas.SetStatus("Ready.", GameDraw.Success);
            canvas.SetCanViewLog(false);
            if (options.Input.Length > 0) inputPath = options.Input;
            if (options.Output.Length > 0) outputPath = options.Output;
            canvas.SetInputPath(inputPath);
            canvas.SetOutputPath(outputPath);
            Shown += delegate { AutoFill(); };
            FormClosing += FormClosingHandler;
            KeyDown += FormKeyDown;
        }

        private void AutoFill()
        {
            if (inputPath.Length == 0)
            {
                string game = FindGameFolder();
                if (game.Length > 0)
                {
                    inputPath = game;
                    canvas.SetInputPath(inputPath);
                }
            }
            if (outputPath.Length == 0)
            {
                outputPath = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
                canvas.SetOutputPath(outputPath);
            }
        }

        private void BrowseInput()
        {
            using (FolderBrowserDialog dialog = new FolderBrowserDialog())
            {
                dialog.Description = "Select the Steam game folder that contains UdonGame_Data.";
                dialog.ShowNewFolderButton = false;
                if (Directory.Exists(inputPath)) dialog.SelectedPath = inputPath;
                if (dialog.ShowDialog(this) == DialogResult.OK)
                {
                    inputPath = dialog.SelectedPath;
                    canvas.SetInputPath(inputPath);
                }
            }
        }

        private void BrowseOutput()
        {
            using (FolderBrowserDialog dialog = new FolderBrowserDialog())
            {
                dialog.Description = "Select the folder where the converted \"Interspecies Cave\" folder will be created.";
                dialog.ShowNewFolderButton = true;
                if (Directory.Exists(outputPath)) dialog.SelectedPath = outputPath;
                if (dialog.ShowDialog(this) == DialogResult.OK)
                {
                    outputPath = dialog.SelectedPath;
                    canvas.SetOutputPath(outputPath);
                }
            }
        }

        private async void ConvertClicked()
        {
            if (running) return;
            string input = inputPath.Trim();
            string parent = outputPath.Trim();
            if (!Directory.Exists(input))
            {
                GameDialog.Error(this, gameFont, "GAME DATA NOT FOUND",
                    "Select a game folder that exists.");
                return;
            }
            if (parent.Length == 0)
            {
                GameDialog.Error(this, gameFont, "OUTPUT FOLDER ERROR",
                    "Select an output location.");
                return;
            }
            try
            {
                Directory.CreateDirectory(parent);
            }
            catch (Exception ex)
            {
                GameDialog.Error(this, gameFont, "OUTPUT FOLDER ERROR",
                    "The folder could not be created.\n" +
                    "Create it manually, then copy the data.\n\n" + ex.Message);
                return;
            }

            string trimmedParent = parent.TrimEnd(Path.DirectorySeparatorChar,
                Path.AltDirectorySeparatorChar);
            string output;
            if (string.Equals(Path.GetFileName(trimmedParent), "Interspecies Cave",
                StringComparison.OrdinalIgnoreCase))
            {
                output = trimmedParent;
            }
            else
            {
                output = Path.Combine(parent, "Interspecies Cave");
            }
            if (Directory.Exists(output))
            {
                if (!GameDialog.Confirm(this, gameFont, "REPLACE FOLDER?",
                    "This folder already exists:\n" + output +
                    "\n\nDelete it and convert again?"))
                    return;
                try
                {
                    Directory.Delete(output, true);
                }
                catch (Exception ex)
                {
                    GameDialog.Error(this, gameFont, "OUTPUT FOLDER ERROR",
                        "The folder could not be removed.\n\n" + ex.Message);
                    return;
                }
            }

            string root = ProjectRoot.Find();
            if (root == null)
            {
                GameDialog.Error(this, gameFont, "CONVERTER FILES MISSING",
                    "tools\\udonge_pack.py was not found.\n\n" +
                    "Put this exe in the project folder, or in the dist folder inside it.");
                return;
            }

            string pyError;
            PythonInfo python = PythonFinder.Find(out pyError);
            if (python == null)
            {
                GameDialog.Error(this, gameFont, "PYTHON MISSING", pyError);
                return;
            }

            running = true;
            cancelled = false;
            closing = false;
            lastOutput = output;
            logPath = Path.Combine(Path.GetTempPath(),
                "InterspeciesCaveConverter-" + DateTime.Now.Ticks + ".log");
            logLines.Clear();
            canvas.SetLogLines(logLines);
            try
            {
                logWriter = new StreamWriter(logPath, false, Encoding.UTF8);
                logWriter.AutoFlush = true;
            }
            catch
            {
                logWriter = null;
            }
            AppendLog("Project: " + root);
            AppendLog("Python: " + python.Version + " (" + python.FileName + " " + python.Prefix + ")");
            AppendLog("Input: " + input);
            AppendLog("Output: " + output);
            AppendLog("");
            SetRunning(true);

            int code = -1;
            try
            {
                code = await Task.Run(delegate
                {
                    return ConverterRunner.Run(root, python, input, output, "", AppendLog,
                        delegate(Process p) { currentProcess = p; });
                });
            }
            catch (Exception ex)
            {
                AppendLog("ERROR: " + ex.Message);
            }

            if (closing || IsDisposed) return;
            running = false;
            currentProcess = null;
            if (logWriter != null)
            {
                logWriter.Dispose();
                logWriter = null;
            }
            SetRunning(false);

            if (cancelled)
            {
                canvas.SetStatus("Cancelled.", GameDraw.ErrorSoft);
                canvas.SetProgress(ProgressState.Cancelled, 0f);
                AppendLog("Cancelled by the user.");
                return;
            }

            if (code == 0)
            {
                List<string> missing = OutputCheck.Missing(output, "");
                if (missing.Count == 0)
                {
                    canvas.SetStatus("Done. Copy the Interspecies Cave folder to ux0:/data/.",
                        GameDraw.Success);
                    canvas.SetProgress(ProgressState.Success, 0f);
                    canvas.SetCanOpen(true);
                    GameDialog.Info(this, gameFont, "CONVERSION FINISHED",
                        "The folder has been created for you.\n\n" +
                        "Copy the converted data folder to:\n" +
                        "ux0:/data/Interspecies Cave\n\n" +
                        "manifest.json must be directly inside.");
                }
                else
                {
                    canvas.SetStatus("Finished, but some files are missing.", GameDraw.Note);
                    canvas.SetProgress(ProgressState.Error, 0f);
                    canvas.SetCanOpen(true);
                    GameDialog.Warn(this, gameFont, "GAME DATA IS INCOMPLETE",
                        "The converter finished, but these items are missing:\n\n" +
                        string.Join("\n", missing.ToArray()) +
                        "\n\nCheck the log, then run the converter again.");
                }
            }
            else
            {
                canvas.SetStatus("Conversion failed. See the log.", GameDraw.Error);
                canvas.SetProgress(ProgressState.Error, 0f);
                canvas.SetCanOpen(Directory.Exists(output));
                GameDialog.Error(this, gameFont, "CONVERSION FAILED",
                    "The converter failed. See the log for details.");
            }
        }

        private void SetRunning(bool value)
        {
            canvas.SetRunning(value);
            canvas.SetCanOpen(!value && lastOutput.Length > 0 && Directory.Exists(lastOutput));
            canvas.SetCanViewLog(logPath.Length > 0 && File.Exists(logPath));
            if (value)
            {
                canvas.SetStatus("Converting... This can take several minutes.", GameDraw.Path);
                canvas.SetProgress(ProgressState.Running, progressPhase);
                progressTimer.Start();
            }
            else
            {
                progressTimer.Stop();
            }
            canvas.Invalidate();
        }

        private void AppendLog(string line)
        {
            if (logWriter != null)
            {
                lock (logGate)
                {
                    try { logWriter.WriteLine(line); } catch { }
                }
            }
            if (IsDisposed) return;
            if (InvokeRequired)
            {
                try
                {
                    BeginInvoke((Action)delegate { AppendLog(line); });
                }
                catch
                {
                }
                return;
            }
            logLines.Add(line);
            if (logLines.Count > 500) logLines.RemoveAt(0);
            canvas.SetLogLines(logLines);
        }

        private void CancelClicked()
        {
            cancelled = true;
            Process p = currentProcess;
            if (p != null)
            {
                try { if (!p.HasExited) p.Kill(); } catch { }
            }
            canvas.SetStatus("Cancelling...", GameDraw.ErrorSoft);
        }

        private void OpenClicked()
        {
            if (lastOutput.Length == 0 || !Directory.Exists(lastOutput)) return;
            try
            {
                ProcessStartInfo psi = new ProcessStartInfo();
                psi.FileName = "explorer.exe";
                psi.Arguments = "\"" + lastOutput + "\"";
                psi.UseShellExecute = true;
                Process.Start(psi);
            }
            catch
            {
            }
        }

        private void ViewLogClicked()
        {
            if (logPath.Length == 0 || !File.Exists(logPath)) return;
            try
            {
                ProcessStartInfo psi = new ProcessStartInfo();
                psi.FileName = "notepad.exe";
                psi.Arguments = "\"" + logPath + "\"";
                psi.UseShellExecute = true;
                Process.Start(psi);
            }
            catch
            {
            }
        }

        private void FormKeyDown(object sender, KeyEventArgs e)
        {
            if (e.KeyCode == Keys.Enter)
            {
                if (!running) ConvertClicked();
                e.Handled = true;
            }
            else if (e.KeyCode == Keys.Escape)
            {
                if (running) CancelClicked();
                else Close();
                e.Handled = true;
            }
        }

        private void FormClosingHandler(object sender, FormClosingEventArgs e)
        {
            if (!running) return;
            if (!GameDialog.Confirm(this, gameFont, "CLOSE?",
                "The conversion is still running. Close anyway?"))
            {
                e.Cancel = true;
                return;
            }
            closing = true;
            progressTimer.Stop();
            Process p = currentProcess;
            if (p != null)
            {
                try { if (!p.HasExited) p.Kill(); } catch { }
            }
        }

        private static string FindGameFolder()
        {
            string root = ProjectRoot.Find();
            List<string> candidates = new List<string>();
            if (root != null) candidates.Add(Path.Combine(root, "UdonGame"));
            string pf86 = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86);
            string pf = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
            string[] names = new string[] { "UdonGame", "Udonge in Interspecies Cave" };
            foreach (string name in names)
            {
                candidates.Add(Path.Combine(pf86, "Steam", "steamapps", "common", name));
                candidates.Add(Path.Combine(pf, "Steam", "steamapps", "common", name));
                candidates.Add(Path.Combine("D:\\", "SteamLibrary", "steamapps", "common", name));
            }
            foreach (string candidate in candidates)
            {
                try
                {
                    if (Directory.Exists(Path.Combine(candidate, "UdonGame_Data")))
                        return candidate;
                }
                catch
                {
                }
            }
            return "";
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing)
            {
                if (progressTimer != null)
                {
                    progressTimer.Stop();
                    progressTimer.Dispose();
                }
                if (logWriter != null) logWriter.Dispose();
                if (gameFont != null) gameFont.Dispose();
            }
            base.Dispose(disposing);
        }
    }
}
