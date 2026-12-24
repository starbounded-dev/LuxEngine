# Materials in Node Canvas

The Node Canvas is the editor's shared place for node graphs, not only for materials. Today it opens materials (including
[material graphs](material-graphs), with maths, noise and texture nodes) and [animation graphs](../components/animation-graph).
Block scripting, more animation tools, and procedural 3D models and textures built from maths alone are planned and not
built yet. The rest of this page is about materials.

Open a [material](materials) by double-clicking it in the Content Browser or choosing **Edit** next to a material slot in Properties. Open **View → Node Canvas 2** and focus it before opening a second graph to compare two documents side by side.

## The window

- **Tabs** — each open material has a tab. A dot on the tab means unsaved changes. Closing a tab with unsaved changes asks whether to **Save** or **Discard**.
- **Preview** — the material on a shape under neutral lighting. Drag to orbit and scroll to zoom; pick the shape (**Sphere**, **Cube**, **Cylinder**, **Plane** or **Torus**) below it, and **Reset view** to go back.
- **Properties** — the material's settings, in collapsible sections.
- **Save** writes the material to disk; **Revert** goes back to the saved version. Each tab has its own **Undo** and **Redo** history. Use **Ctrl+Z** and **Ctrl+Shift+Z** while Node Canvas is focused. A slider drag counts as one edit.

The action bar keeps secondary commands in the **…** menu as space shrinks. **Ctrl+S** saves the active
material while this panel is focused. A failed save keeps the material dirty and shows a reason;
retry after fixing the destination. The close prompt remains open when Save fails, and **Cancel**
returns to editing. Revert also restores a removed graph and can be undone.

**Preview** toggles the preview column at wide widths. Drag its divider to change the proportion;
activate the focused divider with Enter, then use Left/Right. In narrow panels, Preview becomes a separate
page; **Properties** or **Graph** returns to editing at full width. These choices are view state
in the current layout. Node Canvas restores the open tabs and their pan, zoom, and selection when you
reopen the project. Switching workspaces keeps open documents and unsaved edits. Hover a tab for its
asset path, or use the tab-list arrow to reach additional documents.

Changes show at once in the Scene View and the Game View, in every scene that uses the material, even before you save.

## Material instances

An instance is a material that follows another one, its **parent**, except for the values it sets itself. Make one with **More → Create Instance** in Node Canvas or in a material's right-click menu in the Content Browser, or pick a **Parent** in the **Instance** section of any material.

- Change a value in the instance and it becomes the instance's own: it is listed under **Set by this material**, and changes to the parent no longer touch it. **Reset** next to it takes the parent's value again; **Reset All to Parent** does that for every value.
- Change the parent and every instance follows at once, apart from the values the instances set themselves. Instances of instances follow too.
- Clear the **Parent** to make the instance a plain material with its current values. If the parent is deleted, its instances keep the values they had.
- An instance is always opaque or transparent as it was made; that is not inherited.

## Sections

| Section | Settings |
|---|---|
| **Instance** | **Parent**, and the values this material sets itself (see above). |
| **Surface** | **Base Color**, **Metallic**, **Roughness**, **Specular**; **Alpha Mode** and **Alpha Cutoff** for opaque materials, **Opacity** for transparent ones. |
| **Emission** | **Emissive Color**, **Intensity** (0 turns emission off) and an **Emissive Map**. |
| **Refraction** | Transparent materials only. **Transmission** is how much light passes through and bends (keep **Opacity** at 1 for clear glass), **IOR** how strongly it bends (1.33 water, 1.5 glass), **Thickness** how far light travels inside (0 for a thin sheet), and **Attenuation Color** and **Distance** for tinted glass. |
| **Translucency** | Opaque materials only. **Transmission** lets light through to the far side, like a leaf lit from behind, tinted by **Transmission Color** and masked by a **Transmission Map**. |
| **Advanced Shading** | Extra layers, each off until you set it. **Clearcoat** is a clear varnish on top (car paint, lacquer), with its own **Clearcoat Roughness**. **Sheen Color** is the soft glow of fibres at grazing angles (velvet, cloth), with **Sheen Roughness**. **Subsurface Color** is light scattered inside the material (wax, skin, jade); **Subsurface Thickness** 0 lets the most light through, 1 none. **Anisotropy** stretches highlights along the surface (brushed metal), across it when negative; **Anisotropy Rotation** turns the direction, which follows the mesh's tangents. Area lights do not show these layers. |
| **Texture Maps** | The texture slots, **Normal Strength** (0 flattens the normal map), the channel each packed map is read from, **Occlusion Strength**, and **Bump Height** for the height map in metres. |
| **UV** | **Mapping**: **UV** follows the mesh's texture coordinates; **Triplanar (World)** and **Triplanar (Object)** project the maps from the three axes, so they never stretch and need no UVs (world stays put as the object moves; object moves with it). **Tiling**, **Offset** and **Rotation** (degrees) apply to every map; with triplanar, tiling is repeats per unit. **Blend Sharpness** sets how hard the seams between projections are. |
| **Detail** | Finer maps for close-up detail, on the mesh's UVs at their own **Detail Tiling**: **Detail Albedo** (mid grey changes nothing), **Detail Normal** with its strength, and a **Detail Mask** whose red channel says where they show. |
| **Rendering** | **Cast Shadows**, and **Two Sided** for single-sheet geometry such as leaves and cloth. |
| **Acoustics** | **Acoustic Material**: what surfaces with this material sound like. **None** leaves each collider's own setting. |

Settings with help text show it when you hover their name.
