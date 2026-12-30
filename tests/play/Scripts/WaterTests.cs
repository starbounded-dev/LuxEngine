// Water from C#: surface queries, properties and buoyancy, reported like the other Play checks.
using Lux;

namespace PlayTest
{
	public class WaterCheck : Entity
	{
		float m_Time;
		int m_Step;

		void OnUpdate(float ts)
		{
			m_Time += ts;
			var water = GetComponent<WaterComponent>();
			Entity box = FindEntityByName("Floater");
			if (m_Step == 0 && m_Time > 3.0f)
			{
				m_Step = 1;
				Vector3 at = Translation;
				bool over = WaterComponent.TryGetSurface(at, out float height, out Vector3 normal, out _);
				bool away = WaterComponent.TryGetSurface(at + new Vector3(50.0f, 0.0f, 0.0f), out _, out _, out _);
				Report.Result("WaterSurface", over && !away && System.Math.Abs(height - at.Y) < 0.01f && normal.Y > 0.99f, $"over {over}, away {away}, height {height}");
				Report.Result("WaterFloat", box.Translation.Y > at.Y - 0.5f, $"the box is at {box.Translation.Y}");

				water.WaveHeight = 0.5f;
				water.Buoyancy = false;
			}
			else if (m_Step == 1 && m_Time > 5.0f)
			{
				m_Step = 2;
				float lowest = float.MaxValue, highest = float.MinValue;
				for (int i = -4; i <= 4; i++)
				{
					WaterComponent.TryGetSurface(Translation + new Vector3(i, 0.0f, 0.0f), out float height, out _, out _);
					lowest = System.Math.Min(lowest, height);
					highest = System.Math.Max(highest, height);
				}
				Report.Result("WaterSet", water.WaveHeight == 0.5f && !water.Buoyancy && highest - lowest > 0.02f && box.Translation.Y < Translation.Y - 1.0f,
					$"waves {lowest} to {highest}, box at {box.Translation.Y}");
			}
		}
	}
}
