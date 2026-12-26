# SaveGame

`public class SaveGame`

One save slot: named values of any plain type (numbers, text, [`Vector3`](Vector3), your own classes, lists, `byte[]` blobs), kept in the player's user folder. Public fields and properties with a setter are saved. var save = SaveGame.Open("slot1"); save.Set("coins", 10); save.Write(); int coins = save.Get("coins", 0);

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Slot` | `string` | get | The slot's name. |
| `Slots` | `IReadOnlyList<string>` | get | The written slots, in name order. |

## Methods

```
public void Clear()
```

Removes every value.

```
public static void Delete(string slot)
```

Removes a slot and its backup.

```
public static bool Exists(string slot)
```

Whether the slot has been written.

```
public T? Get<T>(string key, T? fallback = null)
```

The value of a key, or the fallback when it is missing or of another type.

```
public bool Has(string key)
```

Whether the slot holds a value for the key.

```
public static SaveGame Open(string slot)
```

Loads a slot, or starts an empty one. A damaged file is read from the backup made by the previous [`SaveGame.Write`](SaveGame).

- `slot`: 1 to 64 letters, digits, spaces, '-' or '_'.

```
public bool Remove(string key)
```

Removes one value. False when the key was not there.

```
public void Set<T>(string key, T? value)
```

Stores a copy of the value; later changes to the object are not saved.

```
public bool Write()
```

Writes the slot to disk, keeping the previous file as a backup. False, with the previous save intact, when it could not be written.

[All types](index)
