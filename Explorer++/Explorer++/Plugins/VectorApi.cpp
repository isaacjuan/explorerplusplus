// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/VectorApi.h"
#include "Plugins/VectorMath.h"
#include <stdexcept>
#include <string_view>
#include <vector>

namespace
{

// The strings are owned by Lua, so the result is only valid for as long as the table isn't changed.
std::vector<std::string_view> GetStrings(const sol::table &table)
{
	size_t size = table.size();
	std::vector<std::string_view> strings;
	strings.reserve(size);

	for (size_t i = 1; i <= size; i++)
	{
		auto item = table.raw_get<sol::optional<std::string_view>>(i);

		if (!item)
		{
			throw std::runtime_error("vector: expected an array of encoded vectors");
		}

		strings.push_back(*item);
	}

	return strings;
}

}

std::string Plugins::VectorApi::Encode(sol::table numbers)
{
	size_t size = numbers.size();
	std::vector<double> vector;
	vector.reserve(size);

	for (size_t i = 1; i <= size; i++)
	{
		auto number = numbers.raw_get<sol::optional<double>>(i);

		if (!number)
		{
			throw std::runtime_error("vector.encode: expected an array of numbers");
		}

		vector.push_back(*number);
	}

	return EncodeVector(vector);
}

sol::table Plugins::VectorApi::Similarities(sol::this_state state, const std::string &encoded,
	sol::table encodedList)
{
	auto vectors = GetStrings(encodedList);
	auto result = sol::state_view(state).create_table(static_cast<int>(vectors.size()), 0);

	for (size_t i = 0; i < vectors.size(); i++)
	{
		result.raw_set(i + 1, GetVectorSimilarity(encoded, vectors[i]));
	}

	return result;
}

std::string Plugins::VectorApi::Average(sol::table encodedList)
{
	return AverageVectors(GetStrings(encodedList));
}
