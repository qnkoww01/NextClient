// CYBER CS 1.6 launcher: starts the NextClient launcher (cybercs16.exe) and shows Discord Rich Presence while it runs.
// Shows "In Main Menu" or "Playing in: IP:PORT" (read from cstrike\cyber_state.txt, written by client.dll).
// Build with build.bat (uses csc.exe that ships with Windows, no installs needed).
using System;
using System.Diagnostics;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.IO.Pipes;
using System.Text;
using System.Threading;
using System.Windows.Forms;
using System.Text.RegularExpressions;
using Microsoft.Win32;
using System.Drawing;
using System.Web.Script.Serialization;

static class CyberLauncher
{
    // ===== EDIT THESE =====
    const string CLIENT_ID  = "1572511608767254620";   // Discord Developer Portal -> your app -> Application ID
    const string GAME_EXE   = "cybercs16.exe";           // the NextClient launcher (2.5.x), next to this file
    const string MOD_DIR    = "cstrike";               // game folder where client.dll writes cyber_state.txt
    const string MENU_TEXT  = "In Main Menu";
    const string BOTS_TEXT  = "Playing with Bots";   // New Game (local server with bots)
    const string SERVER_PRE = "";          // followed by IP:PORT
    const string LARGE_IMG  = "1797362574734";         // Art Asset name or ID from Rich Presence -> Add Image(s)
    const string LARGE_TEXT = "cyber-devs.org";
    const string WEB_URL    = "https://cyber-devs.org";   // "Visit Website" button
    const string BTN_WEB    = "Visit Website";
    const string BTN_JOIN   = "Join Game";                // opens JOIN_URL?ip=IP:PORT
    const string JOIN_URL   = "https://cyber-devs.org/join.php?ip=";   // fallback only: used if Discord refuses the steam:// button
    const string STEAM_JOIN = "steam://connect/";      // "Join Game" button opens steam://connect/IP:PORT
    const string PROTO      = "cyberdevs";             // link protocol that opens this launcher
    // ======================

    static volatile int gamePid;
    static long startUnix;
    static volatile string serverAddr = null;   // null = main menu
    static volatile bool exiting = false;       // game closed -> clear the status
    static volatile bool cleared = false;
    static volatile string srvName = null;      // server name / map / players from the server (A2S_INFO)
    static volatile string srvMap = null;
    static volatile string srvInfoAddr = null;  // the server address that srvName/srvMap/players belong to
    static volatile int srvPlayers = -1;
    static volatile int srvMax = -1;
    static volatile bool connected = false;     // connected to Discord
    static volatile bool steamBtnRejected = false;   // Discord refused the steam:// button URL -> fall back to JOIN_URL

