#pragma once

#include "device_kit/hash.hpp"

// SHA-256 from the operating system's crypto library.
bool HostSha256(const std::uint8_t* data, std::size_t size, device_kit::Digest& out);
