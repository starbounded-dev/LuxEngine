#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace Lux {

	inline bool FitsIn16Bits(const uint32_t* indices, size_t count)
	{
		return count > 0 && std::all_of(indices, indices + count, [](uint32_t index) { return index <= UINT16_MAX; });
	}

}
