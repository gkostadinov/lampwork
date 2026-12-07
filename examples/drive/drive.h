// SPDX-License-Identifier: Apache-2.0
// Drive: a four-wheel vehicle on open land (see README.md).
#pragma once

#include <memory>

#include "lampwork.h"

std::unique_ptr<lampwork::Game> make_drive();
