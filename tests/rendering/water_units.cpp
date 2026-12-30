// CPU checks for the water surface used by buoyancy and scripts (Renderer/Water/Water.h).
#include "Lux/Renderer/Water/Water.h"

#include <cstdio>

using namespace Lux;

static int s_Failures = 0;
static void Check(bool ok, const char* what)
{
	std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
	s_Failures += !ok;
}

int main()
{
	WaterBodies water;
	GPUWaterBody body;
	body.Waves = { 0.5f, 8.0f, 1.0f, 0.3f };
	water.Bodies.push_back(body);
	GPUWaterPatch lake;
	lake.Center = { 0.0f, 2.0f, 0.0f, 0.0f };
	lake.Axis = { 1.0f, 0.0f, 10.0f, 5.0f };
	water.Patches.push_back(lake);

	Check(!SampleWater(water, { 11.0f, 0.0f }, 0.0f) && !SampleWater(water, { 0.0f, 6.0f }, 0.0f), "nothing outside the lake");

	float lowest = 100.0f, highest = -100.0f, sum = 0.0f, sumSquares = 0.0f, worstSlope = 0.0f;
	const int count = 4000;
	for (int i = 0; i < count; i++)
	{
		const glm::vec2 at{ -9.0f + 18.0f * glm::fract(i * 0.618034f), -4.0f + 8.0f * glm::fract(i * 0.754877f) };
		const float time = i * 0.173f;
		const WaterSample sample = *SampleWater(water, at, time);
		const float h = sample.Height - 2.0f;
		lowest = std::min(lowest, h);
		highest = std::max(highest, h);
		sum += h;
		sumSquares += h * h;
		// The normal is the slope of the height.
		const float dx = (SampleWater(water, at + glm::vec2(0.01f, 0.0f), time)->Height - SampleWater(water, at - glm::vec2(0.01f, 0.0f), time)->Height) / 0.02f;
		worstSlope = std::max(worstSlope, std::abs(dx - (-sample.Normal.x / sample.Normal.y)));
	}
	const float mean = sum / count, significant = 4.0f * std::sqrt(sumSquares / count - mean * mean);
	std::printf("height %.3f..%.3f, mean %.3f, significant wave height %.3f, slope error %.4f\n", lowest, highest, mean, significant, worstSlope);
	Check(std::abs(mean) < 0.04f, "waves centre on the still level");
	Check(significant > 0.3f && significant < 0.65f, "significant wave height is near the setting");
	Check(lowest > -1.0f && highest < 1.0f, "within the bound the ray march assumes (2 x height)");
	Check(worstSlope < 0.02f, "normal matches the height");

	water.Patches[0].Shape.z = 1.0f;
	Check(!SampleWater(water, { 9.0f, 4.5f }, 0.0f) && SampleWater(water, { 9.0f, 0.0f }, 0.0f).has_value(), "ellipse cuts the corners");

	// A river stretch: falls 1 m over 20 m towards +x and flows at 2 m/s.
	water.Bodies[0].Waves.x = 0.0f;
	water.Patches[0].Shape = { -0.05f, 2.0f, 0.0f, 10.0f };
	const WaterSample up = *SampleWater(water, { -8.0f, 0.0f }, 0.0f), down = *SampleWater(water, { 8.0f, 0.0f }, 0.0f);
	Check(std::abs((up.Height - down.Height) - 0.8f) < 1e-4f, "river surface slopes");
	Check(down.Flow.x > 1.9f && down.Flow.y < 0.0f && down.Normal.x > 0.0f, "river flows and tilts downhill");

	// Still water in a sloped stretch keeps the river's wave space, as the shader does.
	water.Bodies[0].Waves.x = 0.5f;
	water.Patches[0].Shape.y = 0.0f;
	const float still = SampleWater(water, { 1.0f, 2.0f }, 0.0f)->Height;
	const float expected = WaterMath::WaterWaveSum({ 11.0f, 2.0f }, 0.0f, 0.5f, 8.0f, 1.0f, 0.3f, 0.0f, WaterMath::WATER_WAVES).x - 0.05f;
	Check(std::abs(still - (2.0f + expected)) < 1e-4f, "a river that does not flow matches the shader");

	return s_Failures;
}
