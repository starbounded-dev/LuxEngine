// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

using System;
using System.Collections.Generic;

namespace Lux
{
	/// <summary>A graphics quality tier.</summary>
	public enum QualityLevel
	{
		/// <summary>Fastest.</summary>
		Low,
		/// <summary>Balanced.</summary>
		Medium,
		/// <summary>Better looking.</summary>
		High,
		/// <summary>Close to the best.</summary>
		Ultra,
		/// <summary>The best, whatever it costs.</summary>
		Cinematic,
		/// <summary>Hand-tuned in the project, or different from one category to the next. Cannot be set.</summary>
		Custom
	}

	/// <summary>A part of the graphics a player can set a tier for.</summary>
	public enum QualityCategory
	{
		/// <summary>Shadows.</summary>
		Shadows,
		/// <summary>Ambient occlusion.</summary>
		AmbientOcclusion,
		/// <summary>Reflections.</summary>
		Reflections,
		/// <summary>Anti-aliasing.</summary>
		AntiAliasing,
		/// <summary>Texture filtering.</summary>
		Textures,
		/// <summary>Render resolution.</summary>
		ResolutionScale,
		/// <summary>Post-processing effects.</summary>
		PostProcessing
	}

	/// <summary>A window size in pixels.</summary>
	/// <param name="Width">The width.</param>
	/// <param name="Height">The height.</param>
	public readonly record struct Resolution(int Width, int Height);

	/// <summary>
	/// What the player chooses in an options menu: fullscreen, resolution, VSync, frame rate limit and graphics quality.
	/// A change applies after the current frame. <see cref="Save"/> keeps it for the next launch, in the player's user
	/// folder. In the editor the values are kept until Play stops and change nothing on screen.
	/// Volumes are set and saved with <see cref="Accessibility"/>.
	/// </summary>
	public static unsafe class GameSettings
	{
		// Mirrors PlayerSettings::Option.
		private const int FullscreenOption = 0, WidthOption = 1, HeightOption = 2, VSyncOption = 3, FrameRateOption = 4, FirstQualityOption = 5;
		private const int CategoryCount = 7;

		private static int Get(int option) => InternalCalls.GameSettings_Get(option);

		private static void Set(int option, int value)
		{
			if (!InternalCalls.GameSettings_Set(option, value))
				throw new ArgumentOutOfRangeException(nameof(value), value, "Game setting was rejected. Check its range.");
		}

		/// <summary>Whether the game covers the screen. At the desktop's resolution it behaves as a borderless window.</summary>
		public static bool Fullscreen { get => Get(FullscreenOption) != 0; set => Set(FullscreenOption, value ? 1 : 0); }

		/// <summary>The window size, or the display mode when <see cref="Fullscreen"/>. At least 320 x 240.</summary>
		public static Resolution Resolution
		{
			get => new(Get(WidthOption), Get(HeightOption));
			set
			{
				// Both are checked before either is kept, so a bad size changes nothing.
				if (value.Width < 320 || value.Width > 16384 || value.Height < 240 || value.Height > 16384)
					throw new ArgumentOutOfRangeException(nameof(value), value, "A resolution is between 320 x 240 and 16384 x 16384.");
				Set(WidthOption, value.Width);
				Set(HeightOption, value.Height);
			}
		}

		/// <summary>The sizes the main display supports, smallest first: the choices for a resolution list.</summary>
		public static IReadOnlyList<Resolution> Resolutions
		{
			get
			{
				var resolutions = new List<Resolution>();
				int count = InternalCalls.GameSettings_GetResolutionCount();
				for (int i = 0; i < count; i++)
				{
					Vector2 size;
					InternalCalls.GameSettings_GetResolution(i, &size);
					var resolution = new Resolution((int)size.X, (int)size.Y);
					// Each size comes once per refresh rate, next to each other.
					if (resolutions.Count == 0 || resolutions[^1] != resolution)
						resolutions.Add(resolution);
				}
				return resolutions;
			}
		}

		/// <summary>Whether frames wait for the display's refresh.</summary>
		public static bool VSync { get => Get(VSyncOption) != 0; set => Set(VSyncOption, value ? 1 : 0); }

		/// <summary>The most frames per second, from 10 to 1000, or 0 for no limit.</summary>
		public static int FrameRateLimit { get => Get(FrameRateOption); set => Set(FrameRateOption, value); }

		/// <summary>
		/// Every category's tier at once. Reads <see cref="QualityLevel.Custom"/> when they differ, which cannot be set.
		/// </summary>
		public static QualityLevel Quality
		{
			get
			{
				QualityLevel first = GetQuality(QualityCategory.Shadows);
				for (int i = 1; i < CategoryCount; i++)
				{
					if (GetQuality((QualityCategory)i) != first)
						return QualityLevel.Custom;
				}
				return first;
			}
			set
			{
				for (int i = 0; i < CategoryCount; i++)
					SetQuality((QualityCategory)i, value);
			}
		}

		/// <summary>One category's tier.</summary>
		public static QualityLevel GetQuality(QualityCategory category) => (QualityLevel)Get(FirstQualityOption + Index(category));

		/// <summary>Sets one category's tier, from <see cref="QualityLevel.Low"/> to <see cref="QualityLevel.Cinematic"/>.</summary>
		public static void SetQuality(QualityCategory category, QualityLevel level) => Set(FirstQualityOption + Index(category), (int)level);

		/// <summary>Keeps the player's choices for the next launch. False when the file could not be written.</summary>
		public static bool Save() => InternalCalls.GameSettings_Save();

		private static int Index(QualityCategory category)
		{
			if ((uint)category >= CategoryCount)
				throw new ArgumentOutOfRangeException(nameof(category));
			return (int)category;
		}
	}
}
