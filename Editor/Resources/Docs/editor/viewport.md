# Scene View and Camera

The Scene View shows the scene through the **editor camera**, which is not part of your game. It keeps showing the editor camera while you play; the Game View shows what the player sees.

## Moving the camera

The camera moves only while the mouse is over the Scene View.

| Input | Action |
|---|---|
| Hold **right mouse button** + **W A S D** | Fly forward, left, back, right |
| Hold **right mouse button** + **Q / E** | Fly down / up |
| Hold **right mouse button** + move the mouse | Look around |
| **Right mouse button** + scroll | Change the flying speed |
| **Shift** / **Ctrl** while flying | Faster / slower |
| **Alt** + left / middle / right drag | Orbit / pan / dolly |
| Scroll | Zoom |

When a drag reaches the edge of the screen, the pointer comes back in on the opposite side and the drag continues.

## Selecting

Click an object to select it; it is selected in the Scene Hierarchy as well. Dragging a mesh from the Content Browser into the Scene View creates an entity with a [Static Mesh](../components/static-mesh). Dropping a scene opens it.

## Gizmos

With several objects selected, the gizmo sits on the first one and the others follow it.

| Key | Gizmo |
|---|---|
| **Q** | None |
| **W** | Move |
| **E** | Rotate |
| **R** | Scale |

The same tools are buttons at the left of the Scene View's toolbar; the first one is **Select**, with
no gizmo. A Scene View too narrow for them leaves only the keys.

Hold **Ctrl** while dragging a gizmo to snap: half a unit when moving, 45 degrees when rotating. The
**magnet** button keeps snapping on, and the sliders button at the right of the toolbar opens the settings
that change the steps.

The menus beside it switch between the **3D** and **2D** views, draw the selection **Lit** or as a wireframe, show
the physics **colliders**, and render the scene as **Raster** or **Path Traced**. The last button hides the panels
around the Scene View, and brings them back.
