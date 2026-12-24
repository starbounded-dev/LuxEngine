// SPDX-License-Identifier: Apache-2.0
using Lux;

namespace SoundTour
{
	// Moves two sounds around the camera, which is what hears them: the scene has no Audio Listener. Each stop of the tour shows one thing
	// 3D sound does. Keys 1 to 5 pick a stop, Space goes to the next, Q and E turn the camera, H switches headphone placement.
	public class Tour : Entity
	{
		const int StopCount = 5;
		const float StopSeconds = 12.0f;
		static readonly string[] s_Titles =
		{
			"1. Around you\nListen for left and right, and with headphones for behind",
			"2. Over and under you\nHeadphones only: speakers cannot place a sound above or below",
			"3. Near and far\nIt fades with distance, down to its range",
			"4. A speaker that turns\nIts cone is loud in front and quiet behind",
			"5. Passing by\nThe pitch drops as it goes past: the Doppler effect",
		};

		Entity m_Camera, m_Bell, m_Car;
		AudioSourceComponent m_BellSource, m_CarSource;
		UITextComponent m_Title, m_Where;
		int m_Stop;
		float m_Time, m_Yaw;

		// The sample plays itself when LUX_SAMPLE_AUTOPLAY=1 is set (the sample tests do).
		bool m_Autoplay, m_Reported;
		string m_Problem;

		void OnCreate()
		{
			m_Autoplay = System.Environment.GetEnvironmentVariable("LUX_SAMPLE_AUTOPLAY") == "1";
			m_Camera = Entity.Find("Camera");
			m_Bell = Entity.Find("Bell");
			m_Car = Entity.Find("Car");
			m_BellSource = m_Bell.GetComponent<AudioSourceComponent>();
			m_CarSource = m_Car.GetComponent<AudioSourceComponent>();
			m_Title = Entity.Find("TitleText").GetComponent<UITextComponent>();
			m_Where = Entity.Find("WhereText").GetComponent<UITextComponent>();
			if (m_Autoplay)
				CheckSettings();
			GoTo(0);
		}

		void OnUpdate(float ts)
		{
			for (int i = 0; i < StopCount; i++)
				if (Input.IsKeyPressed((KeyCode)((int)KeyCode.D1 + i)))
					GoTo(i);
			if (Input.IsKeyPressed(KeyCode.Space))
				GoTo((m_Stop + 1) % StopCount);
			if (Input.IsKeyPressed(KeyCode.H))
				Accessibility.Headphones = !Accessibility.Headphones;
			m_Yaw += ((Input.IsKeyDown(KeyCode.Q) ? 1.5f : 0.0f) - (Input.IsKeyDown(KeyCode.E) ? 1.5f : 0.0f)) * ts;
			m_Camera.Rotation = new Vector3(0.0f, m_Yaw, 0.0f);

			m_Time += ts;
			Move();
			Entity heard = m_Stop == 4 ? m_Car : m_Bell;
			m_Where.Text = $"{Describe(heard.Translation - m_Camera.Translation)}\nHeadphones: {(Accessibility.Headphones ? "on" : "off")}";

			if (m_Time > (m_Autoplay ? 1.5f : StopSeconds))
			{
				if (m_Autoplay)
					Check((m_Stop == 4 ? m_CarSource : m_BellSource).IsPlaying, $"stop {m_Stop + 1} is silent");
				if (m_Autoplay && m_Stop == StopCount - 1)
					Report();
				else
					GoTo((m_Stop + 1) % StopCount);
			}
		}

		void GoTo(int stop)
		{
			m_Stop = stop;
			m_Time = 0.0f;
			m_Title.Text = s_Titles[stop];
			m_Bell.Rotation = new Vector3(0.0f, 0.0f, 0.0f);

			// A script can change any 3D setting; the others stay what the Sound says.
			m_BellSource.OverrideSpatial = false;
			if (stop == 3)
			{
				m_BellSource.ConeInnerAngle = 60.0f;
				m_BellSource.ConeOuterAngle = 200.0f;
				m_BellSource.ConeOuterVolume = 0.1f;
			}
			Move();
			if (stop == 4)
			{
				m_BellSource.Stop();
				m_CarSource.Restart();
			}
			else
			{
				m_CarSource.Stop();
				if (!m_BellSource.IsPlaying)
					m_BellSource.Play();
			}
		}

