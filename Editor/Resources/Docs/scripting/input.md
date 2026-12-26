# Input

The static `Input` class reads the keyboard, mouse and gamepads. Use it from `OnUpdate` in a [C# script](csharp-scripts). For anything the player should be able to rebind, use input actions.

## Input actions

An action is a name, such as `Jump` or `MoveX`, with the inputs that drive it. Add them in **Project Settings > Input**: **+** on an action picks an input from the list, or **Press an input** takes the next key, mouse button, gamepad button or stick you push. Click a binding to remove it or flip its direction.

A binding reads as `Key:Space`, `Mouse:Left`, `Button:South` or `Axis:LeftX`. A leading `-` pushes the action the negative way, so `MoveX` can be `Key:D`, `-Key:A` and `Axis:LeftX`.

```
void OnUpdate(float ts)
{
	float x = InputActions.GetValue("MoveX");      // -1 to 1
	if (InputActions.WasPressed("Jump"))           // IsDown and WasReleased too
		Jump();
}
```

While a screen is listening, and until the input it returned is let go, menus ignore the mouse, keys and gamepad. A rebind screen listens with `InputActions.Capture()` every frame until it returns a binding, then applies it:

```
string binding = InputActions.Capture();
if (binding != null)
{
	m_Listening = false;
	if (binding != "Key:Escape")
	{
		InputActions.Rebind("Jump", binding);
		InputActions.Save();
	}
}
```

`Rebind` replaces all of an action's bindings for this player, and `ResetBindings` gives the project's back. `Save` keeps rebinds in the player's user folder, which the exported game loads at start. In the editor they last until Play stops.

## Keyboard and mouse

| Call | True when |
|---|---|
| `Input.IsKeyPressed(KeyCode.Space)` | the key went down this frame |
| `Input.IsKeyDown(KeyCode.W)` | the key is down |
| `Input.IsKeyHeld(KeyCode.W)` | the key is down and was down last frame too |
| `Input.IsKeyReleased(KeyCode.W)` | the key went up this frame |
| `Input.IsMouseButtonPressed(MouseButton.Left)` | likewise for mouse buttons (`Down`, `Held`, `Released` too) |

`Input.MousePosition` (and `MouseX`, `MouseY`) give the cursor position. `Input.SetCursorMode(CursorMode.Locked)` hides and locks the cursor for mouse-look; `CursorMode.Normal` gives it back.

```
void OnUpdate(float ts)
{
	Vector3 move = Vector3.Zero;
	if (Input.IsKeyDown(KeyCode.W)) move.Z -= 1.0f;
	if (Input.IsKeyDown(KeyCode.S)) move.Z += 1.0f;
	if (Input.IsKeyDown(KeyCode.A)) move.X -= 1.0f;
	if (Input.IsKeyDown(KeyCode.D)) move.X += 1.0f;
	Translation += move * (5.0f * ts);
}
```

`Input.MouseScroll` is how far the wheel turned this frame and `Input.MouseDelta` how far the cursor moved, which is what mouse look needs with a captured cursor. `Input.ViewMousePosition` is the mouse inside the game view, the position to give `CameraComponent.ScreenPointToRay`; `Input.MousePosition` is relative to the whole window.

## Gamepads

Gamepads use a standard layout, whatever the brand. Face buttons are named by position: `South` is A on Xbox and Cross on PlayStation, `East` is B / Circle, `West` is X / Square, `North` is Y / Triangle. Each call takes an optional gamepad number; leave it out to use the first connected gamepad.

| Call | Gives |
|---|---|
| `Input.IsGamepadConnected()` | whether a gamepad is connected |
| `Input.IsGamepadButtonPressed(GamepadButton.South)` | a button went down this frame (`Down`, `Released` too) |
| `Input.GetGamepadAxis(GamepadAxis.LeftX)` | a stick or trigger value; sticks are -1 to 1 (pushing a stick forward gives a negative Y), triggers 0 to 1 |
| `Input.GetGamepadLeftStick()` | the left stick as a `Vector2` |
| `Input.GetGamepadType()` | Xbox, PlayStation, Nintendo or Unknown, for showing the right button prompts |
| `Input.RumbleGamepad(low, high, seconds)` | vibration on gamepads that support it |

`Input.GamepadConnected` and `Input.GamepadDisconnected` are events raised when a gamepad is plugged in or removed during play.
