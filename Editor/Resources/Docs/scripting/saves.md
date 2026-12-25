# Save Games

`SaveGame` keeps named values in slots in the player's user folder. It works the same in the editor and in an exported game.

```
var save = SaveGame.Open("slot1");       // loads the slot, or starts an empty one
save.Set("coins", 10);
save.Set("checkpoint", Translation);     // numbers, text, vectors, lists, your own classes, byte[]
save.Write();

int coins = save.Get("coins", 0);        // the second argument is used when the value is missing
```

`Set` copies the value, and nothing reaches the disk until `Write`. Public fields and properties with a setter are saved.

| Call | Does |
|---|---|
| `SaveGame.Slots` | the written slots, for a load menu |
| `SaveGame.Exists("slot1")` / `SaveGame.Delete("slot1")` | checks or removes a slot |
| `save.Has("coins")`, `save.Remove("coins")`, `save.Clear()` | works with single values |

A slot name is 1 to 64 letters, digits, spaces, `-` or `_`.

`Write` keeps the previous file as a backup, which `Open` reads if the newest one is damaged. When neither can be read, `Open` throws `InvalidDataException` and leaves both files alone, so catch it where you offer to start over.

Files are in the Lux user folder, under `Saves/<project name>`: `%APPDATA%\LuxEngine` on Windows, `~/.local/share/LuxEngine` on Linux. Renaming the project starts a new folder.
