// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/VectorMath.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace
{

constexpr int ZERO_BYTE = 192;
constexpr int MAX_VALUE = 63;

int DecodeValue(char value)
{
	return static_cast<unsigned char>(value) - ZERO_BYTE;
}

}

std::string Plugins::EncodeVector(const std::vector<double> &vector)
{
	double largest = 0;

	for (double value : vector)
	{
		largest = (std::max)(largest, std::abs(value));
	}

	double scale = largest > 0 ? MAX_VALUE / largest : 0;
	std::string encoded;
	encoded.reserve(vector.size());

	for (double value : vector)
	{
		encoded += static_cast<char>(ZERO_BYTE + static_cast<int>(std::floor(value * scale + 0.5)));
	}

	return encoded;
}

double Plugins::GetVectorSimilarity(std::string_view first, std::string_view second)
{
	if (first.size() != second.size())
	{
		return -1;
	}

	// This is run for every vector in an index, so it only uses integers, which the compiler can
	// process several at a time. A sum can't overflow with fewer than 500,000 numbers.
	int32_t dot = 0;
	int32_t firstSquares = 0;
	int32_t secondSquares = 0;

	for (size_t i = 0; i < first.size(); i++)
	{
		int firstValue = DecodeValue(first[i]);
		int secondValue = DecodeValue(second[i]);
		dot += firstValue * secondValue;
		firstSquares += firstValue * firstValue;
		secondSquares += secondValue * secondValue;
	}

	if (firstSquares == 0 || secondSquares == 0)
	{
		return 0;
	}

	return dot / std::sqrt(static_cast<double>(firstSquares) * secondSquares);
}

std::string Plugins::AverageVectors(const std::vector<std::string_view> &vectors)
{
	if (vectors.empty())
	{
		return {};
	}

	std::vector<double> sum(vectors[0].size());

	for (auto vector : vectors)
	{
		if (vector.size() != sum.size())
		{
			continue;
		}

		int64_t squares = 0;

		for (char value : vector)
		{
			squares += DecodeValue(value) * DecodeValue(value);
		}

		if (squares == 0)
		{
			continue;
		}

		double scale = 1 / std::sqrt(static_cast<double>(squares));

		for (size_t i = 0; i < sum.size(); i++)
		{
			sum[i] += DecodeValue(vector[i]) * scale;
		}
	}

	return EncodeVector(sum);
}
