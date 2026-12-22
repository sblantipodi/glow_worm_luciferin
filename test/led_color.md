# LED color migration checks

The reference build uses the firmware sources at `dff19ac8`, the installed CORE3 fork at `711f64c` and the local version header (6.0.0). Both builds use the same local configuration with version updates disabled. All sizes are in bytes. Compare builds made with the same configuration, since changing build flags or embedded settings can change these numbers.

## PlatformIO builds

| Environment | Static RAM before | Static RAM after | Flash before | Flash after |
| --- | ---: | ---: | ---: | ---: |
| FULL Classic | 63096 | 63096 | 1457029 | 1456745 |
| FULL S3 | 60892 | 60892 | 1397224 | 1397020 |
| FULL C6 | 58152 | 58152 | 1683443 | 1683139 |
| FULL S31 8 MB | 164316 | 164316 | 3016616 | 3016466 |
| FULL ESP8266 | 38540 | 38540 | 487036 | 486476 |
| LIGHT C3 | 29852 | 29852 | 652457 | 652141 |
| LIGHT ESP8266 | 34140 | 34140 | 364264 | 363688 |

## Dynamic buffer sizes

These values come from allocation sizes in the drivers for 300 LEDs. They include editable pixels, encoded frames, reset data and explicitly allocated descriptor arrays. They exclude driver objects, allocator overhead, alignment overhead and SDK allocations such as the RMT DMA channel. Actual free heap and fragmentation require measurement on a board. The color module adds no heap allocations.

| Output | RGB | RGBW |
| --- | ---: | ---: |
| ESP32 RMT, two pixel buffers | 1800 | 2400 |
| Classic I2S, 2 × 150 | 45732 | 59440 |
| S3 LCD_CAM, 2 × 150 | 30804 | 40024 |
| C5, C6 or S31 ParlIO, 2 × 150 | 8580 | 10928 |
| ESP8266 GPIO3 I2S | 3740 | 4872 |
| ESP8266 GPIO2 UART1 or software output | 900 | 1200 |
| DotStar before the driver migration, four bytes per LED | 1200 | — |

## DotStar and status LED migration

The software DotStar driver stores RGB only and sends the full brightness byte while clocking the frame. For 300 LEDs the pixel buffer now uses 900 bytes plus one strip header in the same allocation. The ESP32 status pixel uses stack storage and no RMT channel.

The following build changes are relative to the color migration above. A positive Flash delta means a larger binary.

| Environment | Static RAM delta | Flash delta |
| --- | ---: | ---: |
| FULL Classic | 0 | +12 |
| FULL S3 | 0 | +28 |
| FULL C6 | -8 | +126 |
| FULL S31 8 MB | -8 | +50 |
| FULL ESP8266 | 0 | +592 |
| LIGHT C3 | 0 | +62 |
| LIGHT ESP8266 | 0 | +592 |

Host simulations matched the previous DotStar DATA and CLOCK writes for 105 frames at lengths from 1 to 2048 LEDs. The status tests checked 24 RGB bits, both GPIO banks and cycle counter wrap. Physical pulse widths still require hardware measurement.

## Single-strip RMT migration

The ESP32 builds used isolated library directories containing only ArduinoJson and PubSubClient. The encoder callback was in `.iram0.text` on all seven ESP32 targets. S3 and S31 use 512 DMA symbols. Classic, S2 and C3/C5/C6 request up to 512, 256 and 96 hardware symbols respectively. Only the two ESP8266 environments still depend on NeoPixelBus.

These changes are relative to the build after the DotStar and status LED migration.

| Environment | Static RAM delta | Flash delta |
| --- | ---: | ---: |
| FULL Classic | -40 | -2502 |
| FULL S2 | -28 | -2338 |
| LIGHT C3 | -40 | -2004 |
| FULL C5 | -48 | -2422 |
| FULL C6 | -32 | -2418 |
| FULL S3 | -48 | -2074 |
| FULL S31 8 MB | -32 | -2390 |
| FULL ESP8266 | 0 | 0 |
| LIGHT ESP8266 | 0 | 0 |

