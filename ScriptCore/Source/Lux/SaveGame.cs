// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Lux
{
	/// <summary>
	/// One save slot: named values of any plain type (numbers, text, <see cref="Vector3"/>, your own classes, lists,
	/// <c>byte[]</c> blobs), kept in the player's user folder. Public fields and properties with a setter are saved.
	/// <code>
	/// var save = SaveGame.Open("slot1");
	/// save.Set("coins", 10);
	/// save.Write();
	/// int coins = save.Get("coins", 0);
	/// </code>
	/// </summary>
	public sealed class SaveGame
	{
		private const int FormatVersion = 1;

		private readonly string m_Path;
		private JsonObject m_Values;
		// The main file could not be read, so it must not become the backup.
		private bool m_FromBackup;

		/// <summary>The slot's name.</summary>
		public string Slot { get; }

		private SaveGame(string slot, string path, JsonObject values, bool fromBackup)
		{
			Slot = slot;
			m_Path = path;
			m_Values = values;
			m_FromBackup = fromBackup;
		}

		/// <summary>
		/// Loads a slot, or starts an empty one. A damaged file is read from the backup made by the previous
		/// <see cref="Write"/>.
		/// </summary>
		/// <param name="slot">1 to 64 letters, digits, spaces, '-' or '_'.</param>
		/// <exception cref="InvalidDataException">The slot exists but neither it nor its backup can be read, or a newer
		/// version of the engine wrote it. The files are left alone.</exception>
		public static SaveGame Open(string slot)
		{
			string path = PathOf(slot);
			string backup = path + ".bak";
			Exception? failure = null;

			foreach (string file in new[] { path, backup })
			{
				if (!File.Exists(file))
					continue;
				try
				{
					JsonObject root = JsonNode.Parse(File.ReadAllText(file))!.AsObject();
					if ((int)root["version"]! > FormatVersion)
						throw new NotSupportedException("A newer version of the engine wrote it.");
					JsonObject values = root["values"]!.AsObject();
					root.Remove("values");
					if (file == backup)
						Log.Warn($"Save '{slot}' was damaged; loaded the backup.");
					return new SaveGame(slot, path, values, file == backup);
				}
				catch (NotSupportedException e)
				{
					throw new InvalidDataException($"Cannot open the save '{path}': {e.Message}", e);
				}
				catch (Exception e)
				{
					failure = e;
				}
			}

			if (failure != null)
				throw new InvalidDataException($"Cannot read the save '{path}': {failure.Message}", failure);
			return new SaveGame(slot, path, new JsonObject(), false);
		}

		/// <summary>Whether the slot has been written.</summary>
		public static bool Exists(string slot)
		{
			string path = PathOf(slot);
			return File.Exists(path) || File.Exists(path + ".bak");
		}

		/// <summary>Removes a slot and its backup.</summary>
		public static void Delete(string slot)
		{
			string path = PathOf(slot);
			// File.Delete throws when the folder was never made.
			if (File.Exists(path))
				File.Delete(path);
			if (File.Exists(path + ".bak"))
				File.Delete(path + ".bak");
		}

		/// <summary>The written slots, in name order.</summary>
		public static IReadOnlyList<string> Slots
		{
			get
			{
				string folder = Folder;
				if (!Directory.Exists(folder))
					return Array.Empty<string>();
				return Directory.EnumerateFiles(folder, "*.save")
					.Select(file => Path.GetFileNameWithoutExtension(file))
					.Order(StringComparer.OrdinalIgnoreCase)
					.ToList();
			}
		}

		/// <summary>Whether the slot holds a value for the key.</summary>
		public bool Has(string key) => m_Values.ContainsKey(key);

		/// <summary>The value of a key, or the fallback when it is missing or of another type.</summary>
		public T Get<T>(string key, T fallback = default!)
		{
			if (!m_Values.TryGetPropertyValue(key, out JsonNode? node))
				return fallback;
			try
			{
				return node is null ? fallback : node.Deserialize<T>(Options())!;
			}
			catch (Exception e) when (e is JsonException or NotSupportedException)
			{
				Log.Warn($"Save '{Slot}': '{key}' is not a {typeof(T).Name}: {e.Message}");
				return fallback;
			}
			finally
			{
				ForgetTypes();
			}
		}

		/// <summary>Stores a copy of the value; later changes to the object are not saved.</summary>
		public void Set<T>(string key, T value)
		{
			try
			{
				m_Values[key] = JsonSerializer.SerializeToNode(value, Options());
			}
			finally
			{
				ForgetTypes();
			}
		}

		/// <summary>Removes one value. False when the key was not there.</summary>
		public bool Remove(string key) => m_Values.Remove(key);

		/// <summary>Removes every value.</summary>
		public void Clear() => m_Values.Clear();

		/// <summary>
		/// Writes the slot to disk, keeping the previous file as a backup. False, with the previous save intact, when it
		/// could not be written.
		/// </summary>
		public bool Write()
		{
			try
			{
				Directory.CreateDirectory(Path.GetDirectoryName(m_Path)!);
				var root = new JsonObject { ["version"] = FormatVersion, ["values"] = m_Values.DeepClone() };
				string temporary = m_Path + ".tmp";
				using (var stream = new FileStream(temporary, FileMode.Create, FileAccess.Write))
				{
					using (var writer = new Utf8JsonWriter(stream))
						root.WriteTo(writer);
					stream.Flush(true);
				}

				if (File.Exists(m_Path) && !m_FromBackup)
					File.Replace(temporary, m_Path, m_Path + ".bak");
				else
					File.Move(temporary, m_Path, true);
				m_FromBackup = false;
				return true;
			}
			catch (Exception e) when (e is IOException or UnauthorizedAccessException)
			{
				Log.Error($"Cannot write the save '{m_Path}': {e.Message}");
				return false;
			}
		}

		private static JsonSerializerOptions Options() => new() { IncludeFields = true, IgnoreReadOnlyProperties = true };

		// System.Text.Json caches what it learned about a type in statics, which would keep the game's assembly loaded
		// across a script reload. This is the handler .NET's own hot reload uses to empty them.
		private static void ForgetTypes() => s_ClearJsonCache?.Invoke(null, new object?[] { null });

		private static readonly System.Reflection.MethodInfo? s_ClearJsonCache = typeof(JsonSerializer).Assembly
			.GetType("System.Text.Json.JsonSerializerOptionsUpdateHandler")?
			.GetMethod("ClearCache", System.Reflection.BindingFlags.Public | System.Reflection.BindingFlags.Static);

		private static unsafe string Folder => (string?)InternalCalls.SaveGame_GetFolder() ?? string.Empty;

		private static string PathOf(string slot)
		{
			// Rejected rather than cleaned up, so two slots never end up in one file. Windows device names are not files.
			if (slot is null || slot.Length is 0 or > 64 || slot.Any(c => !(char.IsAsciiLetterOrDigit(c) || c is ' ' or '-' or '_'))
				|| slot != slot.Trim()
				|| System.Text.RegularExpressions.Regex.IsMatch(slot, "^(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])$", System.Text.RegularExpressions.RegexOptions.IgnoreCase))
				throw new ArgumentException($"'{slot}' is not a slot name: use 1 to 64 letters, digits, spaces, '-' or '_'.", nameof(slot));
			return Path.Combine(Folder, slot + ".save");
		}
	}
}
