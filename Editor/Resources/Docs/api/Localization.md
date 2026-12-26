# Localization

`public static class Localization`

The game's language and the text of its string tables (.lstrings). UI and world text that is a key is translated by itself; use this for text a script builds. Call only from the main thread.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Language` | `string` | get, set | The game's language code, such as `en` or `fr-CA`. It starts as the project's and also sets the dialogue language. It is not saved: set it again when the game starts. |
| `Languages` | `string[]` | get | Every language the project's string tables have. |

## Methods

```
public static string Get(string key)
```

The text of a key in the current language.

- `key`: The key in a string table.

Returns: The translation, or the key itself when no table has it.

```
public static string Get(string key, object[] args)
```

A translation with values put in its `{0}` placeholders.

- `key`: The key in a string table.
- `args`: The values, in placeholder order.

[All types](index)
