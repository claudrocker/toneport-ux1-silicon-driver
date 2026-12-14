# TonePort UX1 configuration descriptor capture

`ux1-config-descriptor.bin` is the raw configuration descriptor of a physical TonePort UX1. The expected device profile in `src/ux1_profile.c` is based on it.

## Provenance

| Field            | Value                                                  |
|------------------|--------------------------------------------------------|
| Capture date     | 2026-12-13                                             |
| Captured with    | `build/ux1-discover --save fixtures/ux1-config-descriptor.bin` |
| Capture method   | IOKit cached descriptor (`GetConfigurationDescriptorPtr`); no request sent to the device |
| Host             | MacBook Air M1, arm64                                  |
| macOS            | 15.6.1 (24G90)                                         |
| Connection       | Through a Belkin USB-C Multimedia Hub (no hub-free option on this host) |
| Device           | Line 6 / TonePort UX1, VID `0x0e41`, PID `0x4141`, bcdDevice 0.01, class 255, full-speed |
| Size             | 124 bytes (`wTotalLength` = 0x007c)                    |

## Hex dump (`xxd fixtures/ux1-config-descriptor.bin`)

```
00000000: 0902 7c00 0101 00a0 f909 0400 0002 ff00  ..|.............
00000010: 0000 0705 0101 0000 0107 0582 0100 0001  ................
00000020: 0904 0001 02ff 0000 0007 0501 01c0 0001  ................
00000030: 0705 8201 c800 0109 0400 0202 ff00 0000  ................
00000040: 0705 0101 b400 0107 0582 01bc 0001 0904  ................
00000050: 0003 02ff 0000 0007 0501 0120 0101 0705  ........... ....
00000060: 8201 2c01 0109 0400 0402 ff00 0000 0705  ..,.............
00000070: 0101 0e01 0107 0582 011a 0101            ............
```

## Decoded

- Configuration: 1 interface, bConfigurationValue 1, bmAttributes 0xa0 (bus-powered, remote wakeup), bMaxPower 0xf9 (498 mA).
- Interface 0, class 255, alternate settings 0–4. Each has 2 isochronous endpoints (sync type none) with bInterval 1:

| alt | EP 0x01 OUT | EP 0x82 IN |
|-----|-------------|------------|
| 0   | 0           | 0          |
| 1   | 192         | 200        |
| 2   | 180         | 188        |
| 3   | 288         | 300        |
| 4   | 270         | 282        |