Temporary host simulations checked 1,584 RGB and RGBW encodings at 18 lengths from 1 to 2,048 LEDs, with 11 callback capacities and four RMT memory configurations. The reference waveform uses 40 MHz ticks, MSB first, with 16 high and 34 low ticks for zero, 32 high and 18 low ticks for one, and one 50 µs low reset. The UDP budget still allows 300 µs for RGB and 80 µs for RGBW.

The checks covered immutable in-flight pixels, retries after errors, release on reconfiguration, and fallback to RMT when parallel initialization failed. A separate comparison with the fork matched 140,400 pixel cases across the output paths. Electrical timing and interrupt latency under Wi-Fi load still need verification on a board.

## ESP8266 UART1 migration

GPIO2 uses UART1 in TX-only mode at 3,200,000 baud with inverted 6N1 framing. Each LED byte uses four UART characters. The driver tracks the final FIFO contents and the character still being shifted before allowing the 50 µs RGB or 80 µs RGBW reset interval to elapse. UDP keeps the existing 300 µs RGB and 80 µs RGBW allowances.

The following changes are relative to the single-strip RMT migration. Both ESP8266 binaries place the 178-byte FIFO feed function in instruction RAM and contain no NeoPixelBus UART symbols. GPIO3 DMA and software output still use the fork.

| Environment | Static RAM delta | Flash delta |
| --- | ---: | ---: |
| FULL ESP8266 | -8 | +60 |
| LIGHT ESP8266 | -8 | +76 |
| FULL Classic | 0 | 0 |

Temporary host tests matched 210 RGB and RGBW frames against the fork's UART encoder at 21 lengths from 1 to 2,048 LEDs. They also checked timer wrap, FIFO stalls, allocation failure and 75 driver selection and resize cases. The pixel comparison matched all 140,400 cases. GPIO2 timing and simultaneous UART0 reception under load still need verification on a board.

## ESP8266 bitbang migration

The software output uses one editable RGB or RGBW buffer. GPIO16 uses the RTC register. Both ESP8266 builds place the 251-byte pulse loop in instruction RAM. GPIO2 remains on UART1 and GPIO3 still uses the fork's I2S DMA driver.

The following changes are relative to the UART1 migration.

| Environment | Static RAM delta | Flash delta |
| --- | ---: | ---: |
| FULL ESP8266 | 0 | -444 |
| LIGHT ESP8266 | 0 | -380 |
| FULL Classic | 0 | 0 |

Temporary host tests checked 720 simulated RGB and RGBW frames at 80 and 160 MHz on nine GPIOs, including GPIO16. They checked bit order, cycle counter wrap, reset intervals of 300 µs for RGB and 80 µs for RGBW, interrupt handling and the four-attempt limit. Another 75 cases checked driver selection, resizing and readback. The firmware builds use 160 MHz. Actual pulse widths and Wi-Fi stability still need verification on a board.

## ESP8266 I2S and SLC DMA migration

GPIO3 uses the I2S data output, with three samples per bit and clock divisors of 17 and 4. Each transfer links two different idle loops through one encoded frame and its low reset interval. The firmware polls the SLC end-of-frame flag before reusing the encoded buffer. UART0 RX is unavailable on GPIO3 until the driver stops.

The following changes are relative to the bitbang migration. No NeoPixelBus symbols were present in the three linked firmware images. At the time of these builds, PlatformIO still declared the dependency for ESP8266.

| Environment | Static RAM delta | Flash delta |
| --- | ---: | ---: |
| FULL ESP8266 | -8 | -1200 |
| LIGHT ESP8266 | -8 | -1152 |
| FULL Classic | 0 | 0 |

For 300 LEDs the pixel buffer, encoded frame, reset and five SLC descriptors use 3,752 bytes for RGB or 4,884 bytes for RGBW. This includes the four idle descriptors stored in the strip header and excludes other metadata and allocator overhead. The extra descriptor costs 12 bytes and lets the hardware return to idle without a software interrupt.

Temporary host tests compared 420 frames at 42 lengths from 1 to 4,095 LEDs against the fork's encoder. All payloads matched. The new encoder kept the trailing guard word intact even on exact word boundaries. Simulated descriptor chains covered 4,092-byte boundaries, alternating idle loops, edits during transmission, allocation failures, timeouts and descriptor errors. Another 175 cases exercised driver selection, resizing and readback. Physical GPIO3 timing, SLC completion and UART0 RX restoration still require a board test.

