#pragma once

#include <vector>

#include "device_kit/radio_keys.hpp"

// Keys for tests only. A real key is random, and exists in two boards and nowhere else.
inline device_kit::RadioKey TestKey(std::uint8_t number) {
    device_kit::RadioKey key;
    key.fill(number);
    return key;
}
