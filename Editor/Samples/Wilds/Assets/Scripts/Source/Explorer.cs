// SPDX-License-Identifier: Apache-2.0
using System.Collections.Generic;
using Lux;

namespace Wilds
{
	// The camera of a person exploring a generated world. M opens the map, N makes a new world.
	public class Explorer : Entity
	{
		public int Seed = 4217;
		public float WalkSpeed = 6.0f;
		public float DriveSpeed = 40.0f;
		public float TurnSpeed = 1.6f;
		public float EyeHeight = 2.0f;
		/// <summary>Start on the create-world screen.</summary>
		public bool StartInMenu = true;

		const string Help = "WASD: move   Shift: drive   Arrows: look   E: fell a tree   M: map   C: next cave   Tab: new world";

		const float WorldSize = 10000.0f;
		const float MapSize = 200.0f;

		TerrainComponent m_Ground;
		TerrainComponent m_Model;
		readonly Entity[] m_Lakes = new Entity[8];
		readonly List<Entity> m_Rivers = new();
		Entity m_Marker;
		Entity m_Info;
		Vector3 m_Position;
		float m_Yaw, m_Pitch, m_MapYaw;
		bool m_Map;
		int m_Cave;
		bool m_Menu;
		string m_Typed = "";
		int m_Previewed = -1;
		bool m_Creating; // the world is being made in the background
		float m_Waited;
		bool m_Built;
		SaveGame m_Save;
		readonly List<float> m_Tracks = new(); // x, z, yaw, tyre
		readonly List<float> m_Cuts = new();   // x, z
		float m_Walked;
		bool m_Left;

		void OnCreate()
		{
			m_Ground = Entity.Find("Ground").GetComponent<TerrainComponent>();
			m_Model = Entity.Find("MapModel").GetComponent<TerrainComponent>();
			m_Marker = Entity.Find("MapMarker");
			m_Info = Entity.Find("InfoText");
			if (StartInMenu)
				OpenMenu();
			else
				Build();
		}

		void OnDestroy() => Save();

		void Say(string info, string help)
		{
			m_Info.GetComponent<UITextComponent>().Text = info;
			Entity.Find("HelpText").GetComponent<UITextComponent>().Text = help;
		}

		void OpenMenu()
		{
			Save();
			m_Menu = true;
			m_Typed = Seed.ToString();
			m_Previewed = -1;
			m_Creating = true; // show this seed's map straight away
			m_Waited = 0.0f;
		}

		// The create-world screen: type a seed, look at its map, then walk into it. The same number is the
		// same world on any computer, so friends can share it.
		void UpdateMenu(float ts)
		{
			if (!m_Creating)
			{
				for (int digit = 0; digit <= 9; digit++)
				{
					if (Input.IsKeyPressed((KeyCode)((int)KeyCode.D0 + digit)) && m_Typed.Length < 6)
						m_Typed += digit;
				}
				if (Input.IsKeyPressed(KeyCode.Backspace) && m_Typed.Length > 0)
					m_Typed = m_Typed[..^1];
				if (Input.IsKeyPressed(KeyCode.R))
					m_Typed = Random.Range(0, 1000000).ToString();
			}

			int typed = int.TryParse(m_Typed, out int value) ? value : 0;
			if (Input.IsKeyPressed(KeyCode.Enter) && !m_Creating)
			{
				m_Creating = true;
				m_Waited = 0.0f;
			}
			if (m_Creating)
				m_Waited += ts;
			if (m_Creating && m_Ground.Prepare((uint)typed))
			{
				m_Creating = false;
				if (typed != m_Previewed)
				{
					Seed = typed;
					m_Model.Generate((uint)Seed, 257, MapSize, MapSize / WorldSize * 1.3f, 1.0f);
					m_Previewed = typed;
				}
				else
				{
					m_Menu = false;
					Build();
					return;
				}
			}

			Say(m_Creating ? $"Creating the world   {(int)m_Waited} s" : $"New world   Seed {m_Typed}_",
				m_Creating ? "A new world takes about ten seconds" : typed == m_Previewed ? "Enter: explore this world   0-9: another seed   R: random" : "Enter: show the map   0-9: type a seed   R: random");
			m_MapYaw += ts * 0.15f;
			m_Marker.Translation = m_Model.Entity.Translation + new Vector3(0.0f, -1000.0f, 0.0f);
			OrbitModel();
		}

		void OrbitModel()
		{
			Vector3 centre = m_Model.Entity.Translation;
			Vector3 behind = new Vector3(Mathf.Sin(m_MapYaw), 0.0f, Mathf.Cos(m_MapYaw));
			Translation = centre + behind * 190.0f + new Vector3(0.0f, 190.0f, 0.0f);
			Rotation = new Vector3(-0.74f, m_MapYaw, 0.0f);
		}