## PlatformIO dependency removal

ESP8266 FULL and LIGHT now use the same dependency list as ESP32. All LED drivers are part of Luciferin. The measurements above predate the removal of the NeoPixelBus dependency.

### Firmware sizes after removing NeoPixelBus

These are the 22 firmware images built after moving the drivers into their subdirectories and before fixing status LED GPIO reuse. FULL C5 used 6.0.3 and the other images used 6.0.2. Sizes in bytes follow the PlatformIO section filters for each platform's ELF file. Static RAM excludes heap allocations.

Deltas compare these images with the seven 6.0.0 reference builds at the top of this file. A dash indicates a missing reference. Differences include any changes in build settings and embedded version data.

| Environment | Static RAM | RAM delta | Flash | Flash delta |
| --- | ---: | ---: | ---: | ---: |
| FULL ESP8266 | 38524 | -16 | 485484 | -1552 |
| FULL Classic | 63056 | -40 | 1454267 | -2762 |
| FULL S2 | 89904 | — | 1393921 | — |
| FULL S3 | 60844 | -48 | 1394918 | -2306 |
| FULL S31 | 70732 | — | 1740092 | — |
| FULL C3 | 50340 | — | 1484289 | — |
| FULL C5 | 65500 | — | 1721169 | — |
| FULL C6 | 58112 | -40 | 1680787 | -2656 |
| LIGHT ESP8266 | 34128 | -12 | 362828 | -1436 |
| LIGHT Classic | 41356 | — | 637519 | — |
| LIGHT S2 | 67968 | — | 645602 | — |
| LIGHT S3 | 39132 | — | 629575 | — |
| LIGHT S31 | 43296 | — | 671002 | — |
| LIGHT C3 | 29812 | -40 | 650151 | -2306 |
| LIGHT C5 | 35616 | — | 681816 | — |
| LIGHT C6 | 32500 | — | 653940 | — |
| FULL Classic 8 MB | 120456 | — | 2085251 | — |
| FULL S3 8 MB | 121692 | — | 2243178 | — |
| FULL S31 8 MB | 164276 | -40 | 3014014 | -2602 |
| FULL C3 8 MB | 99404 | — | 2394649 | — |
| FULL C5 8 MB | 124148 | — | 2628419 | — |
| FULL C6 8 MB | 152864 | — | 3060478 | — |

### Built-in LED GPIO reuse

A temporary host test simulated the ESP-IDF output reservation on GPIO27, GPIO47 and GPIO60. It used the Arduino peripheral manager's bus and tag functions and decoded both GPIO banks. Before the fix each pin sent only the boot frame. With the fix each pin sent six frames with one initialization. The sequence covered startup, connection, MQTT loss and recovery, then Wi-Fi loss and recovery. Each recovery sent 24 zero bits. The test also checked that a bus reassignment invalidated the status output tag.

On hardware, check that the status LED goes dark after connecting and again when MQTT reconnects. The main strip should continue to operate independently.

## Step 10 regression checks

The host runs used the working tree after the status LED fix, with `dff19ac8` as the pre-migration reference. Temporary C++17 harnesses ran the firmware algorithms with simulated peripherals, clocks and allocation failures. The tests counted submissions and decoded buffers in memory. They did not measure signal timing, Wi-Fi throughput or real heap fragmentation.

### Findings to reproduce

| Area | Stimulus | Observed result |
| --- | --- | --- |
| ESP32 DotStar reinitialization | Start 300 LEDs on DATA 16 and CLOCK 17. Resize to 150, select RMT on 16, then restore DotStar. | The first frame is correct. `DotStarLedDriver::releasePin` clears the Arduino bus but leaves the ESP-IDF reservations set. Both pins fail subsequent availability checks. |
| S3 LCD_CAM shutdown | Start two RGB segments of 150 LEDs. Force an outstanding transfer to time out and make both GDMA stop attempts fail. Switch to RGBW and set pixel 299 to (128, 255, 1) in mode 2, order 2. | `LedManager::cleanLEDs` returns early. The old three-byte layout remains accessible while the manager uses four-byte writes. The first guard byte after the 900-byte buffer changes from 0xA5 to 0x01. This required an injected persistent failure. |
| Fire on short strips | Use the normal Fire parameters (55, 120, 15). Force a spark at index 6 with 1 through 8 logical LEDs. | `EffectsManager::fire` writes beyond the heat array with 1–6 LEDs. This indexing was already present at the reference commit. |
| USB and UDP resize after allocation failure | Fail the first RMT buffer allocation on a change to 320 LEDs. Restore memory and submit 60 more frames of 320 LEDs on each transport. | Both paths remember the requested count despite initialization failure. Neither retries on the next 60 frames. A change to 321 restores output. The count-based initialization condition predates the migration. |

