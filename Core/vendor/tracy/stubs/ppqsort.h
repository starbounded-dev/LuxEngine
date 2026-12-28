// Stands in for PPQSort when building Tracy's server library for the editor: it only sorts the
// symbol and memory tables of a capture, where std::sort on one thread is enough.
#pragma once

#include <algorithm>

namespace ppqsort {

	namespace execution {
		struct parallel_policy {};
		inline constexpr parallel_policy par{};
	}

	template<typename Policy, typename Iterator, typename... Compare>
	void sort(Policy, Iterator first, Iterator last, Compare... compare)
	{
		std::sort(first, last, compare...);
	}

}
