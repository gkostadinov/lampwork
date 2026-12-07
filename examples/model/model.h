// SPDX-License-Identifier: Apache-2.0
// Model: a cottage built from the model module's parts, turning in the sun (see README.md).
#pragma once

#include <memory>

#include "lampwork.h"

std::unique_ptr<lampwork::Game> make_model();
