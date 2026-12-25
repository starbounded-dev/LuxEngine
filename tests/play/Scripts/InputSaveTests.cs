// Play-mode checks for input actions (#96) and save games (#108), reported through the same Report as PlayTests.cs.
// No key is pressed: the checks cover what the project file (or the exported runtime project) carries, rebinding, and
// save files.
using System;
using System.IO;
using System.Linq;
using Lux;

namespace PlayTest
{
	public class InputActionsCheck : Entity
	{
		int m_Frame;

		void OnUpdate(float ts)
		{
			if (++m_Frame != 2) // one frame, so the actions have been sampled
				return;

			string Text() => string.Join(",", InputActions.GetBindings("Jump"));
			string project = Text();
			bool fromProject = project == "Key:Space,Button:South" && InputActions.GetBindings("Missing").Count == 0;
			bool idle = InputActions.GetValue("Jump") == 0.0f && !InputActions.IsDown("Jump") && !InputActions.WasPressed("Jump");

			InputActions.Rebind("Jump", "Mouse:Right", "-Axis:LeftY");
			bool rebound = Text() == "Mouse:Right,-Axis:LeftY";
			bool saved = InputActions.Save();
			bool refused = false;
			try { InputActions.Rebind("Jump", "Key:NotAKey"); }
			catch (ArgumentException) { refused = true; }
			bool kept = Text() == "Mouse:Right,-Axis:LeftY";
			InputActions.ResetBindings("Jump");
			bool reset = Text() == project;

			Report.Result("InputActions", fromProject && idle && rebound && saved && refused && kept && reset && InputActions.Capture() == null,
				$"project={project} ({fromProject}) idle={idle} rebound={rebound} saved={saved} refused={refused} kept={kept} reset={reset}");
		}
	}

	public class SaveGameCheck : Entity
	{
		class Stats
		{
			public int Deaths;
			public Vector3 Checkpoint;
		}

		void OnCreate()
		{
			try
			{
				Run();
			}
			catch (Exception e)
			{
				Report.Result("SaveGame", false, e.ToString().Replace('\n', ' '));
			}
		}

		void Run()
		{
			SaveGame.Delete("check 1");
			SaveGame save = SaveGame.Open("check 1");
			bool empty = !SaveGame.Exists("check 1") && !save.Has("coins") && save.Get("coins", 7) == 7;

			save.Set("coins", 10);
			save.Set("stats", new Stats { Deaths = 3, Checkpoint = new Vector3(1, 2, 3) });
			save.Set("blob", new byte[] { 0, 1, 255 });
			bool written = save.Write() && save.Write(); // twice: the second one leaves a backup

			SaveGame loaded = SaveGame.Open("check 1");
			Stats stats = loaded.Get<Stats>("stats");
			bool values = loaded.Get<int>("coins") == 10 && stats.Deaths == 3 && stats.Checkpoint.Z == 3
				&& loaded.Get<byte[]>("blob").SequenceEqual(new byte[] { 0, 1, 255 })
				&& loaded.Get("coins", "text") == "text"; // another type gives the fallback
			bool listed = SaveGame.Exists("check 1") && SaveGame.Slots.Contains("check 1");

			bool badName = false;
			try { SaveGame.Open("../escape"); }
			catch (ArgumentException) { badName = true; }

			// A damaged file is read from the backup; with both damaged it is refused, not replaced by an empty save.
			string folder = (string)typeof(SaveGame).GetProperty("Folder", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static).GetValue(null);
			string path = Path.Combine(folder, "check 1.save");
			File.WriteAllText(path, "{ damaged");
			bool fromBackup = SaveGame.Open("check 1").Get<int>("coins") == 10;
			File.WriteAllText(path + ".bak", "{ damaged");
			bool refused = false;
			try { SaveGame.Open("check 1"); }
			catch (InvalidDataException) { refused = true; }

			SaveGame.Delete("check 1");
			Report.Result("SaveGame", empty && written && values && listed && badName && fromBackup && refused && !SaveGame.Exists("check 1"),
				$"empty={empty} written={written} values={values} listed={listed} badName={badName} backup={fromBackup} refused={refused}");
		}
	}
}
