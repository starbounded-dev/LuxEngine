# Sample Games

The release ships two small games and a sound demo in the `Samples` folder, made only with what the editor gives you. Open one with **File > Open Project** and press Play.

- **Coin Run** (3D, `Samples/CoinRun`): a third-person character on a course of platforms. Collect ten coins, then reach the glowing goal. WASD or the arrows move, Space jumps, Q and E turn the camera, R restarts. It uses a character controller, triggers, particles, a follow camera and the game UI.
- **Pixel Hop** (2D, `Samples/PixelHop`): a tilemap platformer in two levels. A / D move, Space jumps, stomp the pink blobs, reach the flag. It uses a tilemap with a sprite sheet, Box2D, sprite animation, an orthographic camera, scene loading and the game UI.
- **Sound Tour** (3D sound, `Samples/SoundTour`): sounds move around you in five stops: around, over and under, near and far, a turning speaker, and a car passing by. Keys 1 to 5 pick a stop, Space goes to the next, Q and E turn the camera, and H switches 3D sound for headphones. Use headphones if you can.

Both games have coin, jump and win sounds: each is a Sound asset in `Assets/Audio`, assigned to a field of the GameManager script.

Their scripts are in each project's `Assets/Scripts/Source`. Read them, change them and press **Ctrl+R**, or use them as a starting point: the art and sounds in all three are made in code, so you may use it freely.

To see a game play itself, set the environment variable `LUX_SAMPLE_AUTOPLAY=1` before starting it: it plays through on its own and quits when it is done (this is how the samples are tested).
