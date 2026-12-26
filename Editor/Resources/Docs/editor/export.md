# Exporting a Game

Exporting builds a folder that runs your game without the editor: the player executable, your scenes and assets packed into an asset pack, and your compiled scripts.

## Before you export

Open **Project Settings** and expand **Runtime Export**:

1. Set the **Startup Scene**, the scene the game opens first.
2. The checklist shows what is ready. If you downloaded LuxEngine as a zip, the player is already included (in the `Runtime` folder next to the editor) and **Build Runtime** is greyed out: it needs the engine source. If you build the engine yourself and **Lux-Runtime.exe** is missing, click **Build Runtime** once.
3. If the game has scripts, **Build Scripts** compiles them. This needs the .NET 10 SDK, which the editor already requires for scripts.

## Export settings

The same settings appear in **Project Settings → Runtime Export** and in the export window:

| Setting | What it does |
|---|---|
| **Game Name** | The window title and the name of the exported folder and executable. On Windows it is also the name Explorer and Task Manager show for the executable. |
| **Version** | Up to four numbers separated by dots, such as `1.2.0`. Shown in the executable's file properties on Windows. |
| **Window Width**, **Window Height** | The window size the game opens with (at least 320 × 240). |
| **Fullscreen** | Opens the game fullscreen instead of in a window. |
| **VSync** | Waits for the display's refresh, which avoids tearing and caps the frame rate. |
| **Icon** | An optional PNG or JPEG. It is the game window's icon and, on Windows, the executable's icon in Explorer and the task bar. A square image at least 256 × 256 looks best. |
| **Splash** | An optional PNG or JPEG shown in its own window while the game starts (Windows). It closes as soon as the game draws. |
| **Start Scene** | The scene the game opens first (the same setting as Project Settings → Startup Scene). |
| **Asset Streaming Budget (MB)** | Past this size, meshes and textures that nothing has used for a few seconds are unloaded, and loaded again when needed. The reload can cause a short hitch. 0 (default) keeps everything loaded. |
| **Obfuscate Exported Game** | Scrambles the asset pack, the shader pack and the project file inside the export, so they cannot be opened in an image viewer, a text editor or a bulk scraper. It stops casual copying and scraping. It is not encryption: the key is stored inside the game, so a determined person can undo it. Each file gets its own keystream. A game's C# code is loaded from the scrambled pack in memory and is never written to disk; its names are not renamed. |
| **Target Config** | **Debug** keeps every check and is slow; **Release** is optimized and still carries debugging aids; **Dist** is the build to ship, without debugging files (`.pdb`). The zip ships only the **Dist** player, so an export from it always uses **Dist**. |

The **Export Preflight** list shows what the export needs and whether it is there: the startup scene, the player executable for the chosen Target Config, the asset pack (created during export), the engine resources, the compiled scripts (**stale** means the scripts changed since they were built) and the .NET runtime.

Every Sound, Sound Bank and audio clip goes into the asset pack. The export checks them first and stops on an error, such as a Sound with no clip (see [Authoring Audio](audio-authoring)).

## Export

Choose **File → Export Runtime…**, check the settings, and click **Export...** to pick the output folder. **Export and Run** exports the same way and then starts the game. The editor builds whatever is missing, then writes the package while it shows the progress. You can cancel while it is still building.

The game is written to a folder named `<Game>-<Platform>`: the executable (named after the game), the libraries it loads, and one `Data` folder holding the game's assets, engine resources, scripts and logs. The editor only replaces a folder it exported before; it never overwrites another folder with that name. Copy the folder anywhere and run the executable inside it. It finds its files whichever folder it is started from, so a shortcut or a launcher works.

## Player options

The export settings are what the game starts with the first time. To let players change them, build an options menu and use `GameSettings` from C#:

```csharp
GameSettings.Fullscreen = true;
GameSettings.Resolution = (2560, 1440);        // GameSettings.Resolutions lists the choices
GameSettings.VSync = false;
GameSettings.FrameRateLimit = 144;                    // 0 for no limit
GameSettings.Quality = QualityLevel.High;             // or SetQuality(QualityCategory.Shadows, ...)
GameSettings.Save();                                  // kept for the next launch
```

Changes apply right away. Only what the player changed is saved, so everything else keeps following your export and project settings. The file is `PlayerSettings/<Game>.yaml` in the player's user folder (`%APPDATA%\LuxEngine` on Windows, `~/.local/share/LuxEngine` on Linux); deleting it restores your settings.

In the editor the values are kept until Play stops and change nothing on screen. Volumes and subtitles are set and saved with `Accessibility` (`Accessibility.SetVolume`, `Accessibility.Save`). Key rebinding is not available yet. In a **Dist** export some quality tiers cannot switch shader variants and keep the one the game was exported with; the log says so.

## Include baked lighting

Bake each scene in the editor before exporting. The [lightmap baking guide](diagnostics) walks
through mesh UVs, baking, and previewing the result. Save the scene with **Enable Path Tracer**
off to ship it in raster mode with baked diffuse lighting.

Choose **Dist** in **Target Config** and use **Export and Run**. Export copies each saved
`Assets/Lightmaps/<scene name>.lxlm` to `Data/Assets/Lightmaps/` in the package. The player
loads it automatically by scene name, with lightmaps enabled by default. Keep the whole
exported folder together and check the lighting in the standalone game, including after a
scene change. If the lightmap is missing, check the bake output in the project and export again.

## What players need

Nothing else. A game with scripts carries its own copy of the .NET runtime in its `DotNet/Runtime` folder, so players do not install .NET. (The export copies the runtime installed on your machine, so this adds roughly 70 MB for a game that has scripts; a game without scripts is much smaller.) Players do need a graphics driver with Vulkan.

## Crash reports

An exported game ships **Lux-Watchdog** beside its executable. If the game crashes, stops responding or ends unexpectedly, it saves a folder under `CrashReports` in the player's LuxEngine user folder with `report.txt` and the game's logs. It then tells the player that the game stopped working and where the report is. On Windows it also saves a memory dump; on Linux the report holds the signal and a stack, and the dialog needs `zenity` or `kdialog` on the player's desktop. Ask players for that folder. Delete the watchdog file from the export to ship without it.
