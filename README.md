# DPF Monitor

A standalone, read-only diesel particulate filter (DPF) dashboard for an
ESP32-S3 with a Waveshare 2.16-inch AMOLED touch display and a BLE ELM327 adapter.

The prototype targets a VW Passat B8.5 2.0 TDI with a Vgate BLE adapter. It shows
soot load, temperatures, regeneration status and estimated intervals where the
supported ECU provides data. It does not initiate regeneration, write ECU
settings or replace a diagnostic tool. Other vehicles and adapters are not
validated. A cycle can be misclassified if the signals are ambiguous.

## Build and test

Install and activate [ESP-IDF](https://docs.espressif.com/projects/esp-idf/)
5.5.5, then build without connecting a board:

```sh
idf.py set-target esp32s3
idf.py build
```

With a C++17 compiler that supports AddressSanitizer and UndefinedBehaviorSanitizer,
and Python 3, run the host tests:

```sh
sh tools/test.sh
```

This initial public snapshot does not contain personal vehicle logs, historical
firmware binaries or local build folders. Dependencies are resolved from the
Espressif component registry as specified in the project manifests.
