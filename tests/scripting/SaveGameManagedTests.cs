using System;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using Coral.Managed.Interop;
using Lux;

// Save games (#108) are C# only: the native side supplies the folder, so the whole contract is checked here.
internal static unsafe partial class ScriptingManagedTests
{
	private static string s_SaveFolder = "";
	private static NativeString SaveFolderStandIn() => s_SaveFolder;

	private sealed class SavedStats
	{
		public int Deaths;
		public Vector3 Checkpoint;
	}

	private static void CheckThrows<TException>(Action action, string what) where TException : Exception
	{
		bool thrown = false;
		try { action(); }
		catch (TException) { thrown = true; }
		Check(thrown, what);
	}

	// Its own method, so no local keeps the type alive.
	[MethodImpl(MethodImplOptions.NoInlining)]
	private static WeakReference SaveACollectibleType()
	{
		TypeBuilder builder = AssemblyBuilder.DefineDynamicAssembly(new AssemblyName("Reloadable"), AssemblyBuilderAccess.RunAndCollect)
			.DefineDynamicModule("Reloadable").DefineType("Stats", TypeAttributes.Public);
		builder.DefineField("Deaths", typeof(int), FieldAttributes.Public);
		Type type = builder.CreateType();

		SaveGame save = SaveGame.Open("reload");
		typeof(SaveGame).GetMethod(nameof(SaveGame.Set))!.MakeGenericMethod(type).Invoke(save, new[] { "stats", Activator.CreateInstance(type) });
		Check(save.Write(), "Write a script type");
		object? read = typeof(SaveGame).GetMethod(nameof(SaveGame.Get))!.MakeGenericMethod(type).Invoke(SaveGame.Open("reload"), new object?[] { "stats", null });
		Check(read?.GetType() == type, "read a script type");
		return new WeakReference(type);
	}

	private static void RunSaves()
	{
		s_SaveFolder = Path.Combine(Path.GetTempPath(), "lux-save-" + Guid.NewGuid().ToString("N"));
		InternalCalls.SaveGame_GetFolder = &SaveFolderStandIn;
		try
		{
			SaveGame.Delete("slot 1"); // nothing to delete, not even a folder yet
			SaveGame save = SaveGame.Open("slot 1");
			Check(!SaveGame.Exists("slot 1") && SaveGame.Slots.Count == 0 && save.Get("coins", 7) == 7, "a new slot is empty");

			save.Set("coins", 10);
			save.Set("name", "Pier");
			save.Set("stats", new SavedStats { Deaths = 3, Checkpoint = new Vector3(1, 2, 3) });
			save.Set("blob", new byte[] { 0, 1, 255 });
			Check(!SaveGame.Exists("slot 1"), "nothing is written before Write");
			Check(save.Write() && save.Write(), "Write");

			SaveGame loaded = SaveGame.Open("slot 1");
			SavedStats stats = loaded.Get<SavedStats>("stats");
			Check(loaded.Get<int>("coins") == 10 && loaded.Get<string>("name") == "Pier", "numbers and text");
			Check(stats.Deaths == 3 && stats.Checkpoint == new Vector3(1, 2, 3), "a class with a vector");
			Check(loaded.Get<byte[]>("blob").SequenceEqual(new byte[] { 0, 1, 255 }), "a blob");
			Check(loaded.Get("name", 5) == 5, "a value of another type gives the fallback");
			Check(loaded.Has("coins") && loaded.Remove("coins") && !loaded.Has("coins"), "Remove");
			Check(SaveGame.Slots.SequenceEqual(new[] { "slot 1" }), "Slots");

			foreach (string bad in new[] { "", "../up", "a/b", "CON", " lead", new string('a', 65) })
				CheckThrows<ArgumentException>(() => SaveGame.Open(bad), $"the slot name '{bad}' is refused");

			string path = Path.Combine(s_SaveFolder, "slot 1.save");
			File.WriteAllText(path, "{ damaged");
			SaveGame recovered = SaveGame.Open("slot 1");
			Check(recovered.Get<int>("coins") == 10, "a damaged file is read from the backup");
			Check(recovered.Write() && File.ReadAllText(path + ".bak").Contains("coins"), "the damaged file never becomes the backup");

			File.WriteAllText(path, "{\"version\":99,\"values\":{}}");
			CheckThrows<InvalidDataException>(() => SaveGame.Open("slot 1"), "a newer version is refused");
			File.WriteAllText(path, "{ damaged");
			File.WriteAllText(path + ".bak", "{ damaged");
			CheckThrows<InvalidDataException>(() => SaveGame.Open("slot 1"), "two damaged files are refused");
			Check(File.ReadAllText(path) == "{ damaged", "and left alone");

			SaveGame.Delete("slot 1");
			Check(!SaveGame.Exists("slot 1"), "Delete");

			// Saving a game's own type must not keep it loaded: the editor unloads scripts to reload them.
			WeakReference type = SaveACollectibleType();
			for (int i = 0; i < 20 && type.IsAlive; i++)
			{
				GC.Collect();
				GC.WaitForPendingFinalizers();
			}
			Check(!type.IsAlive, "a saved type can be unloaded");
		}
		finally
		{
			if (Directory.Exists(s_SaveFolder))
				Directory.Delete(s_SaveFolder, true);
		}
	}
}
