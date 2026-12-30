#pragma once

#include "device_kit/sealed_message.hpp"

namespace device_kit {

// AES-256-GCM through the PSA Crypto interface. On the chip that is the library in ESP-IDF, and on a
// laptop the TF-PSA-Crypto that it comes from, so both run this same file.
Aes256Gcm PsaAes256Gcm();

}  // namespace device_kit
