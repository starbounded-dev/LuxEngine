# Hillside ground materials

Use the updated LuxEngine terrain loader and deferred renderer. Copy the files from Assets/Terrain/Ground into the project. The packed maps and normal maps are linear data. The colour maps are sRGB. Enable mipmaps for all three textures per layer. Use white tint and roughness 1.0.

| Layer | Albedo | Normal | Surface (RHA) | Tile size |
|---|---|---|---|---|
| 1 | meadow_green.png | meadow_green_normal.png | meadow_green_rha.png | 1.78 m |
| 3 | meadow_clover.png | meadow_clover_normal.png | meadow_clover_rha.png | 1.43 m |
| 4 | meadow_straw.png | meadow_straw_normal.png | meadow_straw_rha.png | 2.07 m |

Layer 2 keeps the dirt trail. All maps are 1254 x 1254 PNGs with 8 bits per channel. The full mip chain has 11 levels including the original. Use RGB tangent-space normals (+Y). In Surface (RHA), red is roughness, green is height (white high), and blue is ambient occlusion (white open). The texture download also includes the individual grayscale channels in SourceMaps for editing. Only the packed map needs to be assigned alongside albedo and normal.

The meadow colours were generated using OpenAI image generation with the supplied landscape as visual direction. Local brightness contrast at multiple scales estimates relief. Height gradients provide the normals, local depressions estimate occlusion, and vegetation type, colour and fine contrast guide roughness. These are artistic estimates. Height affects shading, layer transitions and close-range geometry. The editor filters the packed green channel for displacement and saves the result in version 3 terrain files. Relief reaches up to 2.5 cm in either direction, fading between 2 and 8 m. Physics keeps the original height field.
