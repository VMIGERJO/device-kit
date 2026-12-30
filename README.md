# Device kit

C++17 code that my embedded projects share: storing data in flash, encrypting radio messages, and staying within the airtime limit. It calls no hardware and allocates no memory, so a laptop can run the same code as the board.

| Header | What it does |
| --- | --- |
| `hash_log.hpp` | An append-only log in flash. A stored entry survives a power cut, and a changed one is noticed |
| `flash_device.hpp` | The interface to flash memory, which each board fills in |
| `radio_keys.hpp` | Keeps the radio key and the message numbers through power cuts |
| `sealed_message.hpp` | Encrypts messages between a device and a gateway with AES-256-GCM, and refuses old ones |
| `psa_aes_gcm.hpp` | That encryption through the PSA Crypto interface, which ESP-IDF and TF-PSA-Crypto both have |
| `lora.hpp`, `duty_cycle.hpp` | How long a LoRa message takes, and whether it still fits in the allowed airtime |
| `radio.hpp` | The interfaces to a radio and a clock |

`testing` has a simulated flash chip that can lose power at any byte, and two simulated radios.

All of it has only run on a laptop, in a browser and in an emulated ESP32-S3, never on a real board.

## Run the tests

Needs CMake, Ninja, OpenSSL (on Linux) and a C++17 compiler. The first build downloads GoogleTest and TF-PSA-Crypto.

```bash
cmake -G Ninja -S . -B build && cmake --build build && ctest --test-dir build -j 8
```

## Use it

With CMake, take a release and link `device_kit`. `device_kit_psa` adds the encryption, and `device_kit_testing` the simulated parts.

```cmake
FetchContent_Declare(device_kit
  URL https://github.com/VMIGERJO/device-kit/archive/refs/tags/v0.1.0.tar.gz
  URL_HASH SHA256=<hash of that file>)
FetchContent_MakeAvailable(device_kit)
```

With ESP-IDF, add it to the `idf_component.yml` of the component that uses it, and `device-kit` to its `REQUIRES`:

```yaml
dependencies:
  device-kit:
    git: https://github.com/VMIGERJO/device-kit.git
    version: v0.1.0
```

Never move a tag: the projects check the hash of the file.
