// SPDX-License-Identifier: Apache-2.0
// Between the component's two sources.
#pragma once

namespace lampwork::esp32::mosaico_iris {
// Whether join_wifi() found a network and started Wi-Fi on it: the install then waits for the network.
bool wifi_joined();
}  // namespace lampwork::esp32::mosaico_iris