		void Move()
		{
			Vector3 ear = m_Camera.Translation;
			float turn = m_Time * Mathf.PI * 2.0f / 6.0f; // once around in six seconds
			switch (m_Stop)
			{
				case 0: m_Bell.Translation = ear + new Vector3(Mathf.Sin(turn), 0.0f, -Mathf.Cos(turn)) * 3.0f; break;
				case 1: m_Bell.Translation = ear + new Vector3(0.0f, Mathf.Sin(turn), -Mathf.Cos(turn)) * 3.0f; break;
				case 2: m_Bell.Translation = ear + new Vector3(0.0f, 0.0f, -(2.0f + 14.0f * (1.0f - Mathf.Cos(turn)))); break;
				case 3:
					m_Bell.Translation = ear + new Vector3(0.0f, 0.0f, -3.0f);
					m_Bell.Rotation = new Vector3(0.0f, turn, 0.0f);
					break;
				case 4:
					// Back and forth past the camera at 25 m/s, at least five metres away.
					float along = m_Time * 25.0f % 200.0f;
					m_Car.Translation = new Vector3(along < 100.0f ? along - 50.0f : 150.0f - along, 0.6f, -5.0f);
					break;
			}
			if (m_Stop != 4)
				m_Car.Translation = new Vector3(-50.0f, 0.6f, -5.0f);
		}

		string Describe(Vector3 offset)
		{
			float distance = offset.Length();
			float right = offset.X * Mathf.Cos(m_Yaw) - offset.Z * Mathf.Sin(m_Yaw);
			float ahead = -offset.X * Mathf.Sin(m_Yaw) - offset.Z * Mathf.Cos(m_Yaw);
			string where = "";
			if (Mathf.Abs(ahead) > distance * 0.4f)
				where += ahead > 0.0f ? "in front " : "behind ";
			if (Mathf.Abs(right) > distance * 0.4f)
				where += right > 0.0f ? "right " : "left ";
			if (Mathf.Abs(offset.Y) > distance * 0.4f)
				where += offset.Y > 0.0f ? "above " : "below ";
			return $"{where}{distance:F0} m";
		}

		// What the scene and the Sounds were saved with must be what plays, in the editor and in an exported game.
		void CheckSettings()
		{
			Check(m_BellSource.Is3D && !m_BellSource.OverrideSpatial, "the bell is not 3D from its Sound");
			Check(Near(m_BellSource.MinDistance, 2.0f) && Near(m_BellSource.MaxDistance, 30.0f), "the bell's range is not its Sound's");
			Check(m_CarSource.OverrideSpatial && Near(m_CarSource.Doppler, 1.0f) && Near(m_CarSource.MinDistance, 5.0f), "the car's own 3D settings are gone");
			m_BellSource.Doppler = 0.5f;
			Check(m_BellSource.OverrideSpatial && Near(m_BellSource.Doppler, 0.5f) && Near(m_BellSource.MaxDistance, 30.0f), "a script cannot change one 3D setting");
			m_BellSource.OverrideSpatial = false;
			Check(Near(m_BellSource.Doppler, 0.0f), "the bell did not go back to its Sound's settings");
			Accessibility.Headphones = true;
			Check(Accessibility.Headphones, "headphone placement did not switch on");
		}

		static bool Near(float a, float b) => Mathf.Abs(a - b) < 0.001f;

		void Check(bool condition, string problem)
		{
			if (!condition && m_Problem == null)
				m_Problem = problem;
		}

		void Report()
		{
			if (m_Reported)
				return;
			m_Reported = true;
			if (m_Problem == null)
				Log.Info($"SAMPLE COMPLETE SoundTour stops={StopCount}/{StopCount}");
			else
				Log.Error($"SAMPLE FAILED SoundTour: {m_Problem}");
			Application.Quit();
		}
	}
}
