# Tool Shelf

The column of buttons on the left of the Scene View holds every editing tool. One tool is active at a time: it owns
the left mouse button in the scene, and its settings appear beside the shelf. Hover a button to see its name, its
key and what it does.

## Tools

| Tool | Key | In the Scene View |
|---|---|---|
| **Select** | Q | Click an object to select it. |
| **Move** | W | Drag the arrows. |
| **Rotate** | E | Drag the rings. |
| **Scale** | R | Drag the handles. |
| **Snap** | | Snaps moves, turns and sizes to steps. Holding **Ctrl** does the same. |
| **Sculpt Terrain** | T | Drag to raise, lower, smooth or flatten. **Shift** swaps raise and lower. |
| **Paint Terrain** | Y | Drag to paint one of the terrain's layers. |
| **Grass and Meshes** | G | Drag to paint grass or any mesh. **Shift** erases. |
| **River** | V | Click along the river's course. It flows towards the last click. |
| **Mist** | M | Click to place a patch of mist. |
| **Tiles** | L | Paint the selected tilemap. Opens the Tile Palette. |
| **2D Collider** | C | Drag the handles of the selected 2D collider. **Shift+click** removes a point. |
| **Sky and Weather** | | Opens the [Environment panel](../components/environment). Your current tool stays. |

## While you work

- **`[`** and **`]`** make the brush smaller and larger.
- **Alt**, the right button and the middle button still move the camera while a brush is active.
- A drag or click that sculpts or paints is one undo step (**Ctrl+Z**).
- Start with the radius. **Advanced** under the grass brush holds size variation and the random seed.
- The command palette (**Ctrl+Shift+P**) lists every tool.

## Scene Focus

**F11**, or the frame button at the right of the Scene View toolbar, puts the other panels away and leaves the scene
with one column of hierarchy, properties, environment and assets. Press it again to go back. It is also
**Scene Focus** under View > Workspaces and on the far-left bar, next to the other presets (see [The Editor at a Glance](interface)).

## Changing the keys

Open Application Settings and pick another key for any tool. See [Keyboard Shortcuts](shortcuts).

## When a tool does nothing

- Sculpt and Paint Terrain need a selected terrain. A scene with one terrain selects it for you.
- Tiles needs a selected entity with a Tilemap.
- 2D Collider needs a selected entity with a 2D collider.
- The brushes work while the scene is stopped. Select, Move, Rotate and Scale also work during Play.

See also: [Terrain](../components/terrain), [2D](../components/2d), [Scene View and Camera](viewport).
