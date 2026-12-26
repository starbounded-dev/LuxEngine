# InputActions

`public static class InputActions`

The game's named inputs, edited in Project Settings > Input, such as "Jump" or "MoveX". Game code asks for the action, not the key, so players can rebind it. A binding is a text: `Key:Space`, `Mouse:Left`, `Button:South` or `Axis:LeftX`, with the names of [`KeyCode`](KeyCode), [`MouseButton`](MouseButton), [`GamepadButton`](GamepadButton) and [`GamepadAxis`](GamepadAxis). A leading `-` makes it push the action the negative way, so "MoveX" can be `Key:D`, `-Key:A` and `Axis:LeftX`.

## Methods

```
public static string? Capture()
```

For a "press a key" screen: call every frame while waiting. Returns the input that was just pressed, or null. Inputs already held when the waiting starts are ignored until let go, and game UI navigation does nothing meanwhile. Escape is returned like any key, so treat `Key:Escape` as cancel.

```
public static IReadOnlyList<string> GetBindings(string action)
```

The action's bindings: the player's if they rebound it, else the project's.

```
public static float GetValue(string action)
```

The action's value, from -1 to 1. A key or button gives 0 or 1. 0 for an unknown action.

```
public static bool IsDown(string action)
```

Whether the action is at least half pushed, either way.

```
public static void Rebind(string action, string[] bindings)
```

Rebinds the action for this player, replacing all its bindings; none unbinds it. [`InputActions.Save`](InputActions) keeps it.

```
public static void ResetBindings(string action)
```

Gives the action its project bindings back.

```
public static bool Save()
```

Keeps the player's rebinds for the next launch, in their user folder. In the editor they last until Play stops. False when the file could not be written.

```
public static bool WasPressed(string action)
```

Whether the action went down this frame.

```
public static bool WasReleased(string action)
```

Whether the action was let go this frame.

[All types](index)