		// What a person changed in a world stays changed: footprints, tyre tracks and felled trees.
		void Restore()
		{
			m_Save = SaveGame.Open($"wilds-{Seed}");
			m_Tracks.Clear();
			m_Tracks.AddRange(m_Save.Get("tracks", System.Array.Empty<float>()));
			m_Cuts.Clear();
			m_Cuts.AddRange(m_Save.Get("cuts", System.Array.Empty<float>()));
			for (int i = 0; i + 3 < m_Tracks.Count; i += 4)
				m_Ground.AddTrack(m_Tracks[i], m_Tracks[i + 1], m_Tracks[i + 2], m_Tracks[i + 3] > 0.5f);
			for (int i = 0; i + 1 < m_Cuts.Count; i += 2)
				m_Ground.CutTree(m_Cuts[i], m_Cuts[i + 1]);
		}

		void Save()
		{
			if (m_Save == null || !m_Built)
				return;
			m_Save.Set("tracks", m_Tracks.ToArray());
			m_Save.Set("cuts", m_Cuts.ToArray());
			m_Save.Write();
		}

		void Mark(float x, float z, bool tyre)
		{
			m_Ground.AddTrack(x, z, m_Yaw, tyre);
			m_Tracks.AddRange(new[] { x, z, m_Yaw, tyre ? 1.0f : 0.0f });
			if (m_Tracks.Count > 6000)
				m_Tracks.RemoveRange(0, 4);
		}

		// Footprints every stride, or two tyre tracks while driving.
		void LeaveTracks(float moved, bool driving, Vector3 right)
		{
			m_Walked += moved;
			if (m_Walked < (driving ? 1.1f : 0.75f))
				return;
			m_Walked = 0.0f;
			if (driving)
			{
				Mark(m_Position.X - right.X * 0.8f, m_Position.Z - right.Z * 0.8f, true);
				Mark(m_Position.X + right.X * 0.8f, m_Position.Z + right.Z * 0.8f, true);
				return;
			}
			m_Left = !m_Left;
			float aside = m_Left ? -0.18f : 0.18f;
			Mark(m_Position.X + right.X * aside, m_Position.Z + right.Z * aside, false);
		}

		void Build()
		{
			m_Ground.Generate((uint)Seed, 2049, WorldSize);
			m_Model.Generate((uint)Seed, 257, MapSize, MapSize / WorldSize * 1.3f, 1.0f);
			FillLakes();
			FillRivers();
			Restore();
			m_Built = true;
			Say("", Help);
			// Begin on a road, looking along it.
			if (m_Ground.TryGetRoadPoint((uint)Seed, 0, 0.35f, out Vector3 road, out Vector3 along))
			{
				m_Position = road;
				m_Yaw = Mathf.Atan2(-along.X, -along.Z);
			}
			else
				m_Position = DryStart();
		}

		bool Flooded(float x, float height, float z)
		{
			for (uint i = 0; i < 8; i++)
			{
				if (m_Ground.TryGetLake((uint)Seed, i, out Vector3 centre, out Vector2 size) && height < centre.Y + 1.0f
					&& Mathf.Abs(x - centre.X) < size.X * 0.5f && Mathf.Abs(z - centre.Z) < size.Y * 0.5f)
					return true;
			}
			return false;
		}

		void FillLakes()
		{
			for (uint i = 0; i < 8; i++)
			{
				bool found = m_Ground.TryGetLake((uint)Seed, i, out Vector3 centre, out Vector2 size);
				if (m_Lakes[i] == null)
				{
					m_Lakes[i] = Entity.Create($"Lake{i}");
					m_Lakes[i].AddComponent<WaterComponent>();
				}
				WaterComponent water = m_Lakes[i].GetComponent<WaterComponent>();
				water.Enabled = found;
				if (!found)
					continue;
				m_Lakes[i].Translation = centre;
				water.Size = size;
				// A still mountain lake: dark, with small waves.
				water.Colour = new Vector3(0.012f, 0.045f, 0.038f);
				water.WaveHeight = 0.06f;
				water.WaveLength = 5.0f;
				water.Clarity = 3.0f;
			}
		}

		void FillRivers()
		{
			foreach (Entity river in m_Rivers)
			{
				foreach (Entity point in river.Children)
					point.Destroy();
				river.Destroy();
			}
			m_Rivers.Clear();
			for (uint i = 0; m_Ground.TryGetRiverPoint((uint)Seed, i, 0, out Vector3 point); i++)
			{
				Entity river = Entity.Create($"River{i}");
				WaterComponent water = river.AddComponent<WaterComponent>();
				water.Shape = WaterShape.River;
				water.RiverWidth = 18.0f;
				water.FlowSpeed = 1.2f;
				water.Colour = new Vector3(0.02f, 0.06f, 0.045f);
				water.WaveHeight = 0.04f;
				water.WaveLength = 2.5f;
				water.Clarity = 2.0f;
				water.ShoreFoam = 0.1f;
				for (uint k = 1; ; k++)
				{
					Entity child = Entity.Create("Point");
					child.Parent = river;
					child.Translation = point;
					if (!m_Ground.TryGetRiverPoint((uint)Seed, i, k, out point))
						break;
				}
				m_Rivers.Add(river);
			}
		}

