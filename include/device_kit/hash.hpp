#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace device_kit {

using Digest = std::array<std::uint8_t, 32>;

// Computes SHA-256. Returns false if the crypto library fails. The platform supplies it:
// this code never contains its own hash function.
using Sha256 = bool (*)(const std::uint8_t* data, std::size_t size, Digest& out);

}  // namespace device_kit
