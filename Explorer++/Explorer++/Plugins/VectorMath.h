// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace Plugins
{

// Functions for the vectors returned by embedding models. An encoded vector is a string with one byte
// per number, so that a large number of them stays small in memory and can be written to a text file.
// The length of a vector isn't kept, as only its direction matters when comparing meaning.

// Each byte is between 129 and 255, where 192 represents 0.
std::string EncodeVector(const std::vector<double> &vector);

// Returns the cosine similarity (-1 to 1) of two encoded vectors. Returns -1 if they don't have the
// same size, and 0 if one of them only contains zeros.
double GetVectorSimilarity(std::string_view first, std::string_view second);

// Returns the encoded average direction of a set of encoded vectors. Vectors that don't have the same
// size as the first one are ignored.
std::string AverageVectors(const std::vector<std::string_view> &vectors);

}