    [STAThread]
    static void Main(string[] args)
    {
        string dir = AppDomain.CurrentDomain.BaseDirectory;
        string game = Path.Combine(dir, GAME_EXE);
        if (!File.Exists(game))
        {
            MessageBox.Show("Cannot find " + GAME_EXE + " in:\n" + dir, "CYBER CS 1.6",
                MessageBoxButtons.OK, MessageBoxIcon.Error);
            return;
        }

        RegisterProtocol();

        // started from a "Join Game" link: accept only a plain IP:PORT, ignore everything else
        if (args.Length > 0 && args[0].StartsWith(PROTO + ":", StringComparison.OrdinalIgnoreCase))
        {
            Match m = Regex.Match(args[0], "^" + PROTO + "://connect/([0-9]{1,3}(?:\\.[0-9]{1,3}){3}:[0-9]{1,5})/?\\z", RegexOptions.IgnoreCase);
            if (!m.Success) return;
            string target = m.Groups[1].Value;
            if (Process.GetProcessesByName(Path.GetFileNameWithoutExtension(GAME_EXE)).Length > 0)
            {
                try { Clipboard.SetText("connect " + target); } catch (Exception) { }
                MessageBox.Show("The game is already running.\nOpen the console and paste:\nconnect " + target,
                    "CYBER CS 1.6", MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            args = new string[] { "-game", MOD_DIR, "+connect", target };
        }

        StringBuilder a = new StringBuilder();
        foreach (string s in args)
        {
            if (a.Length > 0) a.Append(' ');
            a.Append(s.IndexOf(' ') >= 0 ? "\"" + s + "\"" : s);
        }

        // delete the state from the last run so it is not shown again
        string statePath = Path.Combine(Path.Combine(dir, MOD_DIR), "cyber_state.txt");
        try { if (File.Exists(statePath)) File.Delete(statePath); } catch (Exception) { }

        Process p;
        try
        {
            ProcessStartInfo psi = new ProcessStartInfo(game, a.ToString());
            psi.WorkingDirectory = dir;
            psi.UseShellExecute = false;
            p = Process.Start(psi);
        }
        catch (Exception e)
        {
            MessageBox.Show("Cannot start the game:\n" + e.Message, "CYBER CS 1.6",
                MessageBoxButtons.OK, MessageBoxIcon.Error);
            return;
        }

        gamePid = p.Id;
        startUnix = (long)(DateTime.UtcNow - new DateTime(1970, 1, 1)).TotalSeconds;

        Thread w = new Thread(delegate() { StateWatcher(statePath); });
        w.IsBackground = true;
        w.Start();

        Thread t = new Thread(PresenceLoop);
        t.IsBackground = true;   // dies together with the launcher
        t.Start();

        FriendsClient.Start(dir);   // friends: tray icon + Friends window

        WaitForGame(p);

        // game closed: remove the status right away (wait max 3 seconds)
        exiting = true;
        if (connected)
        {
            for (int i = 0; i < 30 && !cleared; i++) Thread.Sleep(100);
        }

        FriendsClient.Stop();   // remove the tray icon
    }

    // NextClient may restart itself or hand over to another process, so waiting for the first
    // process is not enough: wait until no cybercs16.exe is left (4 seconds without one).
    static void WaitForGame(Process first)
    {
        first.WaitForExit();
        string name = Path.GetFileNameWithoutExtension(GAME_EXE);
        DateTime lastSeen = DateTime.UtcNow;
        while ((DateTime.UtcNow - lastSeen).TotalSeconds < 4)
        {
            Process[] all = Process.GetProcessesByName(name);
            if (all.Length > 0)
            {
                lastSeen = DateTime.UtcNow;
                bool known = false;
                foreach (Process x in all) { if (x.Id == gamePid) known = true; }
                if (!known) gamePid = all[0].Id;   // Discord status follows the live process
            }
            foreach (Process x in all) x.Dispose();
            Thread.Sleep(1000);
        }
    }

    // ---------- cyberdevs:// links (current user only, no admin needed) ----------
    static void RegisterProtocol()
    {
        try
        {
            using (RegistryKey k = Registry.CurrentUser.CreateSubKey(@"Software\Classes\" + PROTO))
            {
                k.SetValue("", "URL:CYBER CS 1.6");
                k.SetValue("URL Protocol", "");
                using (RegistryKey c = k.CreateSubKey(@"shell\open\command"))
                    c.SetValue("", "\"" + Application.ExecutablePath + "\" \"%1\"");
            }
        }
        catch (Exception) { }
    }

    // ---------- reads the state written by client.dll ----------
    static void StateWatcher(string path)
    {
        DateTime lastQuery = DateTime.MinValue;
        string lastAddr = null;
        while (true)
        {
            Thread.Sleep(1000);
            try
            {
                if (!File.Exists(path)) continue;
                Dictionary<string, string> d = new Dictionary<string, string>();
                // FileShare.Delete lets client.dll replace the file while we read it
                string stateTxt = FriendsClient.ReadSharedText(path);
                foreach (string line in stateTxt.Split('\n'))
                {
                    int eq = line.IndexOf('=');
                    if (eq > 0) d[line.Substring(0, eq)] = line.Substring(eq + 1).Trim();
                }
                if (!d.ContainsKey("max")) continue;   // incomplete file

                string addr = (d["connected"] == "1" && d["ip"].Length > 0) ? d["ip"] : null;
                if (addr != lastAddr)
                {
                    lastAddr = addr; lastQuery = DateTime.MinValue;
                    srvInfoAddr = null; srvName = null;
                }
                if (addr != null)
                {
                    srvMap = d["map"];
                    int n;
                    srvPlayers = int.TryParse(d["players"], out n) ? n : -1;
                    srvMax = int.TryParse(d["max"], out n) ? n : -1;
                    srvInfoAddr = addr;
                }
                serverAddr = addr;

                // live in-game nickname written by client.dll (changes the moment Options -> Apply is pressed)
                string liveName;
                if (d.TryGetValue("name", out liveName)) FriendsClient.SetLiveName(liveName);

                // only the server NAME is not in the file: ask the server for it
                if (addr != null && !IsLocal(addr) && (DateTime.UtcNow - lastQuery).TotalSeconds >= 30)
                {
                    lastQuery = DateTime.UtcNow;
                    QueryInfo(addr);
                }
            }
            catch (Exception) { }
        }
    }

    // ---------- server name / map / players (Steam A2S_INFO) ----------
    static string ReadStr(byte[] r, ref int pos)
    {
        int st = pos;
        while (pos < r.Length && r[pos] != 0) pos++;
        string res = Encoding.UTF8.GetString(r, st, pos - st);
        pos++;
        return res;
    }

    // New Game = local server (loopback), not a real online server
    static bool IsLocal(string addr)
    {
        if (addr == null) return false;
        string a = addr.Trim().ToLowerInvariant();
        return a.StartsWith("loopback") || a.StartsWith("localhost") || a.StartsWith("127.")
            || a.StartsWith("0.0.0.0") || a.StartsWith("[::1]") || a.StartsWith("::1");
    }

    static void QueryInfo(string addr)
    {
        try
        {
            int c = addr.LastIndexOf(':');
            IPAddress ip = IPAddress.Parse(addr.Substring(0, c));
            int port = int.Parse(addr.Substring(c + 1));
            byte[] q = Encoding.ASCII.GetBytes("Source Engine Query");
            byte[] req = new byte[4 + 1 + q.Length + 1];
            req[0] = 0xFF; req[1] = 0xFF; req[2] = 0xFF; req[3] = 0xFF; req[4] = 0x54;
            q.CopyTo(req, 5);
            using (UdpClient u = new UdpClient())
            {
                u.Client.ReceiveTimeout = 1500;
                u.Connect(new IPEndPoint(ip, port));
                u.Send(req, req.Length);
                IPEndPoint any = new IPEndPoint(IPAddress.Any, 0);
                byte[] r = u.Receive(ref any);
                if (r.Length >= 9 && r[4] == 0x41)   // challenge: repeat the request with it
                {
                    byte[] req2 = new byte[req.Length + 4];
                    req.CopyTo(req2, 0);
                    req2[req.Length] = r[5]; req2[req.Length + 1] = r[6]; req2[req.Length + 2] = r[7]; req2[req.Length + 3] = r[8];
                    u.Send(req2, req2.Length);
                    r = u.Receive(ref any);
                }
                if (r.Length < 8) return;
                int pos;
                string name;
                if (r[4] == 0x49)        // Source-style reply
                {
                    pos = 6;
                    name = ReadStr(r, ref pos);
                    ReadStr(r, ref pos);   // map
                    ReadStr(r, ref pos);   // folder
                    ReadStr(r, ref pos);   // game
                }
                else if (r[4] == 0x6D)   // old GoldSrc reply
                {
                    pos = 5;
                    ReadStr(r, ref pos);   // address
                    name = ReadStr(r, ref pos);
                    ReadStr(r, ref pos);   // map
                    ReadStr(r, ref pos);   // folder
                    ReadStr(r, ref pos);   // game
                }
                else return;
                if (serverAddr != addr) return;   // we already moved to another server: drop this answer
                srvName = name.Trim();
            }
        }
        catch (Exception) { }
    }

    // ---------- Discord ----------
    static void PresenceLoop()
    {
        while (true)
        {
            try { RunSession(); } catch (Exception) { }
            connected = false;
            if (cleared) return;
            Thread.Sleep(10000);  // Discord not running yet / connection lost: try again
        }
    }

    static void RunSession()
    {
        NamedPipeClientStream pipe = null;
        for (int i = 0; i < 10 && pipe == null; i++)
        {
            NamedPipeClientStream c = new NamedPipeClientStream(".", "discord-ipc-" + i, PipeDirection.InOut);
            try { c.Connect(500); pipe = c; }
            catch (Exception) { c.Dispose(); }
        }
        if (pipe == null) return;

        using (pipe)
        {
            Send(pipe, 0, "{\"v\":1,\"client_id\":\"" + CLIENT_ID + "\"}");
            ReadFrame(pipe);   // READY
            connected = true;

            string last = null;
            string lastKey = null;
            DateTime lastSend = DateTime.MinValue;
            while (true)
            {
                if (exiting)
                {
                    Send(pipe, 1, ClearActivity());
                    try { ReadFrame(pipe); } catch (Exception) { }
                    cleared = true;
                    return;
                }

                string cur = serverAddr;
                string key = cur + "|" + srvInfoAddr + "|" + srvName + "|" + srvMap + "|" + srvPlayers + "/" + srvMax + "|" + steamBtnRejected;
                double since = (DateTime.UtcNow - lastSend).TotalSeconds;
                // send when the server changes (fast), when name/map/players change (max every 15s), and every 30s as keep-alive
                if ((cur != last && since >= 3) || (key != lastKey && since >= 15) || since >= 30)
                {
                    Send(pipe, 1, BuildActivity(cur));
                    ReadFrame(pipe);
                    last = cur;
                    lastKey = key;
                    lastSend = DateTime.UtcNow;
                }
                Thread.Sleep(1000);
            }
        }
    }

    static string ClearActivity()
    {
        return "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + gamePid + "},\"nonce\":\"" + Guid.NewGuid().ToString() + "\"}";
    }

    static string Cut(string t)
    {
        if (t == null) return null;
        return t.Length > 120 ? t.Substring(0, 120) : t;
    }

    static string BuildActivity(string server)
    {
        string details, state = null;
        if (server == null)
        {
            details = MENU_TEXT;
        }
        else
        {
            bool local = IsLocal(server);
            bool ok = (srvInfoAddr == server);   // use name/map/players only if they belong to THIS server
            string nm = ok ? srvName : null;
            if (local) details = BOTS_TEXT;      // New Game: always "Playing with Bots"
            else details = (nm != null && nm.Length > 0) ? Cut(nm) : "Waiting...";   // never show the IP while loading
            string map = ok ? srvMap : null;
            // order: Players | Map
            if (ok && srvPlayers > 0 && srvMax > 0) state = "Players: " + srvPlayers + "/" + srvMax;
            else state = "Players: Waiting...";
            state += " | Map: " + (map != null && map.Length > 0 ? map : "Waiting...");
        }

        string buttons = "{\"label\":\"" + Esc(BTN_WEB) + "\",\"url\":\"" + Esc(WEB_URL) + "\"}";
        if (server != null && !IsLocal(server))   // no Join button for a local New Game
            buttons += ",{\"label\":\"" + Esc(BTN_JOIN) + "\",\"url\":\"" + Esc((steamBtnRejected ? JOIN_URL : STEAM_JOIN) + server) + "\"}";

        return "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + gamePid + ",\"activity\":{" +
            "\"details\":\"" + Esc(details) + "\"," +
            (state != null ? "\"state\":\"" + Esc(Cut(state)) + "\"," : "") +
            "\"timestamps\":{\"start\":" + startUnix + "}," +
            "\"assets\":{\"large_image\":\"" + Esc(LARGE_IMG) + "\",\"large_text\":\"" + Esc(LARGE_TEXT) + "\"}," +
            "\"buttons\":[" + buttons + "]" +
            "}},\"nonce\":\"" + Guid.NewGuid().ToString() + "\"}";
    }

    static string Esc(string s)
    {
        return s.Replace("\\", "\\\\").Replace("\"", "\\\"").Replace("\r", " ").Replace("\n", " ").Replace("\t", " ");
    }

    static void Send(Stream s, int op, string json)
    {
        byte[] body = Encoding.UTF8.GetBytes(json);
        byte[] frame = new byte[8 + body.Length];
        BitConverter.GetBytes(op).CopyTo(frame, 0);
        BitConverter.GetBytes(body.Length).CopyTo(frame, 4);
        body.CopyTo(frame, 8);
        s.Write(frame, 0, frame.Length);
        s.Flush();
    }

    static void ReadFrame(Stream s)
    {
        byte[] head = ReadExact(s, 8);
        int len = BitConverter.ToInt32(head, 4);
        if (len > 0 && len < 1000000)
        {
            byte[] body = ReadExact(s, len);
            try
            {
                // if Discord refuses something (for example a button), write why into cyber_rpc_error.log
                string txt = Encoding.UTF8.GetString(body);
                // last reply from Discord (shows whether it accepted the buttons)
                File.WriteAllText(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "cyber_rpc_last.log"), txt);
                if (txt.IndexOf("\"ERROR\"") >= 0 && txt.IndexOf("button", StringComparison.OrdinalIgnoreCase) >= 0)
                    steamBtnRejected = true;   // Discord does not accept steam:// in buttons: next update uses the join.php link
                if (txt.IndexOf("\"ERROR\"") >= 0 || txt.IndexOf("\"code\"") >= 0)
                    File.AppendAllText(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "cyber_rpc_error.log"),
                        DateTime.Now.ToString() + "  " + txt + "\r\n");
            }
            catch (Exception) { }
        }
    }

    static byte[] ReadExact(Stream s, int n)
    {
        byte[] buf = new byte[n];
        int got = 0;
        while (got < n)
        {
            int r = s.Read(buf, got, n - got);
            if (r <= 0) throw new IOException("pipe closed");
            got += r;
        }
        return buf;
    }

    // =====================================================================================
    // FRIENDS / PARTY (added). Tray icon + "Friends" window. Talks to friends.js on the bot host.
    // It only READS serverAddr / srvMap / srvPlayers / srvMax / srvInfoAddr from this class,
    // nothing of the Discord status code is changed.
    // =====================================================================================
    static class FriendsClient
    {
        const string API      = "http://195.123.189.238:25756";   // friends API (friends.js, on the bot host)
        const string CFG_FILE = "cyber_friends.cfg";               // saved next to the launcher: your ID + secret key
        const int    TICK_SEC = 15;                                // how often we report our status / refresh

        public class Friend { public string Id, Nick, Ip, Map; public bool Online, Same; public int Players, Max, Minutes; }
        public class Note   { public string Type, Nick, Ip, Server; public long Ts; }
        public class Req    { public string Id, Nick; public bool Incoming; }

        // server name per friend address (A2S_INFO), cached; resolved in the background, then the data file is rewritten
        static readonly Dictionary<string, string> srvNames = new Dictionary<string, string>();
        static string ServerNameFor(string ip)
        {
            if (string.IsNullOrEmpty(ip)) return "";
            lock (srvNames)
            {
                string n;
                if (srvNames.TryGetValue(ip, out n)) return n;
                srvNames[ip] = "";   // query in progress
            }
            ThreadPool.QueueUserWorkItem(delegate
            {
                string name = QueryServerName(ip);
                lock (srvNames)
                {
                    if (name.Length == 0) { srvNames.Remove(ip); return; }   // try again on a later write
                    srvNames[ip] = name;
                }
                WriteData();
            });
            return "";
        }

        static string QueryServerName(string addr)
        {
            try
            {
                int c = addr.LastIndexOf(':');
                IPAddress ip = IPAddress.Parse(addr.Substring(0, c));
                int port = int.Parse(addr.Substring(c + 1));
                byte[] q = Encoding.ASCII.GetBytes("Source Engine Query");
                byte[] req = new byte[4 + 1 + q.Length + 1];
                req[0] = 0xFF; req[1] = 0xFF; req[2] = 0xFF; req[3] = 0xFF; req[4] = 0x54;
                q.CopyTo(req, 5);
                using (UdpClient u = new UdpClient())
                {
                    u.Client.ReceiveTimeout = 1500;
                    u.Connect(new IPEndPoint(ip, port));
                    u.Send(req, req.Length);
                    IPEndPoint any = new IPEndPoint(IPAddress.Any, 0);
                    byte[] r = u.Receive(ref any);
                    if (r.Length >= 9 && r[4] == 0x41)
                    {
                        byte[] req2 = new byte[req.Length + 4];
                        req.CopyTo(req2, 0);
                        req2[req.Length] = r[5]; req2[req.Length + 1] = r[6]; req2[req.Length + 2] = r[7]; req2[req.Length + 3] = r[8];
                        u.Send(req2, req2.Length);
                        r = u.Receive(ref any);
                    }
                    if (r.Length < 8) return "";
                    int pos;
                    if (r[4] == 0x49) pos = 6;
                    else if (r[4] == 0x6D) { pos = 5; ReadStr(r, ref pos); }
                    else return "";
                    return ReadStr(r, ref pos).Trim();
                }
            }
            catch (Exception) { return ""; }
        }

        static readonly JavaScriptSerializer Js = new JavaScriptSerializer();
        static string baseDir, cfgPath;
        static volatile string myId, myKey, myNick = "";
        static long lastNoteTs;
        static volatile bool stop, poke, wantNotes;
        static volatile int pendingCount;
        static volatile List<Friend> friends = new List<Friend>();
        static volatile List<Note> notes = new List<Note>();
        static volatile List<Req> pending = new List<Req>();
        static Thread uiThread, workThread;
        static Control sync;
        static NotifyIcon tray;
        static FriendsForm form;

        public static string MyId { get { return myId; } }
        public static string MyNick { get { return myNick; } }
        public static int PendingCount { get { return pendingCount; } }
        public static List<Friend> Friends { get { return friends; } }
        public static List<Note> Notes { get { return notes; } }
        public static List<Req> Pending { get { return pending; } }

        // ---------- start / stop ----------
        public static void Start(string dir)
        {
            try { ServicePointManager.Expect100Continue = false; } catch (Exception) { }
            baseDir = dir;
            cfgPath = Path.Combine(dir, CFG_FILE);
            LoadCfg();

            uiThread = new Thread(UiMain);
            uiThread.SetApartmentState(ApartmentState.STA);
            uiThread.IsBackground = true;
            uiThread.Start();

            workThread = new Thread(Work);
            workThread.IsBackground = true;
            workThread.Start();

            Thread sig = new Thread(SignalWatch);
            sig.IsBackground = true;
            sig.Start();

            GroupClient.Start();   // group chat poller
        }

        // The game's "FRIENDS" menu button runs the console command cyber_friends (client.dll),
        // which creates cstrike\cyber_friends_open.txt. When it appears, open the Friends window.
        static void SignalWatch()
        {
            string dirMod = Path.Combine(baseDir, MOD_DIR);
            // .txt = old client.dll command, .cfg = menu button "engine writecfg cyber_friends_open"
            string[] files = new string[] {
                Path.Combine(dirMod, "cyber_friends_open.txt"),
                Path.Combine(dirMod, "cyber_friends_open.cfg") };
            string cmdFile = Path.Combine(dirMod, "cyber_friends_cmd.txt");   // written by the in-game Friends window
            foreach (string f in files) { try { if (File.Exists(f)) File.Delete(f); } catch (Exception) { } }   // leftover from an old run
            try { if (File.Exists(cmdFile)) File.Delete(cmdFile); } catch (Exception) { }
            while (!stop)
            {
                Thread.Sleep(300);
                try { if (File.Exists(cmdFile)) HandleCmdFile(cmdFile); } catch (Exception) { }
                foreach (string file in files)
                {
                    try
                    {
                        if (!File.Exists(file)) continue;
                        File.Delete(file);
                        ShowWindow();
                    }
                    catch (Exception) { }
                }
            }
        }

        // ---------- in-game Friends window (GameUI.dll) <-> launcher, through two text files ----------
        static volatile string lastStatus = "";

        static string Clean(string t)
        {
            if (t == null) return "";
            return t.Replace('\t', ' ').Replace('\r', ' ').Replace('\n', ' ');
        }

        // cstrike\cyber_friends_data.txt: the in-game window reads it (last line is "end")
        static readonly object writeLock = new object();
        static void WriteData() { lock (writeLock) { WriteDataLocked(); } }
        public static void WriteGroupData() { WriteData(); }

        static void WriteDataLocked()
        {
            if (baseDir == null) return;
            try
            {
                StringBuilder sb = new StringBuilder();
                sb.Append("me\t").Append(Clean(myId)).Append('\t').Append(Clean(myNick)).Append('\n');
                sb.Append("status\t").Append(Clean(lastStatus)).Append('\n');
                // server I am on right now (empty in the menu): the in-game "Invite to Server" button needs it
                string myAddr = serverAddr;
                bool onServer = myAddr != null && !IsLocal(myAddr);
                sb.Append("srv\t").Append(onServer ? Clean(myAddr) : "").Append('\t').Append(onServer ? Clean(ServerNameFor(myAddr)) : "").Append('\n');
                foreach (Friend f in friends)
                    sb.Append("f\t").Append(Clean(f.Id)).Append('\t').Append(Clean(f.Nick)).Append('\t').Append(f.Online ? "1" : "0")
                      .Append('\t').Append(Clean(f.Ip)).Append('\t').Append(Clean(f.Map))
                      .Append('\t').Append(f.Players).Append('\t').Append(f.Max).Append('\t').Append(f.Minutes)
                      .Append('\t').Append(Clean(ServerNameFor(f.Ip))).Append('\n');
                foreach (Req q in pending)
                    sb.Append(q.Incoming ? "in\t" : "out\t").Append(Clean(q.Id)).Append('\t').Append(Clean(q.Nick)).Append('\n');
                // group chat (the in-game Group Chat tab reads these lines)
                string grp = GroupClient.Gid;
                sb.Append("gid\t").Append(Clean(grp == null ? "" : grp)).Append('\n');
                if (grp != null)
                {
                    sb.Append("gme\t").Append(GroupClient.IsOwner ? "1" : "0").Append('\n');
                    sb.Append("gseq\t").Append(GroupClient.Seq).Append('\n');   // newest message number: the game counts unread ones with it
                    foreach (GroupClient.Member gm in GroupClient.Members())
                        sb.Append("gm\t").Append(Clean(gm.Id)).Append('\t').Append(Clean(gm.Nick)).Append('\t')
                          .Append(gm.Online ? "1" : "0").Append('\t').Append(gm.Owner ? "1" : "0").Append('\n');
                    List<GroupClient.Msg> gl = GroupClient.Messages();
                    for (int gi = Math.Max(0, gl.Count - 100); gi < gl.Count; gi++)
                    {
                        GroupClient.Msg gx = gl[gi];
                        sb.Append("gmsg\t").Append(Clean(gx.Kind)).Append('\t').Append(Clean(gx.Prefix)).Append('\t')
                          .Append(Clean(gx.Nick)).Append('\t').Append(Clean(gx.Text)).Append('\n');
                    }
                }
                sb.Append("end\n");

                string dir = Path.Combine(baseDir, MOD_DIR);
                string tmp = Path.Combine(dir, "cyber_friends_data.tmp");
                string dst = Path.Combine(dir, "cyber_friends_data.txt");
                File.WriteAllText(tmp, sb.ToString(), new UTF8Encoding(false));
                File.Copy(tmp, dst, true);
            }
            catch (Exception) { }
        }

        static void SetStatusAndWrite(string msg)
        {
            lastStatus = msg;
            WriteData();
        }

        // cstrike\cyber_friends_cmd.txt, one command per line:  verb<TAB>argument
        static void HandleCmdFile(string cmdFile)
        {
            string tmp = cmdFile + ".work";
            string[] lines;
            try
            {
                if (File.Exists(tmp)) File.Delete(tmp);
                File.Move(cmdFile, tmp);
                lines = File.ReadAllLines(tmp, Encoding.UTF8);
                File.Delete(tmp);
            }
            catch (Exception) { return; }

            foreach (string line in lines)
            {
                string[] p = line.Split('\t');
                string verb = p[0].Trim();
                string arg = p.Length > 1 ? p[1].Trim() : "";

                if (verb == "refresh") { wantNotes = true; poke = true; WriteData(); }
                else if (verb == "invite")
                {
                    if (Regex.IsMatch(arg, "^[0-9]{10}$")) InviteFriend(arg, delegate(string msg) { SetStatusAndWrite(msg); });
                }
                else if (verb == "g_create") GroupClient.Create(delegate(string msg) { SetStatusAndWrite(msg); });
                else if (verb == "g_leave") GroupClient.Leave(delegate(string msg) { SetStatusAndWrite(msg); });
                else if (verb == "g_add")
                {
                    if (arg.Length > 0) GroupClient.Add(arg, delegate(string msg) { SetStatusAndWrite(msg); });
                }
                else if (verb == "g_kick")
                {
                    if (Regex.IsMatch(arg, "^[0-9]{10}$")) GroupClient.Kick(arg, delegate(string msg) { SetStatusAndWrite(msg); });
                }
                else if (verb == "g_send")
                {
                    if (arg.Length > 150) arg = arg.Substring(0, 150);
                    if (arg.Length > 0) GroupClient.Send(arg, delegate(string msg) { if (msg.Length > 0) SetStatusAndWrite(msg); });
                }
                else if (verb == "add")
                {
                    if (arg.Length > 0) AddFriend(arg, delegate(string msg) { SetStatusAndWrite(msg); });
                }
                else if (verb == "accept" || verb == "decline" || verb == "cancel" || verb == "remove")
                {
                    if (Regex.IsMatch(arg, "^[0-9]{10}$")) Act(verb, arg, delegate(string msg) { SetStatusAndWrite(msg); });
                }
            }
        }

        public static void Stop()
        {
            stop = true;
            try
            {
                if (sync != null && sync.IsHandleCreated)
                    sync.BeginInvoke(new MethodInvoker(delegate { Application.ExitThread(); }));
            }
            catch (Exception) { }
            try { if (uiThread != null) uiThread.Join(2000); } catch (Exception) { }
        }

        public static void Ui(MethodInvoker a)
        {
            try { if (sync != null && sync.IsHandleCreated && !stop) sync.BeginInvoke(a); }
            catch (Exception) { }
        }

        // ---------- tray icon + message loop (own STA thread) ----------
        static void UiMain()
        {
            try
            {
                Application.EnableVisualStyles();
                sync = new Control();
                IntPtr h = sync.Handle;   // create the handle on this thread

                tray = new NotifyIcon();
                try { tray.Icon = System.Drawing.Icon.ExtractAssociatedIcon(Application.ExecutablePath); }
                catch (Exception) { tray.Icon = System.Drawing.SystemIcons.Application; }
                tray.Text = "CYBER Friends";
                ContextMenu menu = new ContextMenu();
                menu.MenuItems.Add("Friends", delegate { ShowWindow(); });
                tray.ContextMenu = menu;
                tray.MouseClick += delegate(object s, MouseEventArgs e) { if (e.Button == MouseButtons.Left) ShowWindow(); };
                tray.BalloonTipClicked += delegate { ShowWindow(); };
                tray.Visible = true;

                Application.Run();   // runs until Stop() calls ExitThread

                tray.Visible = false;
                tray.Dispose();
            }
            catch (Exception) { }
        }

        public static void ShowWindow()
        {
            Ui(delegate
            {
                if (form == null || form.IsDisposed) form = new FriendsForm();
                form.Show();
                if (form.WindowState == FormWindowState.Minimized) form.WindowState = FormWindowState.Normal;
                form.TopMost = true;    // jump above the game window ...
                form.Activate();
                form.TopMost = false;   // ... but do not stay on top forever
                form.ApplyData();
                wantNotes = true;
                poke = true;
            });
        }

        static void Balloon(string text)
        {
            Ui(delegate { try { tray.ShowBalloonTip(6000, "CYBER Friends", text, ToolTipIcon.Info); } catch (Exception) { } });
        }

        // ---------- saved identity ----------
        static void LoadCfg()
        {
            try
            {
                if (!File.Exists(cfgPath)) return;
                string id = null, key = null;
                foreach (string l in File.ReadAllLines(cfgPath))
                {
                    int eq = l.IndexOf('=');
                    if (eq <= 0) continue;
                    string k = l.Substring(0, eq).Trim(), v = l.Substring(eq + 1).Trim();
                    if (k == "id" && Regex.IsMatch(v, "^[0-9]{10}$")) id = v;
                    else if (k == "key" && Regex.IsMatch(v, "^[0-9a-f]{32}$")) key = v;
                    else if (k == "notets") long.TryParse(v, out lastNoteTs);
                }
                if (id != null && key != null) { myKey = key; myId = id; }
            }
            catch (Exception) { }
        }

        static void SaveCfg()
        {
            try
            {
                if (myId == null || myKey == null) return;
                File.WriteAllText(cfgPath, "id=" + myId + "\r\nkey=" + myKey + "\r\nnotets=" + lastNoteTs + "\r\n");
            }
            catch (Exception) { }
        }

        static void ClearCreds()
        {
            myId = null; myKey = null;
            try { if (File.Exists(cfgPath)) File.Delete(cfgPath); } catch (Exception) { }
        }

        // The game writes names as UTF-8; old files may be ANSI. Strict UTF-8 first, ANSI as the fallback.
        public static string DecodeText(byte[] raw)
        {
            try { return new UTF8Encoding(false, true).GetString(raw); }
            catch (Exception) { return Encoding.Default.GetString(raw); }
        }
        public static string ReadSharedText(string path)
        {
            using (FileStream fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            using (MemoryStream ms = new MemoryStream())
            {
                fs.CopyTo(ms);
                byte[] b = ms.ToArray();
                int off = (b.Length >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) ? 3 : 0;   // skip BOM
                byte[] raw = new byte[b.Length - off];
                Array.Copy(b, off, raw, 0, raw.Length);
                return DecodeText(raw);
            }
        }

        // nickname straight from the running game (cyber_state.txt "name=" line); beats config.cfg, which is only saved on exit
        static volatile string liveName = null;
        static volatile bool nickDirty = false;
        public static void SetLiveName(string n)
        {
            if (n == null) return;
            n = n.Trim();
            if (n.Length == 0 || n == liveName) return;
            liveName = n;
            myNick = n;          // the Friends window shows the new name at once
            nickDirty = true;
            poke = true;         // wake the loop now: send the heartbeat with the new nick immediately
        }

        // the name you play with (live from the game, else cstrike\config.cfg:  name "xxx")
        public static string GameName()
        {
            string ln = liveName;
            if (!string.IsNullOrEmpty(ln)) return ln;
            try
            {
                string cfg = Path.Combine(Path.Combine(baseDir, MOD_DIR), "config.cfg");
                if (!File.Exists(cfg)) return null;
                string txt = ReadSharedText(cfg);
                Match m = Regex.Match(txt, "^\\s*name\\s+\"([^\"]*)\"", RegexOptions.Multiline | RegexOptions.IgnoreCase);
                if (!m.Success) return null;
                string n = m.Groups[1].Value.Trim();
                return n.Length > 0 ? n : null;
            }
            catch (Exception) { return null; }
        }

        public static bool Stopped { get { return stop; } }

        // setinfo "_pw" "xxx" from config.cfg (sent with group messages; the SERVER decides about the [Cyber-Devs] prefix)
        public static string GamePw()
        {
            try
            {
                string cfg = Path.Combine(Path.Combine(baseDir, MOD_DIR), "config.cfg");
                if (!File.Exists(cfg)) return "";
                string txt = ReadSharedText(cfg);
                Match m = Regex.Match(txt, "^\\s*setinfo\\s+\"?_?pw\"?\\s+\"?([^\"\\s]*)\"?", RegexOptions.Multiline | RegexOptions.IgnoreCase);
                return m.Success ? m.Groups[1].Value.Trim() : "";
            }
            catch (Exception) { return ""; }
        }

        // the Group Chat tab is redrawn on the UI thread
        public static void RefreshGroupUi()
        {
            Ui(delegate { if (form != null && !form.IsDisposed) form.ApplyGroup(); });
        }

        // ---------- http + json helpers ----------
        public static Dictionary<string, object> Au()
        {
            Dictionary<string, object> d = new Dictionary<string, object>();
            d["id"] = myId;
            d["key"] = myKey;
            return d;
        }

        static Dictionary<string, object> Fail(string err)
        {
            Dictionary<string, object> d = new Dictionary<string, object>();
            d["ok"] = false; d["error"] = err;
            return d;
        }

        static Dictionary<string, object> ReadReply(HttpWebResponse resp)
        {
            using (StreamReader sr = new StreamReader(resp.GetResponseStream(), Encoding.UTF8))
            {
                Dictionary<string, object> d = Js.DeserializeObject(sr.ReadToEnd()) as Dictionary<string, object>;
                return d != null ? d : Fail("bad_reply");
            }
        }

        public static Dictionary<string, object> Call(string path, Dictionary<string, object> body)
        {
            try
            {
                byte[] data = Encoding.UTF8.GetBytes(Js.Serialize(body));
                HttpWebRequest r = (HttpWebRequest)WebRequest.Create(API + path);
                r.Method = "POST";
                r.ContentType = "application/json";
                r.Timeout = 6000;
                r.ReadWriteTimeout = 6000;
                r.Proxy = null;
                r.ContentLength = data.Length;
                using (Stream s = r.GetRequestStream()) s.Write(data, 0, data.Length);
                using (HttpWebResponse resp = (HttpWebResponse)r.GetResponse()) return ReadReply(resp);
            }
            catch (WebException ex)
            {
                HttpWebResponse er = ex.Response as HttpWebResponse;   // 4xx replies still carry {"ok":false,"error":...}
                if (er != null) { try { using (er) return ReadReply(er); } catch (Exception) { } }
                return Fail("offline");
            }
            catch (Exception) { return Fail("offline"); }
        }

        public static string S(Dictionary<string, object> d, string k)
        {
            object o;
            return (d != null && d.TryGetValue(k, out o) && o != null) ? Convert.ToString(o) : "";
        }
        public static int I(Dictionary<string, object> d, string k)
        {
            object o;
            try { if (d != null && d.TryGetValue(k, out o) && o != null) return Convert.ToInt32(o); } catch (Exception) { }
            return 0;
        }
        public static long L(Dictionary<string, object> d, string k)
        {
            object o;
            try { if (d != null && d.TryGetValue(k, out o) && o != null) return Convert.ToInt64(o); } catch (Exception) { }
            return 0;
        }
        public static bool B(Dictionary<string, object> d, string k)
        {
            object o;
            return d != null && d.TryGetValue(k, out o) && o is bool && (bool)o;
        }
        public static Dictionary<string, object> Sub(Dictionary<string, object> d, string k)
        {
            object o;
            return (d != null && d.TryGetValue(k, out o)) ? o as Dictionary<string, object> : null;
        }
        public static List<Dictionary<string, object>> Arr(Dictionary<string, object> d, string k)
        {
            List<Dictionary<string, object>> res = new List<Dictionary<string, object>>();
            object o;
            if (d != null && d.TryGetValue(k, out o) && o != null && !(o is string))
            {
                System.Collections.IEnumerable e = o as System.Collections.IEnumerable;
                if (e != null)
                    foreach (object x in e)
                    {
                        Dictionary<string, object> m = x as Dictionary<string, object>;
                        if (m != null) res.Add(m);
                    }
            }
            return res;
        }

        public static string ErrText(Dictionary<string, object> r)
        {
            switch (S(r, "error"))
            {
                case "offline":          return "Cannot reach the friends server. Check your internet.";
                case "not_found":        return "Player not found.";
                case "self":             return "That is you.";
                case "already_friends":  return "You are already friends.";
                case "already_sent":     return "You already sent a request to this player.";
                case "friends_full":     return "The friends list is full.";
                case "too_many_pending": return "Too many pending requests.";
                case "target_inbox_full":return "This player has too many pending requests.";
                case "bad_target":       return "Type a nickname or a 10-digit ID.";
                case "rate_limit":       return "Too many requests, try again in a minute.";
                case "not_friends":      return "This player is not on your friends list.";
                case "friend_offline":   return "This friend is offline.";
                case "not_on_server":    return "You are not on a server.";
                case "ambiguous":
                    {
                        List<string> m = new List<string>();
                        foreach (Dictionary<string, object> x in Arr(r, "matches"))
                            if (m.Count < 5) m.Add(S(x, "nick") + " (" + S(x, "id") + ")");
                        return "Several players have this nickname. Add by ID: " + string.Join(", ", m.ToArray());
                    }
                default:                 return "Error: " + S(r, "error");
            }
        }

        // ---------- background loop: report status, refresh friends ----------
        static void Work()
        {
            while (!stop)
            {
                try { Tick(); } catch (Exception) { }
                WriteData();
                for (int i = 0; i < TICK_SEC && !stop && !poke; i++) Thread.Sleep(1000);
                poke = false;
            }
        }

        static void Register()
        {
            string nick = GameName();
            if (nick == null) nick = "Player";
            Dictionary<string, object> body = new Dictionary<string, object>();
            body["nick"] = nick;
            Dictionary<string, object> r = Call("/friends/register", body);
            if (!B(r, "ok")) return;
            myKey = S(r, "key");
            myId = S(r, "id");
            myNick = nick;
            SaveCfg();
            Balloon("Your Friend ID: " + myId + "\nClick here to open Friends.");
        }

        static void Tick()
        {
            if (myId == null) { Register(); if (myId == null) return; }

            string addr = serverAddr;
            bool real = addr != null && !IsLocal(addr);
            Dictionary<string, object> hb = Au();
            string nick = GameName();
            if (nick != null) { hb["nick"] = nick; myNick = nick; }
            hb["ip"] = real ? addr : "";
            if (real && srvInfoAddr == addr)
            {
                hb["map"] = srvMap != null ? srvMap : "";
                hb["players"] = Math.Max(0, srvPlayers);
                hb["max"] = Math.Max(0, srvMax);
            }
            Dictionary<string, object> r = Call("/friends/heartbeat", hb);
            if (S(r, "error") == "auth") { ClearCreds(); return; }   // server lost our account: register again
            if (!B(r, "ok")) return;

            if (nickDirty) { nickDirty = false; GroupClient.Poke(); }   // nick reached the server: refresh the group chat now
            pendingCount = I(r, "pending");
            if (I(r, "unread") > 0 || wantNotes) { wantNotes = false; FetchNotes(); }

            Dictionary<string, object> l = Call("/friends/list", Au());
            if (B(l, "ok"))
            {
                List<Friend> list = new List<Friend>();
                foreach (Dictionary<string, object> m in Arr(l, "friends"))
                {
                    Friend f = new Friend();
                    f.Id = S(m, "id"); f.Nick = S(m, "nick"); f.Online = B(m, "online"); f.Same = B(m, "sameServer");
                    f.Ip = S(m, "ip"); f.Map = S(m, "map");
                    f.Players = I(m, "players"); f.Max = I(m, "max"); f.Minutes = I(m, "minutes");
                    list.Add(f);
                }
                friends = list;
            }
            LoadPending();
            Ui(delegate { if (form != null && !form.IsDisposed) form.ApplyData(); });
        }

        static void FetchNotes()
        {
            Dictionary<string, object> r = Call("/friends/notifications", Au());
            if (!B(r, "ok")) return;
            List<Note> list = new List<Note>();
            foreach (Dictionary<string, object> m in Arr(r, "notifications"))
            {
                Note n = new Note();
                n.Type = S(m, "type"); n.Nick = S(m, "nick"); n.Ts = L(m, "ts");
                n.Ip = S(m, "ip"); n.Server = S(m, "server");
                list.Add(n);
            }
            notes = list;
            List<Note> fresh = list.FindAll(delegate(Note n) { return n.Ts > lastNoteTs; });
            if (fresh.Count == 0) return;
            foreach (Note n in fresh) if (n.Ts > lastNoteTs) lastNoteTs = n.Ts;
            SaveCfg();

            // server invites: popup over the game (same as group chat) + a line in the in-game status bar
            List<Note> others = new List<Note>();
            foreach (Note n in fresh)
            {
                if (n.Type != "invite") { others.Add(n); continue; }
                string inviteText = NoteText(n);
                SetStatusAndWrite(inviteText + " Select him in Friends List and press Join Server.");
                Ui(delegate { ToastForm.ShowToast("[Invite] " + inviteText + "\nOpen Friends List and press Join Server."); });
            }
            if (others.Count > 0)
                Balloon(others.Count == 1 ? NoteText(others[0]) : others.Count + " new friend notifications");
        }

        static void LoadPending()
        {
            Dictionary<string, object> r = Call("/friends/pending", Au());
            if (!B(r, "ok")) return;
            List<Req> list = new List<Req>();
            foreach (Dictionary<string, object> m in Arr(r, "incoming"))
            { Req q = new Req(); q.Id = S(m, "id"); q.Nick = S(m, "nick"); q.Incoming = true; list.Add(q); }
            foreach (Dictionary<string, object> m in Arr(r, "outgoing"))
            { Req q = new Req(); q.Id = S(m, "id"); q.Nick = S(m, "nick"); q.Incoming = false; list.Add(q); }
            pending = list;
            pendingCount = list.FindAll(delegate(Req q) { return q.Incoming; }).Count;
        }

        public static string NoteText(Note n)
        {
            if (n.Type == "request") return n.Nick + " sent you a friend request.";
            if (n.Type == "accepted") return n.Nick + " accepted your friend request.";
            if (n.Type == "invite") return n.Nick + " invites you to: " + (n.Server != null && n.Server.Length > 0 ? n.Server : n.Ip);
            return n.Nick + ": " + n.Type;
        }

        // ---------- actions used by the window (run in the background, answer on the UI thread) ----------
        public static void Async(Func<string> work, Action<string> done)
        {
            ThreadPool.QueueUserWorkItem(delegate
            {
                string msg;
                try { msg = work(); } catch (Exception e) { msg = "Error: " + e.Message; }
                Ui(delegate { done(msg); });
            });
        }

        public static void AddFriend(string target, Action<string> done)
        {
            Async(delegate
            {
                Dictionary<string, object> d = Au();
                d["target"] = target;
                Dictionary<string, object> r = Call("/friends/add", d);
                if (!B(r, "ok")) return ErrText(r);
                poke = true;
                if (B(r, "accepted")) return "You are now friends with " + S(Sub(r, "friend"), "nick") + ".";
                return "Friend request sent to " + S(Sub(r, "sentTo"), "nick") + ".";
            }, done);
        }

        // action: accept | decline | cancel | remove
        public static void Act(string action, string otherId, Action<string> done)
        {
            Async(delegate
            {
                Dictionary<string, object> d = Au();
                string path;
                if (action == "accept") { path = "/friends/accept"; d["from"] = otherId; }
                else if (action == "decline") { path = "/friends/decline"; d["from"] = otherId; }
                else if (action == "cancel") { path = "/friends/decline"; d["to"] = otherId; }
                else { path = "/friends/remove"; d["friend"] = otherId; }
                Dictionary<string, object> r = Call(path, d);
                if (!B(r, "ok")) return ErrText(r);
                poke = true;
                return action == "accept" ? "Friend added." : action == "remove" ? "Friend removed." : "Done.";
            }, done);
        }

        // "Invite to Server": tells a friend which server I am on (shown to him as a popup)
        public static void InviteFriend(string friendId, Action<string> done)
        {
            Async(delegate
            {
                string addr = serverAddr;
                if (addr == null || IsLocal(addr)) return "You are not on a server.";
                string nick = "your friend";
                foreach (Friend f in friends) if (f.Id == friendId) nick = f.Nick;
                Dictionary<string, object> d = Au();
                d["to"] = friendId;
                d["ip"] = addr;
                d["name"] = QueryServerName(addr);   // may be empty: the friend then sees the address
                Dictionary<string, object> r = Call("/friends/invite", d);
                if (!B(r, "ok")) return ErrText(r);
                return "Invitation sent to " + nick + ".";
            }, done);
        }

        // true while the in-game Group Chat tab is on screen (the game rewrites cyber_friends_ui.txt every second)
        public static bool GroupTabOpen()
        {
            try
            {
                string f = Path.Combine(Path.Combine(baseDir, MOD_DIR), "cyber_friends_ui.txt");
                FileInfo fi = new FileInfo(f);
                if (!fi.Exists) return false;
                if ((DateTime.UtcNow - fi.LastWriteTimeUtc).TotalSeconds > 3.5) return false;   // game closed / menu closed: stale file
                return ReadSharedText(f).IndexOf("group_tab=1") >= 0;
            }
            catch (Exception) { return false; }
        }

        // the group poller saw unread notifications on the server: fetch them now, not at the next 15 s tick
        public static void WakeNotes() { wantNotes = true; poke = true; }

        // The game is already running: copy "connect IP:PORT" so you can paste it in the console.
        public static string Join(string ip)
        {
            if (ip == null || !Regex.IsMatch(ip, "^[0-9]{1,3}(\\.[0-9]{1,3}){3}:[0-9]{1,5}$")) return "Bad server address.";
            try { Clipboard.SetText("connect " + ip); }
            catch (Exception) { return "Could not copy. Server: " + ip; }
            return "Copied: connect " + ip + "  -  open the console (~), press Ctrl+V and Enter.";
        }
    }

    // ---------- the Friends window ----------
    class FriendsForm : Form
    {
        TextBox idBox, addBox;
        Button copyBtn, addBtn, joinBtn, removeBtn, acceptBtn, declineBtn;
        TabControl tabs;
        TabPage tpFriends, tpPending, tpNotes, tpGroup;
        // Group Chat tab
        RichTextBox grpLog;
        TextBox grpInput, pickBox;
        Button grpSend, grpAddBtn, grpKickBtn, grpMainBtn, pickTyped, pickFromList, pickBack, pickAction;
        ListView grpMembers, pickList;
        Label grpIdLbl, pickTitle, pickInfo, pickSel;
        Panel pickPanel;
        bool pickKick;
        string pickMode = "menu", pickSelId, pickSelNick;
        int groupVer = -1;
        ListView lvFriends, lvPending, lvNotes;
        Label status, nickLbl;
        long viewedTs;

        public FriendsForm()
        {
            Text = "CYBER Friends";
            ClientSize = new Size(560, 520);
            StartPosition = FormStartPosition.CenterScreen;
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            Font = new Font("Segoe UI", 9f);
            try { Icon = System.Drawing.Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch (Exception) { }

            Panel head = new Panel();
            head.SetBounds(0, 0, 560, 72);
            head.BackColor = Color.FromArgb(22, 24, 30);
            Label title = new Label();
            title.Text = "FRIENDS  /  PARTY";
            title.ForeColor = Color.White;
            title.Font = new Font("Segoe UI", 14f, FontStyle.Bold);
            title.SetBounds(12, 6, 360, 28);
            Label idl = new Label();
            idl.Text = "Your ID:";
            idl.ForeColor = Color.Silver;
            idl.SetBounds(12, 42, 52, 20);
            idBox = new TextBox();
            idBox.ReadOnly = true;
            idBox.SetBounds(66, 39, 110, 23);
            copyBtn = new Button();
            copyBtn.Text = "Copy";
            copyBtn.SetBounds(182, 38, 56, 25);
            copyBtn.UseVisualStyleBackColor = true;
            copyBtn.BackColor = SystemColors.Control;
            copyBtn.ForeColor = SystemColors.ControlText;
            copyBtn.Click += delegate
            {
                string id = FriendsClient.MyId;
                if (id != null) { try { Clipboard.SetText(id); SetStatus("Your ID was copied. Send it to your friends."); } catch (Exception) { } }
            };
            nickLbl = new Label();
            nickLbl.ForeColor = Color.Silver;
            nickLbl.TextAlign = ContentAlignment.MiddleRight;
            nickLbl.SetBounds(300, 38, 248, 24);
            head.Controls.AddRange(new Control[] { title, idl, idBox, copyBtn, nickLbl });

            addBox = new TextBox();
            addBox.SetBounds(12, 84, 340, 24);
            addBox.KeyDown += delegate(object s, KeyEventArgs e) { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; DoAdd(); } };
            addBtn = new Button();
            addBtn.Text = "Add Friend";
            addBtn.SetBounds(360, 82, 120, 28);
            addBtn.Click += delegate { DoAdd(); };
            Label hint = new Label();
            hint.Text = "Type a player's nickname or his 10-digit ID.";
            hint.ForeColor = Color.Gray;
            hint.SetBounds(12, 112, 400, 18);

            tabs = new TabControl();
            tabs.SetBounds(12, 134, 536, 330);
            tpFriends = new TabPage("Friends");
            tpPending = new TabPage("Pending");
            tpNotes = new TabPage("Notifications");
            tpGroup = new TabPage("Group Chat");
            tabs.TabPages.AddRange(new TabPage[] { tpFriends, tpGroup, tpPending, tpNotes });
            tabs.SelectedIndexChanged += delegate { if (tabs.SelectedTab == tpNotes) MarkNotesViewed(); ApplyData(); };

            lvFriends = MakeList(new string[] { "Name", "Status", "Server", "Map", "Players", "Min" }, new int[] { 120, 80, 130, 95, 55, 36 });
            lvFriends.DoubleClick += delegate { DoJoin(); };
            joinBtn = MakeButton("Join", 4, 268, 100);
            joinBtn.Click += delegate { DoJoin(); };
            removeBtn = MakeButton("Remove", 110, 268, 100);
            removeBtn.Click += delegate { DoRemove(); };
            tpFriends.Controls.AddRange(new Control[] { lvFriends, joinBtn, removeBtn });

            lvPending = MakeList(new string[] { "Name", "Type", "ID" }, new int[] { 200, 130, 180 });
            acceptBtn = MakeButton("Accept", 4, 268, 100);
            acceptBtn.Click += delegate { DoPending(true); };
            declineBtn = MakeButton("Decline / Cancel", 110, 268, 130);
            declineBtn.Click += delegate { DoPending(false); };
            tpPending.Controls.AddRange(new Control[] { lvPending, acceptBtn, declineBtn });

            lvNotes = MakeList(new string[] { "Time", "Notification" }, new int[] { 100, 400 });
            lvNotes.Height = 292;
            tpNotes.Controls.Add(lvNotes);

            status = new Label();
            status.SetBounds(12, 472, 536, 40);
            status.ForeColor = Color.FromArgb(40, 90, 160);

            Controls.AddRange(new Control[] { head, addBox, addBtn, hint, tabs, status });
            BuildGroupTab();
            ApplyData();
            ApplyGroup();
        }

        ListView MakeList(string[] cols, int[] widths)
        {
            ListView lv = new ListView();
            lv.View = View.Details;
            lv.FullRowSelect = true;
            lv.GridLines = true;
            lv.HideSelection = false;
            lv.MultiSelect = false;
            lv.SetBounds(4, 4, 520, 258);
            for (int i = 0; i < cols.Length; i++) lv.Columns.Add(cols[i], widths[i]);
            return lv;
        }

        Button MakeButton(string text, int x, int y, int w)
        {
            Button b = new Button();
            b.Text = text;
            b.SetBounds(x, y, w, 28);
            return b;
        }

        void SetStatus(string t) { status.Text = t; }

        static string AgoTime(long ms)
        {
            return new DateTime(1970, 1, 1, 0, 0, 0, DateTimeKind.Utc).AddMilliseconds(ms).ToLocalTime().ToString("dd.MM HH:mm");
        }

        void MarkNotesViewed()
        {
            foreach (FriendsClient.Note n in FriendsClient.Notes) if (n.Ts > viewedTs) viewedTs = n.Ts;
        }

        // refresh all lists from the cache the background loop keeps up to date
        public void ApplyData()
        {
            if (IsDisposed) return;
            idBox.Text = FriendsClient.MyId != null ? FriendsClient.MyId : "registering...";
            nickLbl.Text = FriendsClient.MyNick.Length > 0 ? "Playing as: " + FriendsClient.MyNick : "";

            string selF = SelectedTag(lvFriends);
            lvFriends.BeginUpdate();
            lvFriends.Items.Clear();
            foreach (FriendsClient.Friend f in FriendsClient.Friends)
            {
                string st = !f.Online ? "Offline" : f.Same ? "With you" : f.Ip.Length > 0 ? "Online" : "In menu";
                ListViewItem it = new ListViewItem(new string[] {
                    f.Nick, st, f.Ip, f.Map,
                    f.Ip.Length > 0 ? f.Players + "/" + f.Max : "", f.Ip.Length > 0 ? f.Minutes.ToString() : "" });
                it.Tag = f;
                it.ForeColor = !f.Online ? Color.Gray : f.Same ? Color.FromArgb(0, 140, 0) : Color.Black;
                it.Selected = (f.Id == selF);
                lvFriends.Items.Add(it);
            }
            lvFriends.EndUpdate();

            string selP = SelectedTag(lvPending);
            lvPending.BeginUpdate();
            lvPending.Items.Clear();
            foreach (FriendsClient.Req q in FriendsClient.Pending)
            {
                ListViewItem it = new ListViewItem(new string[] { q.Nick, q.Incoming ? "Wants to be your friend" : "Request sent", q.Id });
                it.Tag = q;
                it.Selected = (q.Id == selP);
                lvPending.Items.Add(it);
            }
            lvPending.EndUpdate();

            lvNotes.BeginUpdate();
            lvNotes.Items.Clear();
            int fresh = 0;
            foreach (FriendsClient.Note n in FriendsClient.Notes)
            {
                if (n.Ts > viewedTs) fresh++;
                lvNotes.Items.Add(new ListViewItem(new string[] { AgoTime(n.Ts), FriendsClient.NoteText(n) }));
            }
            lvNotes.EndUpdate();
            if (tabs.SelectedTab == tpNotes) { MarkNotesViewed(); fresh = 0; }

            int inc = FriendsClient.PendingCount;
            tpPending.Text = inc > 0 ? "Pending (" + inc + ")" : "Pending";
            tpNotes.Text = fresh > 0 ? "Notifications (" + fresh + ")" : "Notifications";
        }

        static string SelectedTag(ListView lv)
        {
            if (lv.SelectedItems.Count == 0) return null;
            object t = lv.SelectedItems[0].Tag;
            FriendsClient.Friend f = t as FriendsClient.Friend;
            if (f != null) return f.Id;
            FriendsClient.Req q = t as FriendsClient.Req;
            return q != null ? q.Id : null;
        }

        void DoAdd()
        {
            string t = addBox.Text.Trim();
            if (t.Length == 0) { SetStatus("Type a nickname or a 10-digit ID first."); return; }
            SetStatus("Sending...");
            addBtn.Enabled = false;
            FriendsClient.AddFriend(t, delegate(string msg)
            {
                if (IsDisposed) return;
                addBtn.Enabled = true;
                SetStatus(msg);
                if (msg.StartsWith("Friend request sent") || msg.StartsWith("You are now")) addBox.Text = "";
            });
        }

        void DoJoin()
        {
            if (lvFriends.SelectedItems.Count == 0) { SetStatus("Select a friend first."); return; }
            FriendsClient.Friend f = lvFriends.SelectedItems[0].Tag as FriendsClient.Friend;
            if (f == null || !f.Online || f.Ip.Length == 0) { SetStatus("This friend is not on a server right now."); return; }
            SetStatus(FriendsClient.Join(f.Ip));
        }

        void DoRemove()
        {
            if (lvFriends.SelectedItems.Count == 0) { SetStatus("Select a friend first."); return; }
            FriendsClient.Friend f = lvFriends.SelectedItems[0].Tag as FriendsClient.Friend;
            if (f == null) return;
            if (MessageBox.Show("Remove " + f.Nick + " from your friends?", "CYBER Friends",
                MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return;
            FriendsClient.Act("remove", f.Id, delegate(string msg) { if (!IsDisposed) SetStatus(msg); });
        }

        void DoPending(bool accept)
        {
            if (lvPending.SelectedItems.Count == 0) { SetStatus("Select a request first."); return; }
            FriendsClient.Req q = lvPending.SelectedItems[0].Tag as FriendsClient.Req;
            if (q == null) return;
            string action = q.Incoming ? (accept ? "accept" : "decline") : "cancel";
            if (accept && !q.Incoming) { SetStatus("This request is waiting for " + q.Nick + " to accept."); return; }
            FriendsClient.Act(action, q.Id, delegate(string msg) { if (!IsDisposed) SetStatus(msg); });
        }

        // =============================== Group Chat tab ===============================
        void BuildGroupTab()
        {
            grpLog = new RichTextBox();
            grpLog.SetBounds(4, 4, 340, 240);
            grpLog.ReadOnly = true;
            grpLog.BackColor = Color.White;
            grpLog.BorderStyle = BorderStyle.FixedSingle;
            grpLog.DetectUrls = false;
            grpLog.TabStop = false;

            grpInput = new TextBox();
            grpInput.SetBounds(4, 250, 270, 24);
            grpInput.MaxLength = 150;   // max 150 letters
            grpInput.KeyDown += delegate(object s, KeyEventArgs e) { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; DoGroupSend(); } };
            grpSend = MakeButton("Send", 278, 248, 66);
            grpSend.Click += delegate { DoGroupSend(); };

            grpMembers = new ListView();
            grpMembers.View = View.Details;
            grpMembers.FullRowSelect = true;
            grpMembers.HeaderStyle = ColumnHeaderStyle.Nonclickable;
            grpMembers.Columns.Add("Members", 150);
            grpMembers.SetBounds(348, 4, 176, 130);

            grpAddBtn = MakeButton("Add Friend to Group Chat", 348, 138, 176);
            grpAddBtn.Click += delegate { OpenPicker(false); };
            grpKickBtn = MakeButton("Kick Players", 348, 170, 176);   // owner only
            grpKickBtn.Click += delegate { OpenPicker(true); };
            grpMainBtn = MakeButton("Create Group", 348, 202, 176);
            grpMainBtn.Click += delegate { DoGroupMain(); };
            grpIdLbl = new Label();
            grpIdLbl.SetBounds(348, 236, 176, 36);
            grpIdLbl.ForeColor = Color.Gray;
            grpIdLbl.Font = new Font("Segoe UI", 7.5f);

            // the banner that opens over the chat (Add Friend / Kick)
            pickPanel = new Panel();
            pickPanel.SetBounds(28, 14, 480, 256);
            pickPanel.BorderStyle = BorderStyle.FixedSingle;
            pickPanel.BackColor = Color.FromArgb(245, 246, 250);
            pickPanel.Visible = false;
            pickTitle = new Label();
            pickTitle.SetBounds(10, 8, 456, 24);
            pickTitle.Font = new Font("Segoe UI", 11f, FontStyle.Bold);
            pickInfo = new Label();
            pickInfo.SetBounds(10, 34, 456, 18);
            pickInfo.ForeColor = Color.Gray;

            pickTyped = MakeButton("Add Friend to Group Chat", 60, 74, 360);
            pickTyped.Height = 40;
            pickTyped.Click += delegate { SetPickMode("typed"); };
            pickFromList = MakeButton("Add from Friends List", 60, 124, 360);
            pickFromList.Height = 40;
            pickFromList.Click += delegate { FillPickList(); SetPickMode("list"); };

            pickBox = new TextBox();
            pickBox.SetBounds(10, 72, 340, 24);
            pickBox.KeyDown += delegate(object s, KeyEventArgs e) { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; DoPickAction(); } };

            pickList = new ListView();
            pickList.View = View.Details;
            pickList.FullRowSelect = true;
            pickList.GridLines = true;
            pickList.HideSelection = false;
            pickList.MultiSelect = false;
            pickList.Columns.Add("Name", 300);
            pickList.Columns.Add("Status", 120);
            pickList.SetBounds(10, 56, 456, 130);
            pickList.DoubleClick += delegate { PickSelect(); };   // double click = pick this player

            pickSel = new Label();
            pickSel.SetBounds(10, 192, 350, 20);
            pickSel.Font = new Font("Segoe UI", 9f, FontStyle.Bold);

            pickAction = MakeButton("Add", 366, 188, 100);
            pickAction.Click += delegate { DoPickAction(); };
            pickBack = MakeButton("Close", 10, 220, 100);
            pickBack.Click += delegate
            {
                if (pickMode == "menu" || pickKick) pickPanel.Visible = false; else SetPickMode("menu");
            };

            pickPanel.Controls.AddRange(new Control[] { pickTitle, pickInfo, pickTyped, pickFromList, pickBox, pickList, pickSel, pickAction, pickBack });
            tpGroup.Controls.AddRange(new Control[] { grpLog, grpInput, grpSend, grpMembers, grpAddBtn, grpKickBtn, grpMainBtn, grpIdLbl, pickPanel });
            pickPanel.BringToFront();
        }

        void SetPickMode(string mode)
        {
            pickMode = mode;
            bool menu = mode == "menu", typed = mode == "typed", list = mode == "list";
            pickTyped.Visible = menu;
            pickFromList.Visible = menu;
            pickBox.Visible = typed;
            pickList.Visible = list;
            pickSel.Visible = list;
            pickAction.Visible = typed || list;
            pickAction.Text = pickKick ? "Kick" : "Add";
            pickAction.Top = typed ? 70 : 188;
            pickAction.Left = typed ? 358 : 366;
            pickBack.Text = (menu || pickKick) ? "Close" : "Back";
            pickInfo.ForeColor = Color.Gray;
            if (menu) pickInfo.Text = "Only players from your friends list can be added.";
            else if (typed) { pickInfo.Text = "Type the nickname or the 10-digit ID of a friend."; pickBox.Focus(); }
            else pickInfo.Text = pickKick ? "Double-click a player, then press Kick." : "Double-click a friend, then press Add.";
        }

        void OpenPicker(bool kick)
        {
            pickKick = kick;
            pickTitle.Text = kick ? "Kick Players" : "Add Friend to Group Chat";
            pickBox.Text = "";
            pickPanel.Visible = true;
            pickPanel.BringToFront();
            if (kick) { FillPickList(); SetPickMode("list"); }
            else SetPickMode("menu");
        }

        void FillPickList()
        {
            pickList.BeginUpdate();
            pickList.Items.Clear();
            string me = FriendsClient.MyId;
            List<GroupClient.Member> mem = GroupClient.Members();
            if (pickKick)
            {
                foreach (GroupClient.Member m in mem)
                {
                    if (m.Owner || m.Id == me) continue;
                    ListViewItem it = new ListViewItem(new string[] { m.Nick, m.Online ? "Online" : "Offline" });
                    it.Tag = m.Id + "\t" + m.Nick;
                    pickList.Items.Add(it);
                }
            }
            else
            {
                foreach (FriendsClient.Friend f in FriendsClient.Friends)
                {
                    if (mem.Exists(delegate(GroupClient.Member m) { return m.Id == f.Id; })) continue;   // already in the group
                    ListViewItem it = new ListViewItem(new string[] { f.Nick, f.Online ? "Online" : "Offline" });
                    it.Tag = f.Id + "\t" + f.Nick;
                    it.ForeColor = f.Online ? Color.Black : Color.Gray;
                    pickList.Items.Add(it);
                }
            }
            pickList.EndUpdate();
            pickSelId = null; pickSelNick = null;
            pickSel.Text = "Selected: -";
            pickAction.Enabled = false;
        }

        void PickSelect()
        {
            if (pickList.SelectedItems.Count == 0) return;
            string[] p = ((string)pickList.SelectedItems[0].Tag).Split('\t');
            pickSelId = p[0];
            pickSelNick = p.Length > 1 ? p[1] : p[0];
            pickSel.Text = "Selected: " + pickSelNick;   // the player's name shows up, then press Add / Kick
            pickAction.Enabled = true;
        }

        void DoPickAction()
        {
            if (pickMode == "typed")
            {
                string t = pickBox.Text.Trim();
                if (t.Length == 0) { pickInfo.ForeColor = Color.Firebrick; pickInfo.Text = "Type a nickname or a 10-digit ID first."; return; }
                DoGroupAdd(t);
            }
            else if (pickSelId != null)
            {
                if (pickKick) DoGroupKick(pickSelId, pickSelNick);
                else DoGroupAdd(pickSelId);
            }
        }

        void DoGroupAdd(string target)
        {
            pickAction.Enabled = false;
            GroupClient.Add(target, delegate(string msg)
            {
                if (IsDisposed) return;
                pickAction.Enabled = true;
                SetStatus(msg);
                if (msg.StartsWith("Added")) { pickPanel.Visible = false; }
                else { pickInfo.ForeColor = Color.Firebrick; pickInfo.Text = msg; }
            });
        }

        void DoGroupKick(string id, string nick)
        {
            pickAction.Enabled = false;
            GroupClient.Kick(id, delegate(string msg)
            {
                if (IsDisposed) return;
                SetStatus(msg);
                if (msg.StartsWith("Kicked")) pickPanel.Visible = false;
                else { pickAction.Enabled = true; pickInfo.ForeColor = Color.Firebrick; pickInfo.Text = msg; }
            });
        }

        void DoGroupSend()
        {
            string t = grpInput.Text.Trim();
            if (t.Length == 0 || GroupClient.Gid == null) return;
            grpInput.Text = "";
            GroupClient.Send(t, delegate(string msg) { if (!IsDisposed) SetStatus(msg); });
        }

        void DoGroupMain()
        {
            if (GroupClient.Gid == null)
            {
                GroupClient.Create(delegate(string msg) { if (!IsDisposed) SetStatus(msg); });
                return;
            }
            string q = GroupClient.IsOwner ? "You are the owner: the group will be closed for everybody. Leave?" : "Leave this group?";
            if (MessageBox.Show(q, "CYBER Group Chat", MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return;
            GroupClient.Leave(delegate(string msg) { if (!IsDisposed) SetStatus(msg); });
        }

        void LogAdd(string text, Color c)
        {
            grpLog.SelectionStart = grpLog.TextLength;
            grpLog.SelectionLength = 0;
            grpLog.SelectionColor = c;
            grpLog.AppendText(text);
            grpLog.SelectionColor = grpLog.ForeColor;
        }

        // redraw the Group Chat tab from GroupClient's cache (called on the UI thread)
        public void ApplyGroup()
        {
            if (IsDisposed || grpLog == null) return;
            bool inGroup = GroupClient.Gid != null;
            bool owner = GroupClient.IsOwner;

            grpInput.Enabled = inGroup;
            grpSend.Enabled = inGroup;
            grpAddBtn.Visible = inGroup;
            grpKickBtn.Visible = inGroup && owner;      // only the owner has Kick Players
            grpMainBtn.Text = inGroup ? "Leave Group" : "Create Group";
            grpIdLbl.Text = inGroup ? "Group ID:\r\n" + GroupClient.Gid : "";
            if (!inGroup && pickPanel.Visible) pickPanel.Visible = false;
            if (!owner && pickKick && pickPanel.Visible) pickPanel.Visible = false;

            grpMembers.BeginUpdate();
            grpMembers.Items.Clear();
            foreach (GroupClient.Member m in GroupClient.Members())
            {
                ListViewItem it = new ListViewItem((m.Owner ? "[Owner] " : "") + m.Nick);
                it.ForeColor = m.Online ? Color.Black : Color.Gray;
                grpMembers.Items.Add(it);
            }
            grpMembers.EndUpdate();

            int ver = GroupClient.Version;
            if (ver == groupVer) return;
            groupVer = ver;
            grpLog.Clear();
            if (!inGroup)
            {
                LogAdd("You are not in a group chat.\nPress Create Group, or ask a friend to add you.\n", Color.Gray);
                return;
            }
            foreach (GroupClient.Msg m in GroupClient.Messages())
            {
                if (m.Kind == "system") { LogAdd("System: " + m.Text + "\n", Color.FromArgb(205, 120, 0)); continue; }
                if (m.Prefix.Contains("[Owner]")) LogAdd("[Owner] ", Color.FromArgb(210, 150, 0));
                if (m.Prefix.Contains("[Cyber-Devs]")) LogAdd("[Cyber-Devs] ", Color.FromArgb(200, 30, 30));
                LogAdd(m.Nick + ": ", Color.FromArgb(30, 80, 160));
                LogAdd(m.Text + "\n", Color.Black);
            }
            grpLog.SelectionStart = grpLog.TextLength;
            grpLog.ScrollToCaret();
        }
    }

    // =====================================================================================
    // GROUP CHAT (added). Client side of friends_groups.js. Polls the server, keeps the chat
    // history, and pops every new message up at the bottom right of the screen.
    // =====================================================================================
    static class GroupClient
    {
        public class Member { public string Id, Nick; public bool Online, Owner; }
        public class Msg
        {
            public long Seq, Ts;
            public string Kind, From, Nick, Prefix, Text;
            // "[Owner] name: msg"  /  "name: msg"  /  "System: text"
            public string Line { get { return Kind == "system" ? "System: " + Text : Prefix + Nick + ": " + Text; } }
        }

        const int POLL_MS = 2000;
        const int KEEP_MSGS = 300;

        static readonly object lk = new object();
        static List<Msg> msgs = new List<Msg>();
        static List<Member> members = new List<Member>();
        static string gid = null, ownerId = null, memberSig = "";
        static long since;
        static volatile bool poke, justCreated;
        static volatile int version;
        static Thread th;

        public static int Version { get { return version; } }
        public static string Gid { get { lock (lk) { return gid; } } }
        public static long Seq { get { lock (lk) { return since; } } }
        public static bool IsOwner { get { lock (lk) { return gid != null && ownerId != null && ownerId == FriendsClient.MyId; } } }
        public static void Poke() { poke = true; }
        public static List<Member> Members()
        {
            lock (lk)
            {
                List<Member> l = new List<Member>(members);
                string me = FriendsClient.MyId, mn = FriendsClient.MyNick;
                if (me != null && mn != null && mn.Length > 0)
                    foreach (Member m in l) if (m.Id == me) m.Nick = mn;   // own name is always the current one
                return l;
            }
        }
        public static List<Msg> Messages() { lock (lk) { return new List<Msg>(msgs); } }

        public static void Start()
        {
            th = new Thread(Loop);
            th.IsBackground = true;
            th.Start();
        }

        static void Loop()
        {
            while (!FriendsClient.Stopped)
            {
                try { Poll(); } catch (Exception) { }
                for (int i = 0; i < POLL_MS / 100 && !FriendsClient.Stopped && !poke; i++) Thread.Sleep(100);
                poke = false;
            }
        }

        static void Poll()
        {
            if (FriendsClient.MyId == null) return;
            Dictionary<string, object> d = FriendsClient.Au();
            d["since"] = since;
            Dictionary<string, object> r = FriendsClient.Call("/group/poll", d);
            if (!FriendsClient.B(r, "ok")) return;
            if (FriendsClient.I(r, "unread") > 0) FriendsClient.WakeNotes();   // friend request / invite waiting

            bool seeingChat = FriendsClient.GroupTabOpen();   // Group Chat tab is open in the game: no popups for the messages
            Dictionary<string, object> g = FriendsClient.Sub(r, "group");
            Dictionary<string, object> kd = FriendsClient.Sub(r, "kicked");
            List<string> toasts = new List<string>();
            bool changed = false;

            lock (lk)
            {
                string newGid = g != null ? FriendsClient.S(g, "gid") : null;
                if (newGid != null && newGid.Length == 0) newGid = null;

                if (newGid == null)
                {
                    if (gid != null) changed = true;
                    gid = null; ownerId = null; msgs = new List<Msg>(); members = new List<Member>(); memberSig = ""; since = 0;
                }
                else if (gid != null && gid != newGid)
                {
                    // switched groups between two polls: start again from the first message
                    gid = newGid; msgs = new List<Msg>(); since = 0; poke = true; changed = true;
                }
                else
                {
                    bool joined = (gid == null);
                    bool reset = FriendsClient.B(r, "reset");
                    if (joined || reset) msgs = new List<Msg>();   // what comes now is the history: no popups for it
                    gid = newGid;
                    ownerId = FriendsClient.S(g, "owner");

                    List<Member> ml = new List<Member>();
                    StringBuilder sig = new StringBuilder();
                    foreach (Dictionary<string, object> m in FriendsClient.Arr(g, "members"))
                    {
                        Member mb = new Member();
                        mb.Id = FriendsClient.S(m, "id"); mb.Nick = FriendsClient.S(m, "nick");
                        mb.Online = FriendsClient.B(m, "online"); mb.Owner = FriendsClient.B(m, "owner");
                        ml.Add(mb);
                        sig.Append(mb.Id).Append(mb.Nick).Append(mb.Online ? '1' : '0').Append(mb.Owner ? '1' : '0').Append(';');
                    }
                    members = ml;
                    if (sig.ToString() != memberSig) { memberSig = sig.ToString(); changed = true; }

                    int added = 0;
                    foreach (Dictionary<string, object> m in FriendsClient.Arr(r, "messages"))
                    {
                        Msg x = new Msg();
                        x.Seq = FriendsClient.L(m, "seq"); x.Ts = FriendsClient.L(m, "ts");
                        x.Kind = FriendsClient.S(m, "kind"); x.From = FriendsClient.S(m, "from");
                        x.Nick = FriendsClient.S(m, "nick"); x.Prefix = FriendsClient.S(m, "prefix"); x.Text = FriendsClient.S(m, "text");
                        msgs.Add(x);
                        added++;
                        if (!joined && !reset && !seeingChat && x.From != FriendsClient.MyId) toasts.Add("[Group Chat] " + x.Line);
                    }
                    if (msgs.Count > KEEP_MSGS) msgs.RemoveRange(0, msgs.Count - KEEP_MSGS);
                    since = FriendsClient.L(r, "seq");
                    if (added > 0 || joined || reset) changed = true;

                    // somebody added you: show the "Player X was added by: Y" notice once
                    if (joined && !justCreated && !seeingChat && msgs.Count > 0 && msgs[msgs.Count - 1].Kind == "system")
                        toasts.Add("[Group Chat] " + msgs[msgs.Count - 1].Line);
                    justCreated = false;
                }
            }

            if (kd != null)
            {
                string by = FriendsClient.S(kd, "by");
                toasts.Add(FriendsClient.S(kd, "why") == "disbanded"
                    ? "[Group Chat] System: The group was closed by: " + by
                    : "[Group Chat] System: You were kicked by: " + by);
                changed = true;
            }

            if (changed) { version++; FriendsClient.RefreshGroupUi(); FriendsClient.WriteGroupData(); }
            if (toasts.Count > 0)
                FriendsClient.Ui(delegate { foreach (string t in toasts) ToastForm.ShowToast(t); });
        }

        static string Err(Dictionary<string, object> r)
        {
            switch (FriendsClient.S(r, "error"))
            {
                case "offline":          return "Cannot reach the server. Check your internet.";
                case "already_in_group": return "You are already in a group.";
                case "no_group":         return "You are not in a group.";
                case "not_owner":        return "Only the owner can do that.";
                case "not_a_friend":     return "Only players from your friends list can be added.";
                case "ambiguous":        return "Several friends have this nickname. Use the 10-digit ID.";
                case "already_member":   return "This player is already in the group.";
                case "target_in_group":  return "This player is already in another group.";
                case "group_full":       return "The group is full.";
                case "bad_target":       return "Type a nickname or a 10-digit ID.";
                case "not_member":       return "This player is not in the group.";
                case "self":             return "You cannot do that to yourself.";
                case "rate_limit":       return "Slow down a little.";
                case "empty":            return "";
                default:                 return "Error: " + FriendsClient.S(r, "error");
            }
        }

        public static void Create(Action<string> done)
        {
            justCreated = true;
            FriendsClient.Async(delegate
            {
                Dictionary<string, object> r = FriendsClient.Call("/group/create", FriendsClient.Au());
                if (!FriendsClient.B(r, "ok")) { justCreated = false; return Err(r); }
                poke = true;
                return "Group created.";
            }, done);
        }

        // target: nickname or 10-digit ID of one of your friends
        public static void Add(string target, Action<string> done)
        {
            FriendsClient.Async(delegate
            {
                Dictionary<string, object> d = FriendsClient.Au();
                d["target"] = target;
                Dictionary<string, object> r = FriendsClient.Call("/group/add", d);
                if (!FriendsClient.B(r, "ok")) return Err(r);
                poke = true;
                return "Added " + FriendsClient.S(FriendsClient.Sub(r, "added"), "nick") + " to the group.";
            }, done);
        }

        public static void Send(string text, Action<string> done)
        {
            FriendsClient.Async(delegate
            {
                Dictionary<string, object> d = FriendsClient.Au();
                d["text"] = text;
                d["pw"] = FriendsClient.GamePw();
                Dictionary<string, object> r = FriendsClient.Call("/group/send", d);
                if (!FriendsClient.B(r, "ok")) return Err(r);
                poke = true;
                return "";
            }, done);
        }

        public static void Kick(string playerId, Action<string> done)
        {
            FriendsClient.Async(delegate
            {
                Dictionary<string, object> d = FriendsClient.Au();
                d["target"] = playerId;
                Dictionary<string, object> r = FriendsClient.Call("/group/kick", d);
                if (!FriendsClient.B(r, "ok")) return Err(r);
                poke = true;
                return "Kicked.";
            }, done);
        }

        public static void Leave(Action<string> done)
        {
            FriendsClient.Async(delegate
            {
                Dictionary<string, object> r = FriendsClient.Call("/group/leave", FriendsClient.Au());
                if (!FriendsClient.B(r, "ok")) return Err(r);
                poke = true;
                return "You left the group.";
            }, done);
        }
    }

    // Popup "[Group Chat] name: msg" at the bottom right of the screen: slides up from the bottom,
    // then fades out over 3.5 seconds. It never takes focus and lets every click through, so it
    // shows on top of the game whether you are on a server or in the menu (windowed / borderless).
    class ToastForm : Form
    {
        const int FADE_MS = 3500;
        const int WIDTH = 380;
        const int PAD = 12;
        const TextFormatFlags FLAGS = TextFormatFlags.WordBreak | TextFormatFlags.NoPadding | TextFormatFlags.Left | TextFormatFlags.Top | TextFormatFlags.NoPrefix;

        static readonly List<ToastForm> live = new List<ToastForm>();   // oldest first; UI thread only

        readonly string text;
        readonly Font font = new Font("Segoe UI", 10f);
        readonly int areaRight, areaBottom;
        readonly string areaKey;
        readonly System.Windows.Forms.Timer timer = new System.Windows.Forms.Timer();
        int targetTop;
        bool arrived, fading;
        int fadeStart;

        protected override bool ShowWithoutActivation { get { return true; } }

        protected override CreateParams CreateParams
        {
            get
            {
                CreateParams cp = base.CreateParams;
                cp.ExStyle |= 0x08000000 | 0x00000080 | 0x00000020 | 0x00000008;   // NOACTIVATE | TOOLWINDOW | TRANSPARENT (click-through) | TOPMOST
                return cp;
            }
        }

        static Rectangle GameScreenArea()
        {
            try
            {
                Process p = Process.GetProcessById(gamePid);
                IntPtr h = p.MainWindowHandle;
                if (h != IntPtr.Zero) return Screen.FromHandle(h).WorkingArea;
            }
            catch (Exception) { }
            return Screen.PrimaryScreen.WorkingArea;
        }

        ToastForm(string t)
        {
            text = t;
            Rectangle area = GameScreenArea();   // local copy: a struct field of a Form triggers CS1690
            areaRight = area.Right;
            areaBottom = area.Bottom;
            areaKey = area.ToString();
            FormBorderStyle = FormBorderStyle.None;
            ShowInTaskbar = false;
            StartPosition = FormStartPosition.Manual;
            TopMost = true;
            BackColor = Color.FromArgb(28, 30, 38);
            DoubleBuffered = true;

            Size sz = TextRenderer.MeasureText(text, font, new Size(WIDTH - 2 * PAD, 0), FLAGS);
            Size = new Size(WIDTH, sz.Height + 2 * PAD - 2);
            System.Drawing.Drawing2D.GraphicsPath gp = new System.Drawing.Drawing2D.GraphicsPath();
            int rr = 16;
            gp.AddArc(0, 0, rr, rr, 180, 90);
            gp.AddArc(Width - rr, 0, rr, rr, 270, 90);
            gp.AddArc(Width - rr, Height - rr, rr, rr, 0, 90);
            gp.AddArc(0, Height - rr, rr, rr, 90, 90);
            gp.CloseAllFigures();
            Region = new Region(gp);

            timer.Interval = 15;
            timer.Tick += OnTick;
        }

        public static void ShowToast(string text)
        {
            try
            {
                ToastForm t = new ToastForm(text);
                live.Add(t);
                t.Location = new Point(t.areaRight - t.Width - 20, t.areaBottom);   // starts below the screen edge
                t.Show();
                Relayout();
                t.timer.Start();
            }
            catch (Exception) { }
        }

        // newest message sits at the very bottom, older ones are pushed up
        static void Relayout()
        {
            Dictionary<string, int> bottoms = new Dictionary<string, int>();
            for (int i = live.Count - 1; i >= 0; i--)
            {
                ToastForm t = live[i];
                string key = t.areaKey;
                int b;
                if (!bottoms.TryGetValue(key, out b)) b = t.areaBottom - 16;
                b -= t.Height;
                t.targetTop = b;
                bottoms[key] = b - 8;
            }
        }

        void OnTick(object sender, EventArgs e)
        {
            int diff = targetTop - Top;
            if (diff != 0)
            {
                int step = (int)Math.Round(diff * 0.22);
                if (step == 0) step = diff > 0 ? 1 : -1;
                Top = Top + step;
            }
            if (!arrived && Math.Abs(targetTop - Top) <= 1) arrived = true;
            if (arrived && !fading) { fading = true; fadeStart = Environment.TickCount; }   // slid in: now the 3.5 s fade-out
            if (fading)
            {
                double k = (Environment.TickCount - fadeStart) / (double)FADE_MS;
                if (k >= 1.0) { Close(); return; }
                Opacity = 1.0 - k;
            }
        }

        protected override void OnFormClosed(FormClosedEventArgs e)
        {
            timer.Stop();
            timer.Dispose();
            live.Remove(this);
            font.Dispose();
            Relayout();
            base.OnFormClosed(e);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            base.OnPaint(e);
            Rectangle r = new Rectangle(PAD, PAD - 1, WIDTH - 2 * PAD, Height - 2 * PAD + 2);
            TextRenderer.DrawText(e.Graphics, text, font, r, Color.White, FLAGS);
            string TAG = text.StartsWith("[Group Chat]") ? "[Group Chat]" : text.StartsWith("[Invite]") ? "[Invite]" : null;
            if (TAG != null)
            {
                // the "[Group Chat]" / "[Invite]" label in green, painted over the white one
                Size tw = TextRenderer.MeasureText(e.Graphics, TAG, font, new Size(int.MaxValue, int.MaxValue), TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix);
                using (SolidBrush bg = new SolidBrush(BackColor))
                    e.Graphics.FillRectangle(bg, r.X, r.Y, tw.Width + 1, font.Height);
                TextRenderer.DrawText(e.Graphics, TAG, font, new Point(r.X, r.Y), Color.FromArgb(70, 210, 110), TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix);
            }
        }
    }

}