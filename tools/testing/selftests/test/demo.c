// SPDX-License-Identifier: GPL-2.0
#include "../kselftest_harness.h"

FIXTURE(demo)
{
	int value;
};

FIXTURE_SETUP(demo)
{
	self->value = 10;
}

FIXTURE_TEARDOWN(demo)
{
}

TEST_F(demo, check_value)
{
	ASSERT_EQ(self->value, 10);
}

TEST_HARNESS_MAIN
