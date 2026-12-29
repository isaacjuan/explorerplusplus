// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <sol/sol.hpp>
#include <string>

namespace Plugins
{

// Exposes the functions in VectorMath.h through the vector.* Lua API. Comparing the vectors of a large
// index in Lua would block the UI for seconds.
class VectorApi
{
public:
	// numbers: Lua array of numbers.
	static std::string Encode(sol::table numbers);

	// Compares an encoded vector to each item of an array of encoded vectors. Returns an array with
	// the similarities, in the same order.
	static sol::table Similarities(sol::this_state state, const std::string &encoded,
		sol::table encodedList);

	static std::string Average(sol::table encodedList);
};

}
