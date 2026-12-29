// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Plugins/VectorMath.h"
#include <gtest/gtest.h>
#include <cmath>
#include <random>

using namespace Plugins;

TEST(VectorMathTest, Encode)
{
	EXPECT_EQ(EncodeVector({ 2, -2, 0, 1 }), "\xFF\x81\xC0\xE0");
	EXPECT_EQ(EncodeVector({ 0, 0 }), "\xC0\xC0");
	EXPECT_EQ(EncodeVector({}), "");
}

TEST(VectorMathTest, Similarity)
{
	auto vector = EncodeVector({ 1, 2, 3 });
	EXPECT_DOUBLE_EQ(GetVectorSimilarity(vector, vector), 1);
	EXPECT_DOUBLE_EQ(GetVectorSimilarity(vector, EncodeVector({ -1, -2, -3 })), -1);
	EXPECT_DOUBLE_EQ(GetVectorSimilarity(EncodeVector({ 1, 0 }), EncodeVector({ 0, 1 })), 0);
	EXPECT_DOUBLE_EQ(GetVectorSimilarity(vector, EncodeVector({ 0, 0, 0 })), 0);
	EXPECT_DOUBLE_EQ(GetVectorSimilarity(vector, EncodeVector({ 1, 2 })), -1);
}

// Encoding rounds the numbers. The difference has to be too small to matter for a score that's shown
// with two decimals.
TEST(VectorMathTest, SimilarityIsCloseToExactValue)
{
	std::mt19937 generator(1);
	std::normal_distribution<double> distribution;

	for (double noise : { 0.1, 0.3, 1.0, 5.0 })
	{
		std::vector<double> first(768);
		std::vector<double> second(768);
		double dot = 0;
		double firstSquares = 0;
		double secondSquares = 0;

		for (size_t i = 0; i < first.size(); i++)
		{
			first[i] = distribution(generator);
			second[i] = first[i] + noise * distribution(generator);
			dot += first[i] * second[i];
			firstSquares += first[i] * first[i];
			secondSquares += second[i] * second[i];
		}

		EXPECT_NEAR(GetVectorSimilarity(EncodeVector(first), EncodeVector(second)),
			dot / std::sqrt(firstSquares * secondSquares), 0.002);
	}
}

TEST(VectorMathTest, Average)
{
	auto right = EncodeVector({ 1, 0 });
	auto up = EncodeVector({ 0, 1 });
	EXPECT_EQ(AverageVectors({ right }), right);
	EXPECT_EQ(AverageVectors({ right, up }), EncodeVector({ 1, 1 }));
	EXPECT_EQ(AverageVectors({ right, EncodeVector({ 0, 0 }), EncodeVector({ 1, 2, 3 }) }), right);
	EXPECT_EQ(AverageVectors({}), "");
}
