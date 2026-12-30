// SPDX-License-Identifier: Apache-2.0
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

		const float WorldSize = 10000.0f;
		const float MapSize = 200.0f;

		TerrainComponent m_Ground;
		TerrainComponent m_Model;
		readonly Entity[] m_Lakes = new Entity[8];
		Entity m_Marker;
		Entity m_Info;
		Vector3 m_Position;
		float m_Yaw, m_Pitch, m_MapYaw;
		bool m_Map;
		int m_Cave;

		void OnCreate()
		{
			m_Ground = Entity.Find("Ground").GetComponent<TerrainComponent>();
			m_Model = Entity.Find("MapModel").GetComponent<TerrainComponent>();
			m_Marker = Entity.Find("MapMarker");
			m_Info = Entity.Find("InfoText");
			Build();
		}

		void Build()
		{
			m_Ground.Generate((uint)Seed, 2049, WorldSize);
			m_Model.Generate((uint)Seed, 257, MapSize, MapSize / WorldSize * 1.3f, 1.0f);
			// Scanned ground from Poly Haven (tools/samples/fetch_wilds_assets.py); plain colours without it.
			Texture(0, "forrest_ground_01", new Vector3(0.6f, 0.85f, 0.45f));
			Texture(1, "rock_face_03", new Vector3(0.8f, 0.85f, 0.95f));
			Texture(3, "snow_02", new Vector3(1.0f));
			FillLakes();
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
				water.WaveHeight = 0.25f;
				water.WaveLength = 12.0f;
				water.Clarity = 6.0f;
			}
		}

		void Texture(uint layer, string name, Vector3 tint)
			=> m_Ground.SetLayer(layer, $"Textures/{name}_diff.jpg", $"Textures/{name}_nor.jpg", tint);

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
			if (Input.IsKeyPressed(KeyCode.N))
			{
				Seed = Random.Range(0, 100000);
				Build();
			}

			float turn = (Input.IsKeyDown(KeyCode.Left) ? 1.0f : 0.0f) - (Input.IsKeyDown(KeyCode.Right) ? 1.0f : 0.0f);
			if (m_Map)
				UpdateMap(ts, turn);
			else
				UpdateWalk(ts, turn);
			m_Info.GetComponent<UITextComponent>().Text = $"Seed {Seed}    {(int)m_Position.X}, {(int)m_Position.Z}    height {(int)m_Position.Y} m";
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
			m_Position += (ahead * forward + right * side) * speed;
			float edge = WorldSize * 0.5f - 20.0f;
			m_Position.X = Mathf.Clamp(m_Position.X, -edge, edge);
			m_Position.Z = Mathf.Clamp(m_Position.Z, -edge, edge);
			float ground = m_Ground.GetHeight(m_Position.X, m_Position.Z);
			// Walking in through a cave mouth keeps to its floor; walking over the hill above does not.
			if (m_Ground.TryGetCaveFloor(m_Position.X, m_Position.Z, out float floor) && m_Position.Y < floor + 4.0f)
				ground = floor;
			m_Position.Y = ground;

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

			Vector3 behind = new Vector3(Mathf.Sin(m_MapYaw), 0.0f, Mathf.Cos(m_MapYaw));
			Translation = centre + behind * 190.0f + new Vector3(0.0f, 190.0f, 0.0f);
			Rotation = new Vector3(-0.74f, m_MapYaw, 0.0f);
		}
	}
}
