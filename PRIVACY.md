# Lux Studio privacy policy

Lux Studio (the LuxEngine editor) has no account, telemetry, analytics or advertising, and the project runs no servers. Crash reports are written to your own disk and are not sent anywhere.

## When the editor uses the network

| When | What happens | Who receives your IP address |
|---|---|---|
| At each start (on by default) | One request to GitHub to see whether a newer release exists. Turn it off with **Check for Updates** in the application settings. | [GitHub](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement) |
| You open the Texture Library and browse or download | Texture lists, previews and files are fetched. | [Poly Haven](https://polyhaven.com/privacy-policy), [ambientCG](https://docs.ambientcg.com/legal/privacy/) |
| You choose to install Tracy | The Tracy profiler is downloaded and its checksum checked. | [GitHub](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement) |
| You click a web link | It opens in your browser. | The site you open |

These requests send no project files and no personal information beyond what any web request carries (your IP address and a program name).

## The .NET SDK

To build your C# scripts, the editor runs `dotnet build` from the .NET SDK that you installed. That tool may contact NuGet and sends Microsoft [its own telemetry](https://learn.microsoft.com/en-us/dotnet/core/tools/telemetry). Set the environment variable `DOTNET_CLI_TELEMETRY_OPTOUT=1` to turn the telemetry off.

## Games made with LuxEngine

The exported player sends nothing on its own. What a game's scripts send is up to its developer.

## Contact

Open an issue at <https://github.com/starbounded-dev/LuxEngine/issues>.
