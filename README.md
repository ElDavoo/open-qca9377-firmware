# Open source firmware for the Qualcomm QCA9377 Wi-Fi chip (ath10k, SDIO)

A free firmware, written from scratch, for the **Qualcomm Atheros QCA9377** (hw1.1, 802.11ac, one antenna, Wi-Fi + Bluetooth), used with Linux's unmodified `ath10k_sdio` driver. We found no other open one for a chip that
`ath10k` supports. About 60 KB instead of the 604 KB of the closed `firmware-sdio-5.bin`.

It connects to WPA2 networks on 2.4 and 5 GHz and is used in Android 17 (LineageOS 24, Linux 7.3) on a Samsung Galaxy Tab A 10.1 (2016), SM-T585.

> **Early work.** Good for looking into the chip and for joining in, not yet for daily use. See what is missing below.

## State

| | |
|---|---|
| Search | works, also while connected without losing it; asks where the law allows it, also with a made up address; load and noise of each channel (`iw survey dump`) |
| Connect, WPA2 (CCMP) | works; encryption in hardware, both directions |
| 2.4 GHz: 802.11b/g/n, bundles (A-MPDU) in both directions | works. Receiving with 20 and 40 MHz, sending with 20, as the closed firmware does |
| 5 GHz: 802.11a/n/ac | works. Receiving with up to 80 MHz (802.11ac, 433 Mbit/s on the air), sending with up to 40 MHz (802.11n, 150 Mbit/s) |
| TCP on 5 GHz, 80 MHz, three rounds in turns | to the tablet 87 to 94 Mbit/s (closed firmware: 50, 50, 114), from it 61 to 70 (98 to 101) |
| TCP on 2.4 GHz, far from the router, three rounds in turns; it varies a lot | to the tablet 34 to 100 Mbit/s, on average 61 (closed firmware: 3 to 90, 36), from it 27 to 38, 31 (1 to 29, 17) |
| **Monitor mode** (packet capture, sniffer) | works with Linux's unmodified driver, on both bands, with up to 80 MHz; see [below](#monitor-mode) |
| Ping, average of 100 | 1.9 ms on 2.4 GHz, 2.0 on 5 GHz (closed firmware: 3.4 and 4.0) |
| Lost pings next to a busy access point | none in the last 300 (closed firmware: none) |
| Rates | chosen by what is acknowledged |
| Power saving | the processor rests when there is nothing to do; with a connection the radio sleeps between the beacons, 84 to 92 % of the time when idle |
| Access point gone | noticed after 2 s without a beacon |
| Crash or standstill | exceptions and a watchdog (10 s) reach the driver, with registers for the log; it starts the firmware again, connected after some 7 s |
| Transmit power | from the calibration of the chip, within the limit the host gives. Without a limit it does not send |

**Missing:** sending with 80 MHz and the rates of 802.11ac (tried, nobody answers: see `HARDWARE.md`, "Not understood yet"); WPA3 and protected management frames are untested; access point, sending own frames in monitor mode (injection), roaming, Wi-Fi Direct, TDLS, wake on WLAN; calibration of the transmitter for the fastest rates; sharing the antenna with Bluetooth under load.

## Devices with this chip

QCA9377 over **SDIO**: Samsung Galaxy Tab A 10.1 2016 (SM-T580, SM-T585), boards with Silex SX-SDMAC, some i.MX and Rockchip boards. Tested only on the SM-T585. The QCA9377 on **PCIe** and USB cards (laptops: DW1810, DW1820, Killer) is
the same chip with another way to the host, which would have to be written. QCA6174, QCA9880 and other `ath10k` chips have a similar MAC: [`HARDWARE.md`](HARDWARE.md) may help there, the firmware will not run.

## Build and use

You need the closed file of your device. The build takes two things from it that are not in this repository: tables with settings for this revision of the chip, and the small program that reads the calibration out of the chip, which is not replaced yet.

```sh
nix-build toolchain.nix -o out/toolchain        # GCC and binutils for Xtensa, or your own with CROSS=prefix, see fw/build.sh
scripts/firmware path/to/firmware-sdio-5.bin
```

The result is `out/firmware-sdio-5.bin`. Put it in place of the original, in `/lib/firmware/ath10k/QCA9377/hw1.0/` or `/vendor/firmware/ath10k/QCA9377/hw1.0/`, and load `ath10k_sdio` again. Everything is loaded into the RAM of the chip at each start, nothing
is written permanently, and there is no signature check: with the original file back everything is as before.

