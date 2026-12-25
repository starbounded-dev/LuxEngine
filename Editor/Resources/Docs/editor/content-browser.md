# Content Browser and Assets

The Content Browser shows the project's `Assets` folder. Everything a scene uses is an **asset**: meshes, textures, materials, scenes, prefabs, fonts and audio settings. Renaming or moving a file or folder in the Content Browser updates every scene, prefab, material and project setting that refers to it. Move files inside the editor rather than in your file explorer.

**New** stays at the front of the toolbar. Navigation, filters, grid/list view, sorting and view
options move into the **…** menu when space is limited. The type filter can show only meshes,
materials, textures, scripts, scenes, prefabs or audio. **Ctrl+F** focuses the search, which filters as
you type. The location button shows the current path; hover for the full path or click to choose
a parent folder. **Alt+Left/Right** goes back to a parent folder and forward again.

**Folders** shows or hides the resizable folder pane. Narrow panels replace it with **Browse
folders** in the toolbar or **…** menu, preserving your preferred pane width for when there is
room again. This choice belongs to the workspace. The footer remains below the item list and
shows the visible item count or selected asset details; hover clipped text to read it fully.
Thumbnail size remains available in View options when the footer slider cannot fit.

## Bringing in files

Right-click empty space and choose **Import** to copy a file into the current folder (a mesh brings the textures it uses along), or copy files into the project's `Assets` folder yourself and choose **Refresh**.

- **Meshes:** glTF (`.gltf`, `.glb`), FBX and OBJ. Each mesh file becomes a mesh source, and its materials and textures are imported next to it. When several objects in the file share one mesh, every one of them appears.
- **Textures:** PNG and JPEG images.
- **Environment maps:** HDR (`.hdr`) images, used by a [Sky Light](../components/lights).

Distant objects automatically draw simpler versions of their meshes (levels of detail), built when the mesh loads. You do not need to make them yourself.

Right-click a mesh source and choose **Generate Lightmap UVs** to unwrap its lightmap channel.
Use **Bake Lightmaps** in the Scene Renderer panel after the mesh finishes reimporting.

**Texture Residency** controls how a texture uses GPU memory. **Resident** keeps the source
available at full detail, **Stream Mips** loads finer levels when a visible surface needs them,
and **Stream Virtual Pages** loads individual pages on supported GPUs.

## Import settings and re-import

Right-click a texture and open **Import Settings**. A change is saved and the texture is re-imported at once.

| Setting | What it does |
| --- | --- |
| **Compression** | **Automatic** compresses textures that materials use when you export the game (BC7 for colour and data, BC5 for normal maps). Sprites, UI and cutout albedo stay uncompressed. The editor shows the source pixels. Choose **BC7** or **BC5** to compress in the editor too, or **None** to never compress. |
| **Colour space** | **From the material slot** reads albedo and emissive maps as sRGB and the rest as linear. Force **sRGB** or **Linear** when a slot gets it wrong. Set **Linear** on a data map you compress with BC7 yourself. |
| **Point Filter** | Sharp texels for pixel art on sprites and UI. |
| **Max Size** | Halves the texture until no side is larger. Sprite sheet rectangles keep working. |

Compression makes a texture take a quarter of the memory (BC7 and BC5 use one byte per texel) and applies to
8-bit images that use **Resident** residency. It loses a little detail.

For a static mesh, **Import Settings** offers **Scale** and **Source Z Is Up**, for files that use another unit or
up axis. Re-extract skeletons and clips of a rigged model after changing them.

When you save over a source file (a texture, a sky or a mesh), the editor re-imports it within a few seconds.
Materials created from a mesh keep your edits.

Open **Texture Library** from the View menu to browse and import CC0 materials from
Poly Haven and ambientCG. Imported textures and materials are stored in the project's
`Assets/Textures/Library` folder for offline use.

## Creating assets

Right-click empty space and use **New** to create a **Folder**, **Scene** or **Material**. Double-click a material to edit it in the [Node Canvas](material-editor), a scene to open it, and a prefab to edit it (see [Prefabs](prefabs)).

## Using assets in a scene

- Drag a mesh into the Scene View to place it.
- Drag a texture or material onto the matching slot in the Properties panel.
- Drag a prefab into the Scene Hierarchy to add a copy of it.

Right-click an item for **Rename**, **Duplicate**, **Find References**, **Delete**, **Show In Explorer** and **Reload**.

## References

**Find References** lists what uses an asset: project files and the open scene. Click a file to show it in the browser.

**Delete** shows the same list first, and asks **Delete Anyway** when something still uses the asset. A deleted file or folder can be brought back with undo.

C# scripts that name an asset by path are listed too. So are model files (`.fbx`, `.dae`, `.gltf`, `.glb` and the `.mtl` beside an `.obj`) that name a texture. A rename or move does not edit any of these: the Console warns you, and you fix them by hand. A model that names a same-named texture in another folder is listed too.

## Choosing an asset for a property

Property asset pickers show each asset's name and project-relative path, so assets with the same
name can be distinguished. Search matches the path as well as the name. **Enter** chooses the
first matching result while the search field is active; **Escape** cancels. Clear selection is
available when the property permits it. An open picker refreshes when registry metadata changes.

Files dropped from the desktop are imported one at a time behind a progress window. **Cancel** (or Escape) stops before the next file; files already imported stay. A lightmap bake shows its progress in **View › Scene Renderer**, with **Cancel Bake**.
