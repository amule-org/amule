// This file is part of the aMule Project.
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#include <muleunit/test.h>
#include "JsonInteger.h"
#include <limits>
#include <string>
#include <vector>

using namespace muleunit;
DECLARE_SIMPLE(JsonInteger)

TEST(JsonInteger, CategoryAcceptsTheWholeUint32Range)
{
	for (std::uint32_t value : { 0u, 1u, 255u, 256u, 65535u, 65536u, 4294967294u, 4294967295u }) {
		std::uint32_t category = 42;
		const char *error = nullptr;
		ASSERT_TRUE(webapi::ParseCategoryIndexField(picojson::value(double(value)), category, error));
		ASSERT_EQUALS(value, category);
	}
}

TEST(JsonInteger, CategoryRejectsOtherJsonTypesWithoutChangingOutput)
{
	const std::vector<picojson::value> inputs{ picojson::value(),
		picojson::value(false),
		picojson::value(true),
		picojson::value(std::string("2")),
		picojson::value(picojson::array{}),
		picojson::value(picojson::object{}) };
	for (const auto &input : inputs) {
		std::uint32_t category = 42;
		const char *error = nullptr;
		ASSERT_FALSE(webapi::ParseCategoryIndexField(input, category, error));
		ASSERT_EQUALS(std::uint32_t(42), category);
		ASSERT_EQUALS(std::string("`category_index` must be an integer in 0..4294967295"),
			std::string(error));
	}
}

TEST(JsonInteger, CategoryRejectsFractionsAndOutOfRangeNumbers)
{
	const std::vector<double> inputs{ -1,
		4294967296,
		-0.5,
		0.5,
		2.9,
		255.5,
		4294967294.5,
		4294967295.5,
		std::numeric_limits<double>::lowest(),
		std::numeric_limits<double>::max() };
	for (double input : inputs) {
		std::uint32_t category = 42;
		const char *error = nullptr;
		ASSERT_FALSE(webapi::ParseCategoryIndexField(picojson::value(input), category, error));
		ASSERT_EQUALS(std::uint32_t(42), category);
		ASSERT_EQUALS(std::string("`category_index` must be an integer in 0..4294967295"),
			std::string(error));
	}
}

TEST(JsonInteger, ParsedJsonRetainsIntegerAndFractionSemantics)
{
	struct ParsedCategory
	{
		const char *body;
		std::uint32_t expected;
	};
	for (const auto &test : { ParsedCategory{ "0", 0 },
		     ParsedCategory{ "-0", 0 },
		     ParsedCategory{ "2.0", 2 },
		     ParsedCategory{ "2e0", 2 },
		     ParsedCategory{ "255", 255 },
		     ParsedCategory{ "256", 256 },
		     ParsedCategory{ "4294967295", 4294967295u } }) {
		picojson::value input;
		ASSERT_TRUE(picojson::parse(input, std::string(test.body)).empty());
		std::uint32_t category = 42;
		const char *error = nullptr;
		ASSERT_TRUE(webapi::ParseCategoryIndexField(input, category, error));
		ASSERT_EQUALS(test.expected, category);
	}
	for (const char *body : { "2.9", "4294967296" }) {
		picojson::value input;
		ASSERT_TRUE(picojson::parse(input, std::string(body)).empty());
		std::uint32_t category = 42;
		const char *error = nullptr;
		ASSERT_FALSE(webapi::ParseCategoryIndexField(input, category, error));
		ASSERT_EQUALS(std::uint32_t(42), category);
	}
}

TEST(JsonInteger, IntegralityCheckStillSupportsLargeSearchSizes)
{
	for (double value : { 0.0, -1.0, 2147483648.0, 9223372036854775808.0, 18446744073709549568.0 }) {
		ASSERT_TRUE(webapi::IsIntegralJsonNumber(value));
	}
	for (double value : { 0.5,
		     -2.9,
		     std::numeric_limits<double>::infinity(),
		     std::numeric_limits<double>::quiet_NaN() }) {
		ASSERT_FALSE(webapi::IsIntegralJsonNumber(value));
	}
}