## Monitor mode

```sh
ip link set wlan0 down
iw phy phy0 interface add mon0 type monitor
ip link set mon0 up
iw dev mon0 set freq 5560 80 5530        # or: 2437 HT20
tcpdump -i mon0 -w heard.pcap            # Wireshark, Kismet... ; scripts/heard counts what is in it
```

Everything the chip can decode arrives: management, RTS, CTS, acknowledgements, reports for beamforming, data of others, with signal strength. The limits:

- One antenna: frames with two streams, which most laptops and phones send at close range, cannot be received. Nobody can change that.
- The Linux driver does not pass on the data rate, so the capture always says the slowest one.
- The driver clears the "protected" bit of encrypted frames. The firmware uses a way around it that restores frames with CCMP, a traffic class and key 0 exactly, that is nearly all encrypted data from and to a single station.
  Other encrypted ones, mostly to all stations, are complete but look as if they were not encrypted.
- Frames above 1700 bytes are cut off, those with a wrong checksum are left out.

## How it works

The chip has an Xtensa processor with 500 KB of ROM that contains much of the code for the radio. We call it for setting up registers, tuning and power; the rest is here:

| File | |
|---|---|
| `fw/mbox.c`, `htc.c`, `wmi.c`, `htt.c` | the host: mailboxes, services, commands, data frames |
| `fw/station.c` | networks, keys, the queue, bundles, choice of the rate |
| `fw/transmit.c`, `receive.c`, `keys.c` | descriptors for the hardware |
| `fw/tables.c` | settings of the radio, from the closed firmware of your device |
| `fw/power.c`, `rest.c` | sleeping between beacons, noticing that the access point is gone; interrupts and timer |
| `fw/offset.c` | constant voltage of the receiver |
| `fw/radio.c`, `bluetooth.c` | channel, calibration, noise floor, immunity against interference, power, the line to Bluetooth |
| `fw/scan.c` | searching |
| `fw/ccmp.c` | encryption in software, for what the hardware does not do |

**[`HARDWARE.md`](HARDWARE.md) describes the chip**: memory, mailboxes, descriptors, registers, encryption, traps. There is no public data sheet.

## Tools for looking into the chip

They need a rooted Android device with `adb`; `wifi.sh` explains the ways to the chip. `kmod/` is a small kernel module that gives a program direct access to it (GPL-2.0, everything else is MIT).

| | |
|---|---|
| `wifi.sh wl try "win ADDRESS WORDS"` | read registers and memory while Linux uses the chip |
| `scripts/speed`, `rates`, `bundles`, `watch`, `notes`, `crash` | data rate, counters, events and crashes of the running firmware |
| `scripts/better`, `live`, `compare` | does another register value receive better? Measured in turns, because the air changes by the minute |
| `scripts/ask`, `tune`, `listen`, `meter`, `busy`, `bursts` | the radio without a driver: `lab/`, `t/radio.c` |
| `scripts/heard`, `t/overhear.sh` | monitor mode: what is in a capture |
| `scripts/tweak.py` | sends with a certain rate and changed descriptors, see "Not understood yet" in `HARDWARE.md` |
| `scripts/image.py`, `dis.py`, `tables.py` | firmware containers, an Xtensa disassembler, the vendor's register tables |
| `test/run.sh` | tests on the PC: encryption against OpenSSL, checksums |

## The laws of radio

This software controls a transmitter. It obeys the limits for channel and power that Linux gives it for your country, and does not send on channels where that is not allowed. If you change that, you are responsible for it.

## How it was made

By observing: registers read and recorded while the closed firmware runs, experiments, and descriptions of what functions do, from which new code was written. No code of the vendor is in this repository. The host's side is documented by `ath10k`, the MAC by
`ath9k` (both ISC). Most of it was written by an AI (Claude) at the request of and tested on the tablet of [ElDavoo](https://github.com/ElDavoo).

## See also

- [open-ath9k-htc-firmware](https://github.com/qca/open-ath9k-htc-firmware): Qualcomm's own open firmware for AR9271 and AR7010
- [open-exynos-gnss](https://github.com/ElDavoo/open-exynos-gnss), [open-exynos-gnss-firmware](https://github.com/ElDavoo/open-exynos-gnss-firmware), [open-exynos-mfc](https://github.com/ElDavoo/open-exynos-mfc): the other open firmwares for this tablet

MIT licence, see [`LICENSE`](LICENSE); `fw/bluetooth.c` follows a file of `ath9k` and keeps its ISC notice.