		// The nearest ground to the middle that is not level: lakes are dead flat.
		Vector3 DryStart()
		{
			for (float radius = 0.0f; radius < 3000.0f; radius += 40.0f)
			{
				for (int step = 0; step < 16; step++)
				{
					float x = Mathf.Cos(step * 0.3927f) * radius, z = Mathf.Sin(step * 0.3927f) * radius;
					float height = m_Ground.GetHeight(x, z);
					if (!Flooded(x, height, z) && Mathf.Abs(m_Ground.GetHeight(x + 8.0f, z) - height) > 0.3f && Mathf.Abs(m_Ground.GetHeight(x, z + 8.0f) - height) > 0.3f)
						return new Vector3(x, height, z);
				}
			}
			return Vector3.Zero;
		}

		void OnUpdate(float ts)
		{
			if (m_Menu)
			{
				UpdateMenu(ts);
				return;
			}
			if (Input.IsKeyPressed(KeyCode.Tab))
			{
				OpenMenu();
				return;
			}
			if (Input.IsKeyPressed(KeyCode.M))
				m_Map = !m_Map;
			// C visits the next cave.
			if (Input.IsKeyPressed(KeyCode.C) && m_Ground.TryGetCave((uint)Seed, (uint)(m_Cave % 6), out Vector3 mouth, out Vector3 into))
			{
				m_Position = mouth - into * 14.0f;
				m_Position.Y = m_Ground.GetHeight(m_Position.X, m_Position.Z);
				m_Yaw = Mathf.Atan2(-into.X, -into.Z);
				m_Cave++;
			}
			else if (Input.IsKeyPressed(KeyCode.C))
				m_Cave = 0;
			float turn = (Input.IsKeyDown(KeyCode.Left) ? 1.0f : 0.0f) - (Input.IsKeyDown(KeyCode.Right) ? 1.0f : 0.0f);
			if (m_Map)
				UpdateMap(ts, turn);
			else
				UpdateWalk(ts, turn);
			m_Info.GetComponent<UITextComponent>().Text = $"Seed {Seed}    Height {(int)m_Position.Y} m    Position {(int)m_Position.X}, {(int)m_Position.Z}";
		}

		void UpdateWalk(float ts, float turn)
		{
			m_Yaw += turn * TurnSpeed * ts;
			float look = (Input.IsKeyDown(KeyCode.Up) ? 1.0f : 0.0f) - (Input.IsKeyDown(KeyCode.Down) ? 1.0f : 0.0f);
			m_Pitch = Mathf.Clamp(m_Pitch + look * ts, -1.2f, 1.2f);

			float forward = (Input.IsKeyDown(KeyCode.W) ? 1.0f : 0.0f) - (Input.IsKeyDown(KeyCode.S) ? 1.0f : 0.0f);
			float side = (Input.IsKeyDown(KeyCode.D) ? 1.0f : 0.0f) - (Input.IsKeyDown(KeyCode.A) ? 1.0f : 0.0f);
			float speed = (Input.IsKeyDown(KeyCode.LeftShift) ? DriveSpeed : WalkSpeed) * ts;
			Vector3 ahead = new Vector3(-Mathf.Sin(m_Yaw), 0.0f, -Mathf.Cos(m_Yaw));
			Vector3 right = new Vector3(Mathf.Cos(m_Yaw), 0.0f, -Mathf.Sin(m_Yaw));
			Vector3 from = m_Position;
			m_Position += (ahead * forward + right * side) * speed;
			float edge = WorldSize * 0.5f - 20.0f;
			m_Position.X = Mathf.Clamp(m_Position.X, -edge, edge);
			m_Position.Z = Mathf.Clamp(m_Position.Z, -edge, edge);
			float ground = m_Ground.GetHeight(m_Position.X, m_Position.Z);
			// Walking in through a cave mouth keeps to its floor; walking over the hill above does not.
			if (m_Ground.TryGetCaveFloor(m_Position.X, m_Position.Z, out float floor) && m_Position.Y < floor + 4.0f)
				ground = floor;
			m_Position.Y = ground;

			float moved = new Vector2(m_Position.X - from.X, m_Position.Z - from.Z).Length();
			if (moved > 0.0f)
				LeaveTracks(moved, Input.IsKeyDown(KeyCode.LeftShift), right);
			if (Input.IsKeyPressed(KeyCode.E))
			{
				float x = m_Position.X + ahead.X * 2.5f, z = m_Position.Z + ahead.Z * 2.5f;
				if (m_Ground.CutTree(x, z))
				{
					m_Cuts.Add(x);
					m_Cuts.Add(z);
					Save();
				}
			}

			Translation = m_Position + new Vector3(0.0f, EyeHeight, 0.0f);
			Rotation = new Vector3(m_Pitch, m_Yaw, 0.0f);
		}

		// The camera circles a small stepped model of the world that stands far outside it.
		void UpdateMap(float ts, float turn)
		{
			m_MapYaw += turn * TurnSpeed * ts;
			Vector3 centre = m_Model.Entity.Translation;
			float x = centre.X + m_Position.X / WorldSize * MapSize;
			float z = centre.Z + m_Position.Z / WorldSize * MapSize;
			m_Marker.Translation = new Vector3(x, m_Model.GetHeight(x, z) + 4.0f, z);

			OrbitModel();
		}
	}
}
