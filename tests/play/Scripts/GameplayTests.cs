// Checks for tests/play/run_play.py: camera rays, world transforms and duplicates, 3D body settings, 2D colliders and
// joints, and scene and UI settings. Same rules as PlayTests.cs: one PASS or FAIL line per check, counted in steps.
using System;
using Lux;

namespace PlayTest
{
	public class CameraRayCheck : Entity
	{
		int m_Frames;

		void OnUpdate(float ts)
		{
			if (++m_Frames != 5)
				return;
			var camera = GetComponent<CameraComponent>();
			Vector2 size = new Vector2(Application.Width, Application.Height);
			Ray middle = camera.ScreenPointToRay(size * 0.5f);
			Ray topRight = camera.ScreenPointToRay(new Vector2(size.X * 0.75f, size.Y * 0.25f));
			Vector3 ahead = topRight.GetPoint(5.0f);
			bool back = camera.WorldToScreenPoint(ahead, out Vector2 screen);
			bool behind = camera.WorldToScreenPoint(Translation + new Vector3(0, 0, 5), out _);
			bool ok = Report.Distance(middle.Direction, new Vector3(0, 0, -1)) < 1e-3f
				&& topRight.Direction.X > 0.05f && topRight.Direction.Y > 0.05f
				&& Report.Distance(middle.Origin, Translation) < 1e-3f
				&& back && (screen - new Vector2(size.X * 0.75f, size.Y * 0.25f)).Length() < 1.0f && !behind;
			camera.Primary = true;
			ok &= CameraComponent.Main?.Entity.ID == ID;
			camera.Primary = false;
			Report.Result("CameraRays", ok, $"middle {Report.V(middle.Direction)} from {Report.V(middle.Origin)}, corner {Report.V(topRight.Direction)}, back {back} {screen.X:F1},{screen.Y:F1} of {size.X}x{size.Y}, behind {behind}");
		}
	}

	public class DuplicateTarget : Entity
	{
		public static int Created { get; private set; }
		void OnCreate() => Created++;
	}

	public class DuplicateCheck : Entity
	{
		int m_Steps;
		Entity m_Copy;
		float m_StartY;

		void OnFixedUpdate(float dt)
		{
			Entity source = Find("DupSource");
			if (++m_Steps == 2)
			{
				m_Copy = source.Duplicate();
				m_StartY = m_Copy.Translation.Y;
			}
			if (m_Steps != 30)
				return;
			bool ok = m_Copy != null && m_Copy.ID != source.ID && DuplicateTarget.Created == 2 && m_Copy.Translation.Y < m_StartY;
			Report.Result("Duplicate", ok, $"created {DuplicateTarget.Created}, copy y {m_Copy?.Translation.Y} from {m_StartY}");

			// World setters through a turned, offset parent.
			Entity parent = Create("Holder"), child = Create("Held");
			parent.Translation = new Vector3(3, 0, 0);
			parent.Rotation = new Vector3(0, 1.0f, 0);
			child.Parent = parent;
			child.WorldTranslation = new Vector3(1, 2, 3);
			child.LookAt(new Vector3(1, 2, -7));
			bool world = Report.Distance(child.WorldTranslation, new Vector3(1, 2, 3)) < 1e-3f
				&& Report.Distance(child.Forward, new Vector3(0, 0, -1)) < 1e-3f;
			Report.Result("WorldTransform", world, $"at {Report.V(child.WorldTranslation)} facing {Report.V(child.Forward)}");
			parent.Destroy();
		}
	}

	public class BodySettingsCheck : Entity
	{
		int m_Steps;
		float m_Y;

