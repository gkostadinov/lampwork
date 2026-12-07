// SPDX-License-Identifier: Apache-2.0
// Hello: the smallest complete Lampwork scene (see README.md).
#pragma once

#include <memory>

#include "lampwork.h"

std::unique_ptr<lampwork::Game> make_hello();
