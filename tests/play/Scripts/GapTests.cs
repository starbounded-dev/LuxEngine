// Collider Enabled flags, switched-off bodies, negative scale and native scripts, reported like the other Play checks.
using Lux;

namespace PlayTest
{
	public class GapCheck : Entity
	{
		float m_Time;
		bool m_SwitchedOff;

		void OnUpdate(float ts)
		{
			m_Time += ts;
			// Let the balls land, then pull the floor from under the one resting on SwitchBox.
			if (!m_SwitchedOff && m_Time > 2.0f)
			{
				m_SwitchedOff = true;
				float rested = Height("SwitchBall");
				Report.Result("NativeScript", System.Math.Abs(FindEntityByName("Spinner").Rotation.Y) > 0.5f, "the Spinner did not turn");
				Report.Result("NegativeScale", Rests("NegBoxBall") && Rests("NegMeshBall"), $"box {Height("NegBoxBall")}, mesh {Height("NegMeshBall")}");
				Report.Result("ColliderDisabled", Height("OffBoxBall") < -1.0f, $"the ball over a disabled collider is at {Height("OffBoxBall")}");
				if (rested < 0.5f)
					Report.Result("SwitchedOffBody", false, $"the ball did not rest first: {rested}");
				FindEntityByName("SwitchBox").Active = false;
			}
			if (m_SwitchedOff && m_Time > 3.5f)
				Report.Result("SwitchedOffBody", Height("SwitchBall") < -1.0f, $"the ball stayed at {Height("SwitchBall")} after its floor was switched off");
		}

		float Height(string name) => FindEntityByName(name).Translation.Y;
		// Half a unit of box above the origin plus a quarter of ball.
		bool Rests(string name) => System.Math.Abs(Height(name) - 0.75f) < 0.1f;
	}
}
