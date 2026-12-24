# TextComponent

`public class TextComponent : Component`

Draws text in the world with an MSDF font.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Color` | `Vector4` | get, set | Color (RGBA, 0 to 1). |
| `DropShadow` | `bool` | get, set | Whether a shadow is drawn behind the text. |
| `Kerning` | `float` | get, set | Extra space between characters. |
| `LineSpacing` | `float` | get, set | Extra space between lines. |
| `MaxWidth` | `float` | get, set | Width at which lines wrap. |
| `ScreenSpace` | `bool` | get, set | Whether the text is drawn on the screen instead of in the world. |
| `ShadowColor` | `Color` | get, set | The color of that shadow. |
| `ShadowDistance` | `float` | get, set | How far that shadow is from the text. |
| `Text` | `string` | get, set | The text; `\n` starts a new line. |

[All types](index)
