// Starts Portal 2 with the plugin loaded and the practice session set up - or, when the game is already
// running, leaves the same commands in a cfg for the player to exec.
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Windows.Forms;
using Microsoft.Win32;

namespace P2Practice {
	// Finds the Portal 2 install through Steam's library folders.
	static class GameLocator {
		public static bool IsGameDir(string dir) {
			try { return !string.IsNullOrEmpty(dir) && File.Exists(Path.Combine(dir, "portal2.exe")); }
			catch (ArgumentException) { return false; }
		}

		static string SteamValue(string name) {
			try {
				var v = Registry.GetValue(@"HKEY_CURRENT_USER\Software\Valve\Steam", name, null) as string;
				return string.IsNullOrEmpty(v) ? null : v.Replace('/', '\\');
			} catch (Exception ex) {
				if (ex is System.Security.SecurityException || ex is IOException || ex is UnauthorizedAccessException) return null;
				throw;
			}
		}

		public static string Find() {
			var libraries = new List<string>();
			string steam = SteamValue("SteamPath");
			if (steam != null) {
				libraries.Add(steam);
				try {
					var vdf = File.ReadAllText(Path.Combine(steam, "steamapps", "libraryfolders.vdf"));
					foreach (Match m in Regex.Matches(vdf, "\"path\"\\s+\"([^\"]+)\""))
						libraries.Add(m.Groups[1].Value.Replace(@"\\", @"\"));
				} catch (IOException) { } catch (UnauthorizedAccessException) { }
			}
			libraries.Add(@"C:\Program Files (x86)\Steam"); // Steam's usual place, should the registry say nothing
			foreach (var lib in libraries) {
				try {
					var dir = Path.Combine(lib, "steamapps", "common", "Portal 2");
					if (IsGameDir(dir)) return ActualCase(dir);
				} catch (ArgumentException) { }
			}
			return null;
		}

		// steam.exe, or null when Steam isn't installed where the registry says
		public static string SteamExe() {
			string exe = SteamValue("SteamExe");
			if (exe == null) {
				string dir = SteamValue("SteamPath");
				if (dir != null) exe = Path.Combine(dir, "steam.exe");
			}
			try { return exe != null && File.Exists(exe) ? ActualCase(exe) : null; }
			catch (ArgumentException) { return null; }
		}

		// The launch options the player gave a game in Steam (Properties > Launch Options), as Steam would add them
		// to the game's command line: what follows %command% where they wrap the game in another program, else all
		// of them. "" when there are none. For the starts that don't go through Steam, which would otherwise lose
		// them: a "-vulkan" there is what p2boost needs to do anything.
		public static string LaunchOptions(string appId) {
			string steam = SteamValue("SteamPath");
			if (steam == null) return "";
			try {
				string file = null;
				// the account that is signed in (0 while Steam is not running), else the one whose settings changed last
				object active = Registry.GetValue(@"HKEY_CURRENT_USER\Software\Valve\Steam\ActiveProcess", "ActiveUser", null);
				if (active is int && (int)active != 0) file = Path.Combine(steam, "userdata", ((uint)(int)active).ToString(), "config", "localconfig.vdf");
				if (file == null || !File.Exists(file)) {
					string users = Path.Combine(steam, "userdata");
					if (!Directory.Exists(users)) return "";
					file = Directory.GetDirectories(users).Select(d => Path.Combine(d, "config", "localconfig.vdf")).Where(File.Exists)
						.OrderByDescending(f => File.GetLastWriteTimeUtc(f)).FirstOrDefault();
				}
				return file == null ? "" : AfterCommand(AppLaunchOptions(File.ReadAllText(file), appId));
			} catch (Exception ex) {
				if (ex is IOException || ex is UnauthorizedAccessException || ex is System.Security.SecurityException || ex is ArgumentException) return "";
				throw;
			}
		}

		public static string AfterCommand(string options) {
			int at = options.IndexOf("%command%", StringComparison.OrdinalIgnoreCase);
			return Regex.Replace(at < 0 ? options : options.Substring(at + "%command%".Length), @"\s+", " ").Trim();
		}

		// "LaunchOptions" of one game in the text of Steam's localconfig.vdf (... "apps" { "<id>" { ... } } ...)
		public static string AppLaunchOptions(string vdf, string appId) {
			var path = new List<string>(); // the keys of the blocks the reader is inside
			string key = null;
			for (int i = 0; i < vdf.Length; i++) {
				char c = vdf[i];
				if (c == '{') { path.Add(key ?? ""); key = null; continue; }
				if (c == '}') { if (path.Count > 0) path.RemoveAt(path.Count - 1); key = null; continue; }
				if (c != '"') continue;
				var text = new StringBuilder();
				for (i++; i < vdf.Length && vdf[i] != '"'; i++) {
					if (vdf[i] == '\\' && i + 1 < vdf.Length) i++; // \" and \\ stand for the character itself
					text.Append(vdf[i]);
				}
				if (key == null) { key = text.ToString(); continue; }
				bool inApp = path.Count >= 2 && path[path.Count - 1] == appId && path[path.Count - 2].Equals("apps", StringComparison.OrdinalIgnoreCase);
				if (inApp && key.Equals("LaunchOptions", StringComparison.OrdinalIgnoreCase)) return text.ToString();
				key = null;
			}
			return "";
		}

		// Steam stores its path in lower case; show the folder as Explorer does.
		static string ActualCase(string path) {
			try {
				var d = new DirectoryInfo(path);
				var parts = new List<string>();
				while (d.Parent != null) {
					var real = d.Parent.GetFileSystemInfos(d.Name).FirstOrDefault();
					parts.Insert(0, real != null ? real.Name : d.Name);
					d = d.Parent;
				}
				parts.Insert(0, d.Name.ToUpperInvariant());
				return Path.Combine(parts.ToArray());
			} catch (IOException) { return path; } catch (UnauthorizedAccessException) { return path; }
		}
	}

	class LaunchRequest {
		public string GameDir;
		public string Demo, Partner;   // Partner: the other player's demo of the same co-op run, or null
		public string Map, MapName;
		public bool Coop;
		public int Part = 1;           // the part to start from
		public double TakeOver = -1;   // the second of the run to take over at instead of the part's start (-1: the part's)
		public Options Options;
	}

	class LaunchResult {
		public bool Ok;
		public string Message;         // for the status line
	}

	static class GameLauncher {
		public const string PluginFile = "p2practice.dll";
		// The launcher's cfgs (the launch one and those saved under a name) live in cfg\p2practice, out of the way
		// of the player's own: "exec p2practice/<name>" runs one.
		public const string CfgFolder = "p2practice", LaunchCfg = "launch", OldLaunchCfg = "p2practice_launch";
		public static string CfgPath(string gameDir, string name) { return Path.Combine(gameDir, "portal2", "cfg", CfgFolder, name + ".cfg"); }
		public static string ExecName(string name) { return CfgFolder + "/" + name; }
		// ChocolateLoading (memory snapshots for save states): its loader and DLL, shipped in a folder next to the
		// launcher and put into the game folder when save states are on
		public const string ChocoDir = "chocolateloading", ChocoExe = "chocoload.exe", ChocoDll = "chocolateloading.dll";
		const string SteamAppId = "620";
		const int MaxConsoleCommand = 500; // the game's console cuts a command off a little after this

		// for tests: say whether the game / Steam counts as running, instead of looking (--game-running, --steam-running)
		public static bool? GameRunningOverride, SteamRunningOverride;
		// for tests: the player's Steam launch options, instead of reading Steam's settings (--steam-options)
		public static string SteamOptionsOverride;

		enum GameState { NotRunning, Running, AnotherCopy }

		public static LaunchResult Launch(LaunchRequest r) {
			if (!GameLocator.IsGameDir(r.GameDir)) return Fail("Portal 2 wasn't found. Choose its folder under Game > Choose Portal 2 folder.");
			if (!Regex.IsMatch(r.Map ?? "", @"^[A-Za-z0-9_][A-Za-z0-9_\-./]*$")) return Fail("This demo's map name (" + r.Map + ") can't be given to the game.");
			if (!File.Exists(r.Demo)) return Fail("The demo is no longer there: " + r.Demo);
			if (r.Partner != null && !File.Exists(r.Partner)) return Fail("The partner's demo is no longer there: " + r.Partner);

			// a dry run changes nothing outside the launcher's own folder (unless a test asks it to, in a made-up game folder)
			bool writes = !App.DryRun || App.ApplyFiles;
			var notes = new List<string>();

			string other;
			var state = FindGame(r.GameDir, out other);
			if (state == GameState.AnotherCopy) return Fail("Another Portal 2 is running (" + other + "). Close it first: only one can run at a time.");
			bool running = state == GameState.Running;

			string demo, partner, error;
			if (!StageDemos(r, writes, notes, out demo, out partner, out error)) return Fail(error);
			if (!InstallPlugin(r.GameDir, running, writes, notes, out error)) return Fail(error);
			if (r.Options.SaveStates && !InstallChocolate(r.GameDir, running, writes, notes, out error)) return Fail(error);

			var commands = Commands(r, demo, partner);
			string extra = Regex.Replace(r.Options.Extra ?? "", @"\s+", " ").Trim();
			string what = r.MapName + ", " + (r.Options.Watch ? "watching from part " : "part ") + Math.Max(1, r.Part) + (r.Options.SaveStates ? ", save states" : "");
			string tail = notes.Count > 0 ? "  " + string.Join(" ", notes) : "";

			// The session is a cfg the game executes: the settings, the run, the map. One "exec" starts it, on the
			// command line of a new game or in the console of one that is already up. (The plugin itself is loaded
			// by the game as it starts, from its addon file: see InstallPlugin.)
			string cfg = CfgPath(r.GameDir, LaunchCfg);
			if (writes) MoveOldCfgs(r.GameDir, notes);
			var lines = new List<string>(commands);
			if (running) lines.AddRange(ExtraCommands(extra)); // a new game takes these from its command line instead
			if (App.DryRun) {
				App.Log("launch: " + what + (running ? " - Portal 2 counts as running, so nothing is started:" : ""));
				App.Log((writes ? "wrote " : "would write ") + cfg + ":");
				foreach (var l in lines) App.Log("  " + l);
			}
			if (writes) {
				try {
					Directory.CreateDirectory(Path.GetDirectoryName(cfg));
					File.WriteAllLines(cfg, lines, Encoding.Default); // the game reads cfgs in the system code page
				} catch (Exception ex) {
					if (!(ex is IOException || ex is UnauthorizedAccessException)) throw;
					return Fail("Couldn't write " + cfg + ": " + ex.Message);
				}
			}

			if (running) {
				string paste = "exec " + ExecName(LaunchCfg);
				if (App.DryRun) {
					App.Log("would copy to the clipboard: " + paste);
					foreach (var n in notes) App.Log("note: " + n);
				}
				if (App.DryRun) return Done("Dry run (Portal 2 counts as running): " + (writes ? "wrote " : "would write ") + cfg + " and would copy \"" + paste + "\" to the clipboard. See " + App.LogPath + tail);
				bool copied = true;
				try { Clipboard.SetText(paste); } catch (ExternalException) { copied = false; } // another program is holding the clipboard
				return Done("Portal 2 is already running. Open its console and " + (copied ? "paste:  " + paste + "  (it's on the clipboard)." : "type:  " + paste) + tail);
			}

			// start the game: through ChocolateLoading's loader for save states (it starts portal2.exe itself, with
			// Steam up), else through Steam when it's running (as the library does), else directly
			string steam = SteamRunning() ? GameLocator.SteamExe() : null;
			string exe, first = "";
			if (r.Options.SaveStates) {
				if (steam == null) return Fail("Save states start the game through ChocolateLoading, which needs Steam running. Start Steam, then launch again.");
				exe = Path.Combine(r.GameDir, ChocoExe);
			} else {
				exe = steam ?? Path.Combine(r.GameDir, "portal2.exe");
				first = steam != null ? "-applaunch " + SteamAppId + " " : "-steam ";
			}
			// Steam adds the player's launch options to a game it starts. A start that goes around it would lose them
			// (and with "-vulkan" gone, p2boost does nothing): they are added here, before the launcher's own "extra",
			// which has the last word as it does through Steam.
			string own = exe == steam ? "" : SteamOptionsOverride ?? GameLocator.LaunchOptions(SteamAppId);
			if (own.Length > 0) {
				notes.Add("With your Steam launch options (" + own + ").");
				tail = "  " + string.Join(" ", notes);
			}
			string args = first + "-novid +exec " + ExecName(LaunchCfg) + (own.Length > 0 ? " " + own : "") + (extra.Length > 0 ? " " + extra : "");
			string commandLine = "\"" + exe + "\" " + args;
			if (App.DryRun) {
				App.Log("launch: " + what);
				App.Log("command line: " + commandLine);
				App.Log("working directory: " + r.GameDir);
				foreach (var n in notes) App.Log("note: " + n);
				return Done("Dry run, nothing started: " + commandLine + tail);
			}
			try {
				using (Process.Start(new ProcessStartInfo(exe, args) { UseShellExecute = false, WorkingDirectory = r.GameDir })) { }
			} catch (Exception ex) {
				if (!(ex is Win32Exception || ex is IOException || ex is InvalidOperationException)) throw;
				return Fail("Portal 2 couldn't be started: " + ex.Message);
			}
			return Done("Starting Portal 2" + (steam != null ? " through Steam" : "") + ": " + what + "." + tail);
		}

		static LaunchResult Fail(string message) {
			if (App.DryRun) App.Log("launch refused: " + message);
			return new LaunchResult { Message = message };
		}
		static LaunchResult Done(string message) { return new LaunchResult { Ok = true, Message = message }; }

		// The console commands that set the session up, in the order the plugin wants them (without the leading +).
		public static List<string> Commands(LaunchRequest r, string demo, string partner) {
			var o = r.Options;
			bool bot = r.Coop && !o.RealPartner; // alone in co-op: split screen, a bot plays the other robot
			var c = new List<string>();
			c.Add("prac_set leadin " + Options.Num(o.LeadIn));
			c.Add("prac_set ghost " + (o.Ghost ? 1 : 0));
			c.Add("prac_set ghostcolor " + (o.GhostColor == "" ? "team" : o.GhostColor));
			c.Add("prac_set ghostopacity " + Options.Num(o.GhostOpacity));
			c.Add("prac_set hud " + (o.Clock ? 1 : 0));
			c.Add("prac_set speedometer " + (o.Speedometer ? 1 : 0));
			c.Add("prac_set path " + (o.Line ? 1 : 0));
			c.Add("prac_set speed " + Options.Num(o.Speed));
			c.Add("prac_set loop " + (o.Loop ? 1 : 0));
			c.Add("prac_set reset " + (o.Reset == "instant" ? "soft" : o.Reset == "restart" ? "reload" : "auto"));
			c.Add("prac_set snapshots " + (o.SaveStates ? 1 : 0));
			c.Add("prac_set partner " + (r.Coop && o.RealPartner ? 0 : 1));
			// with a real partner the host is ATLAS and the client P-body, as always: nothing to choose
			c.Add("prac_role " + (bot ? (o.Orange ? "orange" : "blue") : "auto"));
			c.Add("prac_load \"" + demo + "\"" + (partner != null ? " \"" + partner + "\"" : ""));
			c.Add("prac_auto " + (o.Watch ? "watch " : "") + (r.TakeOver >= 0 ? "at " + Options.Num(r.TakeOver) : Math.Max(1, r.Part).ToString()));
			// with a real partner the player hosts the map as usual: the route is loaded and armed, and starts there
			if (!r.Coop) c.Add("map " + r.Map);
			else if (bot) c.Add("ss_map " + r.Map);
			return c;
		}

		// Writes the session as a cfg under the player's own name, for "exec <name>" in the game whenever they like:
		// the same commands a launch runs, with the demo where it is (a launch's staged copies come and go, so a
		// demo the game can't read in place gets a lasting copy of its own).
		public static LaunchResult SaveCfg(LaunchRequest r, string name) {
			if (!Regex.IsMatch(name ?? "", @"^[A-Za-z0-9_\-]{1,40}$")) return Fail("Name the cfg with letters, digits, _ or - only: it becomes cfg\\" + CfgFolder + "\\<name>.cfg.");
			if (name.Equals(LaunchCfg, StringComparison.OrdinalIgnoreCase)) return Fail("\"" + LaunchCfg + "\" is the launcher's own cfg: choose another name.");
			if (!GameLocator.IsGameDir(r.GameDir)) return Fail("Portal 2 wasn't found. Choose its folder under Game > Choose Portal 2 folder.");
			if (!Regex.IsMatch(r.Map ?? "", @"^[A-Za-z0-9_][A-Za-z0-9_\-./]*$")) return Fail("This demo's map name (" + r.Map + ") can't be given to the game.");
			if (!File.Exists(r.Demo)) return Fail("The demo is no longer there: " + r.Demo);
			if (r.Partner != null && !File.Exists(r.Partner)) return Fail("The partner's demo is no longer there: " + r.Partner);
			bool writes = !App.DryRun || App.ApplyFiles;
			var notes = new List<string>();
			string other;
			bool running = FindGame(r.GameDir, out other) == GameState.Running;

			string demo = r.Demo, partner = r.Partner;
			bool tooLong = ("prac_load \"" + demo + "\"" + (partner != null ? " \"" + partner + "\"" : "")).Length > MaxConsoleCommand;
			if (tooLong || !SafeForGame(demo) || (partner != null && !SafeForGame(partner))) {
				string dir = Path.Combine(r.GameDir, "portal2", "demos", "p2practice", "saved");
				if (!SafeForGame(dir)) return Fail("This demo's path has characters Portal 2 can't read (like ; or letters outside this PC's language). Move the demo to a plainly named folder.");
				try {
					demo = Stage(r.Demo, dir, writes, notes);
					if (partner != null) partner = Stage(r.Partner, dir, writes, notes);
				} catch (Exception ex) {
					if (!(ex is IOException || ex is UnauthorizedAccessException)) throw;
					return Fail("A copy of the demo couldn't be made in " + dir + ": " + ex.Message);
				}
			}
			string error;
			if (!InstallPlugin(r.GameDir, running, writes, notes, out error)) return Fail(error);

			var lines = new List<string>(Commands(r, demo, partner));
			lines.AddRange(ExtraCommands(Regex.Replace(r.Options.Extra ?? "", @"\s+", " ").Trim()));
			string cfg = CfgPath(r.GameDir, name);
			if (writes) MoveOldCfgs(r.GameDir, notes);
			if (App.DryRun) {
				App.Log("save cfg: " + (writes ? "wrote " : "would write ") + cfg + ":");
				foreach (var l in lines) App.Log("  " + l);
			}
			if (writes) {
				try {
					Directory.CreateDirectory(Path.GetDirectoryName(cfg));
					File.WriteAllLines(cfg, lines, Encoding.Default);
				} catch (Exception ex) {
					if (!(ex is IOException || ex is UnauthorizedAccessException)) throw;
					return Fail("Couldn't write " + cfg + ": " + ex.Message);
				}
			}
			string tail = notes.Count > 0 ? "  " + string.Join(" ", notes) : "";
			return Done((writes ? "Saved " : "Would save ") + "cfg\\" + CfgFolder + "\\" + name + ".cfg. In the game's console,  exec " + ExecName(name) + "  starts this practice again (from the menu or inside a level)." + tail);
		}

		// Earlier versions wrote the launcher's cfgs straight into cfg\. The launch cfg is just deleted (each launch
		// writes it again); a cfg saved under a name is moved into cfg\p2practice. Only cfgs this launcher wrote
		// are touched: those started with "plugin_load p2practice" (a command the game had then) and load a route
		// with prac_load.
		static void MoveOldCfgs(string gameDir, List<string> notes) {
			string dir = Path.Combine(gameDir, "portal2", "cfg");
			int moved = 0;
			try {
				string old = Path.Combine(dir, OldLaunchCfg + ".cfg");
				if (File.Exists(old)) File.Delete(old);
				if (!Directory.Exists(dir)) return;
				foreach (string file in Directory.GetFiles(dir, "*.cfg")) {
					string[] lines = File.ReadAllLines(file, Encoding.Default);
					if (lines.Length == 0 || lines[0].Trim() != "plugin_load p2practice" || !lines.Any(l => l.StartsWith("prac_load "))) continue;
					string target = Path.Combine(dir, CfgFolder, Path.GetFileName(file));
					if (File.Exists(target)) continue; // never overwrite: leave it where it is
					Directory.CreateDirectory(Path.GetDirectoryName(target));
					File.Move(file, target);
					moved++;
				}
			} catch (Exception ex) {
				if (!(ex is IOException || ex is UnauthorizedAccessException)) throw;
			}
			if (moved > 0) notes.Add("Moved " + moved + " saved cfg" + (moved == 1 ? "" : "s") + " into cfg\\" + CfgFolder + ": run " + (moved == 1 ? "it" : "them") + " with  exec " + CfgFolder + "/<name>.");
		}

		// The "+command arguments" among the player's own launch options, for the cfg ("-switches" only mean
		// something when the game starts).
		static List<string> ExtraCommands(string extra) {
			var result = new List<string>();
			StringBuilder current = null;
			foreach (Match m in Regex.Matches(extra, "(?:\"[^\"]*\"?|\\S)+")) {
				string t = m.Value;
				bool isSwitch = t.Length > 1 && t[0] == '-' && !char.IsDigit(t[1]) && t[1] != '.';
				if ((t[0] == '+' && t.Length > 1) || isSwitch) {
					if (current != null) result.Add(current.ToString());
					current = isSwitch ? null : new StringBuilder(t.Substring(1));
				} else if (current != null) current.Append(' ').Append(t);
			}
			if (current != null) result.Add(current.ToString());
			return result;
		}

		// ---- demo paths the game can't take ----

		// The game reads its command line and cfgs in the system's code page, ends a console command at ';' and
		// can't have a '"' inside a quoted argument.
		static bool SafeForGame(string path) {
			foreach (char c in path) if (c < 32 || c == '"' || c == ';') return false;
			try {
				var ansi = Encoding.Default;
				return ansi.GetString(ansi.GetBytes(path)) == path;
			} catch (ArgumentException) { return false; }
		}

		// Uses the demos where they are when the game can read their paths; otherwise copies them aside under a
		// plain name and uses the copies.
		static bool StageDemos(LaunchRequest r, bool writes, List<string> notes, out string demo, out string partner, out string error) {
			demo = r.Demo;
			partner = r.Partner;
			error = null;
			bool tooLong = ("prac_load \"" + demo + "\"" + (partner != null ? " \"" + partner + "\"" : "")).Length > MaxConsoleCommand;
			bool stageDemo = tooLong || !SafeForGame(demo), stagePartner = partner != null && (tooLong || !SafeForGame(partner));

			// next to the launcher if the game can read that path, else in the game's own demos folder
			string own = Path.Combine(App.Home, "staged"), inGame = Path.Combine(r.GameDir, "portal2", "demos", "p2practice");
			string dir = SafeForGame(own) && own.Length <= 150 ? own : inGame;
			if (!stageDemo && !stagePartner) {
				if (writes) { RemoveCopies(own, null, null); RemoveCopies(inGame, null, null); } // an earlier launch's
				return true;
			}
			if (!SafeForGame(dir)) {
				error = "This demo's path has characters Portal 2 can't read (like ; or letters outside this PC's language). Move the demo to a plainly named folder.";
				return false;
			}
			try {
				if (stageDemo) demo = Stage(r.Demo, dir, writes, notes);
				if (stagePartner) partner = Stage(r.Partner, dir, writes, notes);
				if (writes) RemoveCopies(dir, demo, partner); // only the copies of this launch stay
			} catch (Exception ex) {
				if (!(ex is IOException || ex is UnauthorizedAccessException)) throw;
				error = "This demo's path has characters Portal 2 can't read, and a copy couldn't be made in " + dir + ": " + ex.Message;
				return false;
			}
			return true;
		}

		// deletes the demo copies in a staging folder (files named the way Stage names them), except the two named
		static void RemoveCopies(string dir, string keep, string keepToo) {
			try {
				if (!Directory.Exists(dir)) return;
				foreach (var old in Directory.GetFiles(dir, "*.dem")) {
					if (!Regex.IsMatch(Path.GetFileName(old), @"-[0-9a-f]{8}\.dem$", RegexOptions.IgnoreCase)) continue; // not one of ours
					if ((keep != null && Settings.SamePath(old, keep)) || (keepToo != null && Settings.SamePath(old, keepToo))) continue;
					try { File.Delete(old); } catch (IOException) { } catch (UnauthorizedAccessException) { }
				}
			} catch (IOException) { } catch (UnauthorizedAccessException) { }
		}

		static string Stage(string source, string dir, bool writes, List<string> notes) {
			// a plain name that stays the same for the same demo: its letters and digits, and a number made from its path
			string plain = Regex.Replace(Path.GetFileNameWithoutExtension(source), "[^A-Za-z0-9_.-]", "_");
			if (plain.Length > 60) plain = plain.Substring(0, 60);
			if (plain.Trim('_', '.', '-').Length == 0) plain = "demo";
			uint hash = 2166136261;
			foreach (char c in source.ToLowerInvariant()) hash = (hash ^ c) * 16777619;
			string target = Path.Combine(dir, plain + "-" + hash.ToString("x8") + ".dem");
			if (!writes) {
				notes.Add("Would copy " + Path.GetFileName(source) + " to " + target + " (the game can't read its path).");
				return target;
			}
			Directory.CreateDirectory(dir);
			var from = new FileInfo(source);
			var to = new FileInfo(target);
			if (!to.Exists || to.Length != from.Length || to.LastWriteTimeUtc != from.LastWriteTimeUtc) File.Copy(source, target, true);
			notes.Add("Using a copy of " + Path.GetFileName(source) + " (the game can't read its path).");
			return target;
		}

		// ---- the plugin ----

		// The game loads its plugins as it starts, one for each portal2\addons\*.vdf file (it has no plugin_load
		// command any more). This is the plugin's.
		public const string AddonFile = "p2practice.vdf";
		const string AddonText = "\"Plugin\"\r\n{\r\n\t\"file\"\t\"p2practice\"\r\n}\r\n";
		public static string AddonPath(string gameDir) { return Path.Combine(gameDir, "portal2", "addons", AddonFile); }

		// Puts the plugin into the game folder: its addon file, and the p2practice.dll that ships next to the
		// launcher when the one there is missing or another build. False (with the reason) when there is no plugin
		// to launch with.
		static bool InstallPlugin(string gameDir, bool running, bool writes, List<string> notes, out string error) {
			return InstallPluginFile(gameDir, running, writes, notes, out error) && InstallAddon(gameDir, running, writes, notes, out error);
		}

		static bool InstallAddon(string gameDir, bool running, bool writes, List<string> notes, out string error) {
			error = null;
			string addon = AddonPath(gameDir);
			try {
				if (File.Exists(addon) && File.ReadAllText(addon) == AddonText) return true;
				if (!writes) {
					notes.Add("Would write " + addon + " (the game loads the plugin from it as it starts).");
					return true;
				}
				Directory.CreateDirectory(Path.GetDirectoryName(addon));
				File.WriteAllText(addon, AddonText, Encoding.ASCII);
				// a game that is already up started without it
				if (running) notes.Add("The game loads the plugin as it starts: if the prac_ commands are unknown, restart Portal 2 once.");
				return true;
			} catch (Exception ex) {
				if (!(ex is IOException || ex is UnauthorizedAccessException)) throw;
				error = "The plugin's addon file couldn't be written (" + addon + "): " + ex.Message;
				return false;
			}
		}

		static bool InstallPluginFile(string gameDir, bool running, bool writes, List<string> notes, out string error) {
			error = null;
			string shipped = Path.Combine(App.ExeDir, PluginFile), installed = Path.Combine(gameDir, PluginFile);
			bool have = File.Exists(installed);
			if (!File.Exists(shipped)) {
				if (have) { notes.Add(PluginFile + " isn't next to P2Practice.exe; using the one already in the game folder."); return true; }
				error = PluginFile + " is missing next to P2Practice.exe, so the plugin can't be put in the game folder.";
				if (!App.DryRun) return false;
				notes.Add(error); // a dry run still shows what it would start
				error = null;
				return true;
			}
			try {
				if (have && SameContent(shipped, installed)) return true;
				if (!writes) {
					notes.Add("Would " + (have ? "update" : "install") + " the plugin (copy " + shipped + " to " + installed + ").");
					return true;
				}
				File.Copy(shipped, installed, true);
				notes.Add(have ? "Plugin updated in the game folder." : "Plugin installed in the game folder.");
				return true;
			} catch (Exception ex) {
				if (!(ex is IOException || ex is UnauthorizedAccessException)) throw;
				if (have) {
					// the game keeps a loaded plugin's file open
					notes.Add(running ? "The plugin in the game folder couldn't be updated because Portal 2 is running; the game keeps using the one it has. Close it to update."
					                  : "The plugin in the game folder couldn't be updated (" + ex.Message + "); using the one there.");
					return true;
				}
				error = "The plugin couldn't be copied to " + installed + ": " + ex.Message;
				return false;
			}
		}

		// Puts ChocolateLoading's loader and DLL (shipped in a folder next to the launcher) into the game folder when
		// they are missing or another build; the ones already there do when nothing is shipped.
		static bool InstallChocolate(string gameDir, bool running, bool writes, List<string> notes, out string error) {
			error = null;
			foreach (var file in new[] { ChocoExe, ChocoDll }) {
				string shipped = Path.Combine(App.ExeDir, ChocoDir, file), installed = Path.Combine(gameDir, file);
				bool have = File.Exists(installed);
				if (!File.Exists(shipped)) {
					if (have) continue;
					error = "Save states need ChocolateLoading (" + file + ") in the Portal 2 folder, and none is shipped next to P2Practice.exe (" + ChocoDir + "\\). See the README.";
					return false;
				}
				try {
					if (have && SameContent(shipped, installed)) continue;
					if (!writes) { notes.Add("Would " + (have ? "update " : "install ") + file + " in the game folder."); continue; }
					File.Copy(shipped, installed, true);
					notes.Add(file + (have ? " updated" : " installed") + " in the game folder.");
				} catch (Exception ex) {
					if (!(ex is IOException || ex is UnauthorizedAccessException)) throw;
					if (have) { notes.Add(file + " in the game folder couldn't be updated" + (running ? " while Portal 2 is running" : "") + "; using the one there."); continue; }
					error = file + " couldn't be copied to " + installed + ": " + ex.Message;
					return false;
				}
			}
			return true;
		}

		static bool SameContent(string a, string b) {
			if (new FileInfo(a).Length != new FileInfo(b).Length) return false;
			return File.ReadAllBytes(a).SequenceEqual(File.ReadAllBytes(b));
		}

		// "Remove plugin from game": takes the plugin (with its addon file and the launch cfg) out of the game folder again.
		public static string RemovePlugin(string gameDir) {
			if (!GameLocator.IsGameDir(gameDir)) return "Portal 2 wasn't found, so there is nothing to remove.";
			string dll = Path.Combine(gameDir, PluginFile), addon = AddonPath(gameDir), cfg = CfgPath(gameDir, LaunchCfg);
			string oldCfg = Path.Combine(gameDir, "portal2", "cfg", OldLaunchCfg + ".cfg");
			if (!File.Exists(dll) && !File.Exists(addon) && !File.Exists(cfg) && !File.Exists(oldCfg)) return "The plugin isn't in the game folder.";
			if (App.DryRun && !App.ApplyFiles) {
				App.Log("remove plugin: would delete " + dll + ", " + addon + " and " + cfg);
				return "Dry run: would delete " + dll + ".";
			}
			try {
				File.Delete(dll);
				File.Delete(addon);
				File.Delete(cfg);
				File.Delete(oldCfg);
				if (App.DryRun) App.Log("remove plugin: deleted " + dll + ", " + addon + " and " + cfg);
				return "Plugin removed from the game folder.";
			} catch (Exception ex) {
				if (!(ex is IOException || ex is UnauthorizedAccessException)) throw;
				string other;
				return FindGame(gameDir, out other) == GameState.Running ? "The plugin is in use: close Portal 2 first, then remove it."
				                                                          : "The plugin couldn't be removed: " + ex.Message;
			}
		}

		// ---- what is running ----

		static bool SteamRunning() {
			if (SteamRunningOverride.HasValue) return SteamRunningOverride.Value;
			return ProcessPaths("steam").Count > 0;
		}

		// Is this Portal 2 running? A portal2.exe from another folder is a mod's own copy: the game won't start
		// beside it, and it wouldn't read this game's cfg.
		static GameState FindGame(string gameDir, out string otherPath) {
			otherPath = null;
			if (GameRunningOverride.HasValue) return GameRunningOverride.Value ? GameState.Running : GameState.NotRunning;
			string exe = Path.Combine(gameDir, "portal2.exe");
			var state = GameState.NotRunning;
			foreach (var path in ProcessPaths("portal2")) {
				// (a process whose path can't be read is taken for the game)
				if (path == null || Settings.SamePath(path, exe)) return GameState.Running;
				otherPath = path;
				state = GameState.AnotherCopy;
			}
			return state;
		}

		// the exe path of every running process of that name (null for one that can't be asked)
		static List<string> ProcessPaths(string name) {
			var paths = new List<string>();
			Process[] all;
			try { all = Process.GetProcessesByName(name); } catch (InvalidOperationException) { return paths; }
			foreach (var p in all) {
				try { paths.Add(ImagePath(p.Id)); } catch (InvalidOperationException) { }
				p.Dispose();
			}
			return paths;
		}

		static string ImagePath(int pid) {
			IntPtr h = OpenProcess(0x1000 /* PROCESS_QUERY_LIMITED_INFORMATION */, false, pid);
			if (h == IntPtr.Zero) {
				if (Marshal.GetLastWin32Error() == 87 /* ERROR_INVALID_PARAMETER */) throw new InvalidOperationException("the process has ended");
				return null;
			}
			try {
				var sb = new StringBuilder(1024);
				int size = sb.Capacity;
				return QueryFullProcessImageName(h, 0, sb, ref size) ? sb.ToString(0, size) : null;
			} finally { CloseHandle(h); }
		}

		[DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenProcess(int access, bool inherit, int pid);
		[DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern bool QueryFullProcessImageName(IntPtr process, int flags, StringBuilder name, ref int size);
		[DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
	}
}