The DotStar problem affects normal reconfiguration. In an isolated test, resetting the two owned ESP32 GPIOs with `gpio_reset_pin` before clearing their Arduino registrations restored resize, RMT, DotStar and parallel output. Limiting the Fire spark index to the allocated range also preserved all guard bytes in a separate test. These experiments did not change firmware sources.

### Passing host checks

| Path | Coverage |
| --- | --- |
| RGB and RGBW | Existing color test plus 1,511,424 comparisons of ordered pixel bytes across modes 1–4, default order, all six RGB and 24 RGBW orders, six brightness levels, streaming white-balance bypass and one to four outputs |
| RMT | 1,920 encoding cases across DMA and three non-DMA profiles, 1–65,535 LEDs, exact block boundaries, low reset, snapshot isolation, retry, allocation and shutdown errors |
| RMT and ParlIO selection | 960 frames with one to four segments, unequal lengths, inactive lanes, editable buffer isolation, invalid pin and layout fallback, resize, allocation failures and teardown retries |
| Classic I2S and S3 LCD_CAM | 600 frames per encoder, three and four samples per bit respectively, DMA block edges, short lanes and 81 partial allocation failures |
| ESP8266 | 640 frames across 80 and 160 MHz simulations on GPIO2, 3, 4 and 16. Checked UART character encoding, I2S samples and SLC descriptor boundaries, software output retries, allocation errors and cleanup |
| DotStar | First transmission, full brightness byte, frame padding, bounds and clean-frame suppression for 14 lengths from 1 to 65,535 LEDs |
| Serial | 672 raw and grouped DPsoft cases with seven fragment sizes, malformed headers, invalid group maps, resynchronization and timing wrap |
| UDP | 609 completed frames with 607 shown and two expected drops. Checked reordering, duplicates, expiry, sequence wrap, source handover, pair budget, driver errors, LDR blanking and counter consistency |
| Effects | 26,880 effect calls on 7–455 LEDs, four 100-step transitions, interruption, clock wrap, black command and stream ownership |
| Status LED | Boot, off, Wi-Fi and MQTT loss and recovery on simulated GPIO27, 47 and 60, including loss of ownership |
| Networking | 960 pin/profile checks for RMII and SPI Ethernet, segment JSON round trips and Matter command mapping in 16 output configurations. The Matter tests exercised JSON, color, power and brightness changes with transport and persistence stubbed out |

### Firmware image audit

All 22 existing ELF files contained the expected strip drivers and no NeoPixelBus symbols. All six 8 MB builds included Matter. The RMT encoders, ESP32 status pulse loops and parallel completion callbacks were in IRAM. The ESP8266 UART feed and bitbang loops were in `.text1`.

The updated `LedPins::canDrive` signature was present in FULL C5, FULL S3, FULL S31 8 MB and FULL ESP8266. The other 18 files predated that change. Relative to the earlier table, those three ESP32 builds used unchanged static RAM and 126, 84 and 110 additional Flash bytes respectively. FULL ESP8266 used four more bytes each of static RAM and Flash. The build versions differ.

Physical LED behavior, radio and interrupt load, Matter commissioning, Ethernet traffic and sustained switching on the boards remain hardware checks.

## Repeating the host checks

Build and run the test from the project root using a C++17 compiler with assertions enabled.

```sh
c++ -std=c++17 -Iinclude src/LedColor.cpp test/led_color.cpp -o led_color_test
./led_color_test
```

The test compares both rainbow sequences and a 100-step transition against reference fingerprints. It also checks the six RGB orders, 24 RGBW orders, default order, pixel boundaries and white subtraction. Effects read the ordered bytes from the editable frame.
