#include "Lux/Renderer/DrawDistance.h"
#include "Lux/Renderer/IndexWidth.h"

#include <cstdio>

static int s_Failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); s_Failures++; } } while (false)

int main()
{
	using namespace Lux;
	const glm::vec3 camera(0.0f), center(10.0f, 0.0f, 0.0f);
	CHECK(IsWithinDrawDistance(center, 2.0f, camera, 0.0f));  // unlimited
	CHECK(IsWithinDrawDistance(center, 2.0f, camera, 8.0f));  // measured to the sphere's surface
	CHECK(!IsWithinDrawDistance(center, 2.0f, camera, 7.9f));
	CHECK(IsWithinDrawDistance(center, 20.0f, camera, 0.1f)); // camera inside the bounds

	CHECK(DrawDistanceFade(center, 2.0f, camera, 0.0f) == 1.0f);
	CHECK(DrawDistanceFade(center, 2.0f, camera, 100.0f) == 1.0f);
	CHECK(DrawDistanceFade(center, 2.0f, camera, 8.0f) == 0.0f);
	CHECK(DrawDistanceFade(center, 2.0f, camera, 10.0f) == 1.0f);
	const float fading = DrawDistanceFade(center, 2.0f, camera, 9.0f);
	CHECK(fading > 0.5f && fading < 0.6f);

	const uint32_t fits[] = { 0, 1, 65535 };
	const uint32_t tooLarge[] = { 0, 65536, 1 };
	CHECK(FitsIn16Bits(fits, 3));
	CHECK(!FitsIn16Bits(tooLarge, 3));
	CHECK(!FitsIn16Bits(fits, 0));

	std::printf(s_Failures ? "%d check(s) failed\n" : "mesh limit checks passed\n", s_Failures);
	return s_Failures ? 1 : 0;
}