		void OnFixedUpdate(float dt)
		{
			var body = GetComponent<RigidBodyComponent>();
			if (++m_Steps == 2)
			{
				body.UseGravity = false;
				body.LinearVelocity = Vector3.Zero;
				body.LinearDrag = 0.5f;
				body.LockedAxes = LockedAxes.Rotation;
				body.MaxLinearVelocity = 20.0f;
				GetComponent<BoxColliderComponent>().Friction = 0.25f;
				m_Y = Translation.Y;
			}
			if (m_Steps != 30)
				return;
			bool ok = !body.UseGravity && Math.Abs(Translation.Y - m_Y) < 0.05f && body.LinearDrag == 0.5f
				&& body.LockedAxes == LockedAxes.Rotation && body.MaxLinearVelocity == 20.0f
				&& body.BodyType == RigidBodyType.Dynamic && GetComponent<BoxColliderComponent>().Friction == 0.25f;
			body.BodyType = RigidBodyType.Kinematic;
			ok &= body.BodyType == RigidBodyType.Kinematic;

			Vector3 gravity = Physics.Gravity;
			Physics.Gravity = new Vector3(0, -5, 0);
			ok &= Physics.Gravity.Y == -5.0f && gravity.Y < -9.0f;
			Physics.Gravity = gravity;
			Report.Result("BodySettings", ok, $"y {Translation.Y} from {m_Y}, drag {body.LinearDrag}, axes {body.LockedAxes}, gravity {gravity.Y}");
		}
	}

	public class Shapes2DCheck : Entity
	{
		int m_Steps;

		void OnFixedUpdate(float dt)
		{
			m_Steps++;
			var polygon = GetComponent<PolygonCollider2DComponent>();
			Vector2 probe = new Vector2(Translation.X + 2.0f, Translation.Y);
			var joint = Find("Motor2D").GetComponent<Joint2DComponent>();
			if (m_Steps == 2)
			{
				bool before = Array.Exists(Physics2D.OverlapPoint(probe), e => e.ID == ID);
				polygon.Points = new[] { new Vector2(-3, -1), new Vector2(3, -1), new Vector2(0, 2) };
				bool after = Array.Exists(Physics2D.OverlapPoint(probe), e => e.ID == ID);
				Report.Result("Shapes2D", !before && after && polygon.Points.Length == 3, $"inside before {before}, after {after}");
				joint.MotorSpeed = 90.0f;
				joint.MotorEnabled = true;
			}
			if (m_Steps != 30)
				return;
			float speed = Find("Motor2D").GetComponent<RigidBody2DComponent>().AngularVelocity;
			Report.Result("JointMotor", Math.Abs(Math.Abs(speed) - 1.5708f) < 0.2f, $"turns at {speed} rad/s");
		}
	}

	public class SettingsCheck : Entity
	{
		int m_Frames;

		void OnUpdate(float ts)
		{
			if (++m_Frames != 3)
				return;
			float saturation = PostProcess.Saturation;
			PostProcess.Saturation = 0.5f;
			Fog.Color = new Color(1, 0, 0);
			bool scene = PostProcess.Saturation == 0.5f && Fog.Color.R == 1.0f && !Fog.Enabled;
			PostProcess.Saturation = saturation;

			Entity ui = Create("SettingsUI");
			var canvas = ui.AddComponent<UICanvasComponent>();
			canvas.SortOrder = 4;
			var text = ui.AddComponent<UITextComponent>();
			text.HorizontalAlignment = HorizontalAlignment.Right;
			var edge = ui.AddComponent<EdgeCollider2DComponent>();
			bool rejected = false;
			try { edge.Points = new[] { Vector2.Zero }; }
			catch (ArgumentException) { rejected = true; }
			var area = ui.AddComponent<SpotLightComponent>();
			area.Falloff = 2.0f;
			bool components = canvas.SortOrder == 4 && text.HorizontalAlignment == HorizontalAlignment.Right && rejected
				&& area.Falloff == 2.0f && ui.GetComponentInChildren<SpotLightComponent>() != null
				&& Input.MouseScroll == Vector2.Zero;
			ui.Destroy();
			Report.Result("GameplaySettings", scene && components, $"scene {scene}, components {components}");
		}
	}
}
