# Open source firmware for the Qualcomm QCA9377 Wi-Fi chip (ath10k, SDIO)

A free firmware, written from scratch, for the **Qualcomm Atheros QCA9377** (hw1.1, 802.11ac, one antenna, Wi-Fi + Bluetooth), used with Linux's unmodified `ath10k_sdio` driver. We found no other open one for a chip that
`ath10k` supports. About 60 KB instead of the 604 KB of the closed `firmware-sdio-5.bin`.

It connects to WPA2 networks on 2.4 and 5 GHz and is used in Android 17 (LineageOS 24, Linux 7.3) on a Samsung Galaxy Tab A 10.1 (2016), SM-T585.

> **Early work.** Good for looking into the chip and for joining in, not yet for daily use. See what is missing below.

## State

| | |
|---|---|
| Search | works, also while connected without losing it; asks where the law allows it, also with a made up address (the closed firmware `SM-T580-T580XXS5CTK1-qwlan30` offers that only for searches during sleep, seen with `iw phy`); load and noise of each channel (`iw survey dump`) |
| Connect, WPA2 (CCMP) | works; encryption in hardware, both directions |
| WPA3 (SAE) and protected management frames (802.11w, PMF) | work, tried with an access point that allows nothing else (hostapd 2.12, both ways of deriving the password element): 42 Mbit/s in 20 MHz against 43 with WPA2, no lost ping, also while the group key changes every 5 seconds. Forged frames that end the connection are ignored |
| U-APSD (WMM power save), as a client and for clients of the hotspot | works, tried with Linux and an Intel card on the other side: nothing lost, waiting times like the original's or shorter |
| 2.4 GHz: 802.11b/g/n, bundles (A-MPDU) in both directions | works. Receiving with 20 and 40 MHz, sending with 20, as the closed firmware does |
| 5 GHz: 802.11a/n/ac | works, up to 80 MHz and 802.11ac in both directions (433 Mbit/s on the air) |
| TCP on 5 GHz, 80 MHz, in turns, the computer on 2.4 GHz | to the tablet 101 to 104 Mbit/s, from it 98 (closed firmware: 104 to 110, 98 to 101). More does not fit through the tablet's SDIO bus: UDP 119 (117) |
| the same on 26 December, from the tablet, three turns each | 98.7, 102.3 and 103.9 Mbit/s (closed firmware: 99.3, 100.1 and 105.2) |
| **the same with two packets in one message to the host** (28 December), four rounds in turns, the router changed its channel in the last one | to the tablet 109, 101, 98.7 and 75 Mbit/s (closed firmware: 112, 96.6, 98.7 and 45; without it 101, 97, 99.7 and 73), from it 69, 99, 94 and 90 (90, 99, 95 and 98) |
| the same on 28 December, with the whole chip asleep whenever nothing goes on, two turns | to the tablet 101, from it 89.5 and 93 Mbit/s; the version before without this sleep 97 and 103, 86 and 92 (closed firmware: 46 to 114, 95 to 101) |
| As an access point on 5 GHz, 80 MHz, a phone next to it, six turns each (27 December) | UDP to the phone 77 to 121 Mbit/s, on average 103 (closed firmware: 75 to 115, 99), nothing lost. **TCP is slower**: to the phone 93 to 99 Mbit/s (99 to 101), from it 96 to 99 (104 to 112). See [`HARDWARE.md`](HARDWARE.md#receiving-at-full-speed) for what was tried |
| the computer on the same channel, so that everything is on the air twice | to the tablet 74 to 77 Mbit/s (closed firmware: 43 to 48), from it 86 to 99 (99 to 103) |
| far from the router (weak signal) | from the tablet 81 to 84 Mbit/s (74), to it 46 to 53 (30) |
| TCP on 2.4 GHz, far from the router, three rounds in turns; it varies a lot | to the tablet 34 to 100 Mbit/s, on average 61 (closed firmware: 3 to 90, 36), from it 27 to 38, 31 (1 to 29, 17) |
| **Access point** (hotspot), WPA2 and open | works on 2.4 and 5 GHz with 20 and 40 MHz: beacons, answers to searches, clients that sleep, frames for everybody, up to 17 clients (tried with one); see [below](#hotspot) |
| Connected and a hotspot at once (repeater) | works on the same channel. Tried on 2.4 GHz: a phone reaches router and internet through the tablet; the hotspot does not notice it when the tablet searches or connects again |
| TCP as an access point, a phone next to it | 2.4 GHz, 20 MHz: 50 Mbit/s to the phone, 41 from it (closed firmware: 50 and 39); 5 GHz, 40 MHz: 80 and 89; 80 MHz, 802.11ac: 79 and 82 |
| Channels 12 and 13 | work, with the region from the chip's board data. Hotspot on channel 13, a phone next to it: 43 Mbit/s to the phone, 35 from it |
| Changing the channel of a hotspot (CSA) | works: 5500 to 5180 MHz in 0.4 s |
| Hotspot on channels with radar (DFS) | with a changed driver: listens for 60 s first, leaves the channel when there is a radar. Tested with artificial series of pulses, not with a real radar |
| Distance to an access point (802.11mc, FTM, RTT) | with a changed driver, `iw dev wlan0 measurement ftm_request`: 40 of 40 answered, standard deviation 0.6 m, tried side by side |
| Wi-Fi Aware (NAN), discovery without a cluster (USD) | works with wpa_supplicant 2.12 on both sides: a computer finds a service of the tablet, data go both ways |
| **Monitor mode** (packet capture, sniffer) | works with Linux's unmodified driver, on both bands, with up to 80 MHz; see [below](#monitor-mode) |
| **Bluetooth at the same time** | one antenna for both. While the tablet sends at full speed on 2.4 GHz, Bluetooth connects as fast and answers as evenly as with the vendor's firmware, and Wi-Fi keeps 14 to 24 Mbit/s instead of 2 to 4. On 5 GHz they do not disturb each other. Not tested with sound |
| **Wi-Fi Direct** (P2P) | found by others and finds them, agrees with a phone on a group (WPS); as its host 40 and 38 Mbit/s on 2.4 GHz with a phone, while connected to the router on the same channel. Without power saving for the group (NoA) |
| **Direct links** (TDLS) | two devices of the same network talk without the detour through the access point: with a phone 97 to 101 Mbit/s to the tablet instead of 53 to 76, and as fast as before (45 to 56) in the other direction. Ended when the partner does not answer any more |
| Staying connected | one hour in a WPA2 network on 5 GHz: 361 of 361 checks connected, 1802 of 1805 pings (version of 26 December, before the next line) |
| **Traffic classes** (WMM: voice, video, normal, background) | works, each with its own bundles. Pings of all four classes while the tablet sends with TCP at full speed: voice 14 ms, video 15, normal 15, background 21, at most 32 (closed firmware: 15, 15, 18, 21, at most 34). TCP meanwhile 87 to 98 Mbit/s (97 to 105) |
| Roaming | between the two bands of a router, 8 of 8 times, up to 0.4 s without connection; Android decides when |
| **Frame injection** | works, needs a small patch for the driver; see [below](#monitor-mode) |
| Ping, average of 100 | 1.9 ms on 2.4 GHz, 2.0 on 5 GHz (closed firmware: 3.4 and 4.0) |
| Lost pings next to a busy access point | none in the last 300 (closed firmware: none) |
| Rates | chosen by what is acknowledged |
| Power saving | the processor rests when there is nothing to do; with a connection the whole chip sleeps between the beacons, about 10 times per second; the radio 84 to 97 % of the time when idle; without a network 99.9 % |
| Battery, tablet with the screen on but dark, in turns | **idle the same as the closed firmware** (144 to 148 mA for the whole tablet against 148 to 156): between two beacons the whole chip sleeps, with MAC and radio switched off, see [`HARDWARE.md`](HARDWARE.md#resting-and-sleeping). At 20 Mbit/s 8 mA more in both directions (281 against 273, 285 against 277), measured before that |
| Frames in one go | after a pause everything goes at once; while they keep coming, frames for the host wait up to 2.5 ms and frames to be sent up to 2 ms for others (voice does not). At 20 Mbit/s that means 2600 instead of 8800 interrupts per second for the tablet, and 500 instead of 1500 transmissions |
| Tablet asleep (WoWLAN) | stays connected. The firmware answers questions for its addresses (ARP, IPv6) and new group keys by itself, and wakes it for frames that are only for it, or when the connection ends |
| Scheduled searches (Android: PNO) | the firmware looks for known networks by itself, also while the tablet sleeps, and wakes it when one is there |
| Access point gone | noticed after 2 s without a beacon |
| Crash or standstill | exceptions and a watchdog (10 s) reach the driver, with registers for the log; it starts the firmware again, connected after some 7 s |
| Transmit power | from the calibration of the chip, within the limit the host gives. Without a limit it does not send. **Better than the closed firmware's:** the output stage for 5 GHz distorts fast rates on some channels, so the right power for each is learned while sending. With 20 MHz on channel 36 46 instead of 33 Mbit/s, see [`HARDWARE.md`](HARDWARE.md#transmit-power) |

**Missing:** WDS (4-address frames). The calibration of the transmitter is not done either, but the values of the closed firmware make no difference that can be measured.

## Devices with this chip

QCA9377 over **SDIO**: Samsung Galaxy Tab A 10.1 2016 (SM-T580, SM-T585), boards with Silex SX-SDMAC, some i.MX and Rockchip boards. Tested only on the SM-T585. The QCA9377 on **PCIe** and USB cards (laptops: DW1810, DW1820, Killer) is
the same chip with another way to the host, which would have to be written. QCA6174, QCA9880 and other `ath10k` chips have a similar MAC: [`HARDWARE.md`](HARDWARE.md) may help there, the firmware will not run.

## Security

Anybody nearby can send frames to a Wi-Fi chip. `test/fuzz.sh` runs the firmware's own code on a PC, with functions instead of the hardware and with address checks: random frames in every state of a connection (station and access point, with and without keys, awake and asleep) and messages of the host. 27 December 2026: 1.8 million inputs without a find (26 December: 3.8 million), after these corrections:

- too short frames and beacons were compared before their length was checked; what was read then was left over from the frame before
- the number that recognizes repeated frames was noted before the encryption was checked: a forged frame could make the firmware throw a genuine one away
- commands of the host that are shorter than they should be are refused

The firmware never writes keys into the log of the host. Not covered: the code that talks to the hardware (`receive.c`, `transmit.c`, `radio.c`), and the ROM of the chip.

## Build and use

You need the closed file of your device. The build takes one thing from it that is not in this repository: tables with settings for this revision of the chip. The small program that reads the calibration out of the chip is open now, too (`fw/otp.c`; `OTP=original` keeps the closed one). Unlike the original it never writes the chip's one-time memory.

```sh
nix-build toolchain.nix -o out/toolchain        # GCC and binutils for Xtensa, or your own with CROSS=prefix, see fw/build.sh
scripts/firmware path/to/firmware-sdio-5.bin
```

The result is `out/firmware-sdio-5.bin`. Put it in place of the original, in `/lib/firmware/ath10k/QCA9377/hw1.0/` or `/vendor/firmware/ath10k/QCA9377/hw1.0/`, and load `ath10k_sdio` again. Everything is loaded into the RAM of the chip at each start, nothing
is written permanently, and there is no signature check: with the original file back everything is as before.

## Hotspot

Android's or hostapd's ordinary hotspot works with the unmodified driver. On Android from the command line, on 2437 MHz, or on 5 GHz with up to 40 MHz:

```sh
cmd wifi start-softap myname wpa2 mypassword -f 2437
cmd wifi start-softap myname wpa2 mypassword -b 5 -w 40
```

Channels with radar (5260 to 5720 MHz), distances (RTT, 802.11mc) and channels of 5 or 10 MHz (only sending is tested) work with a changed driver, Wi-Fi Aware (NAN) in a synchronized cluster needs one too: see [`HARDWARE.md`](HARDWARE.md). Radar detection is not certified and off by default: check the law of your country.

**A fault in Linux can stop the whole tablet.** The driver for the SDIO controller (`dw_mmc`) sometimes keeps back the last bytes of a transfer, depending on where the buffer lies in memory; then an interrupt comes 125,000 times a second and the
kernel gives up after 45 s. It has nothing to do with the firmware, but so far we have only seen it with ours, as a hotspot: once every one or two starts on 5200 MHz. `kmod/piofix.c` corrects it in a running kernel; the correction for Linux itself is [here](https://github.com/alessandro-fontana/linux-exynos7870/pulls).

`t/ap.sh` starts one without Android's settings, with any line of hostapd's own, for example with protected management frames required: `ap.sh start 5180 wlan0 ieee80211w=2 'ht_capab=[HT40+][SHORT-GI-40]'`.

Beside a connection, on its channel: `iw dev wlan0 interface add wlan1 type __ap`, another address for it (`ip link set wlan1 address ...`), then `ap.sh start 2422 wlan1`. For the way to the internet Linux has to forward (`iptables -t nat ... MASQUERADE`).

Tried for five minutes on 5180 MHz with 40 MHz and protected management frames, with a phone (Galaxy Note 4) beside the tablet: always connected, 190 of 190 pings, 83 to 93 Mbit/s to the tablet and 77 to 81 to the phone. Longer runs and several clients at once are untested.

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
- The unmodified Linux driver does not pass on the data rate, so the capture always says the slowest one. With [this patch](https://github.com/alessandro-fontana/linux-exynos7870/pull/4) it shows the real one: 802.11b/g/a, HT, VHT.
- The driver clears the "protected" bit of encrypted frames. The firmware uses a way around it that restores frames with CCMP, a traffic class and key 0 exactly, that is nearly all encrypted data from and to a single station.
  Other encrypted ones, mostly to all stations, are complete but look as if they were not encrypted.
- Frames above 1700 bytes are cut off, those with a wrong checksum are left out.

**Frame injection** (sending frames of your own through the monitor interface, e.g. with Scapy) works too, but only with [the same patch](https://github.com/alessandro-fontana/linux-exynos7870/pull/4): the unmodified driver refuses
such frames before they reach the chip. `t/inject.c` is an example: it announces a network that does not exist, and other devices list it. All of them go out at the slowest rate of the band, whatever the radiotap header asks for.
Only on channels where the rules of the country allow to start sending, which Linux checks. Use it only on networks that are yours.

## How it works

The chip has an Xtensa processor with 500 KB of ROM that contains much of the code for the radio. We call it for setting up registers, tuning and power; the rest is here:

| File | |
|---|---|
| `fw/mbox.c`, `htc.c`, `wmi.c`, `htt.c` | the host: mailboxes, services, commands, data frames |
| `fw/station.c` | networks, keys, the queue, bundles, choice of the rate |
| `fw/transmit.c`, `receive.c`, `keys.c` | descriptors for the hardware |
| `fw/tables.c` | settings of the radio, from the closed firmware of your device |
| `fw/ap.c` | access point: beacons, answers to searches |
| `fw/power.c`, `rest.c`, `keep.c` | sleeping between beacons, noticing that the access point is gone; interrupts, timer, sleep of the whole chip; the registers that MAC and radio lose meanwhile |
| `fw/offset.c` | constant voltage of the receiver |
| `fw/radio.c`, `bluetooth.c` | channel, calibration, noise floor, immunity against interference, power, the line to Bluetooth |
| `fw/scan.c` | searching |
| `fw/otp.c`, `calibrate.c` | the program that runs before: calibration of this chip from its one-time memory |
| `fw/ccmp.c` | encryption in software, for what the hardware does not do |

**[`HARDWARE.md`](HARDWARE.md) describes the chip**: memory, mailboxes, descriptors, registers, encryption, traps. There is no public data sheet.

## Tools for looking into the chip

They need a rooted Android device with `adb`; `wifi.sh` explains the ways to the chip. `kmod/` has `piofix.c` (see [hotspot](#hotspot)) and a small kernel module that gives a program direct access to it (GPL-2.0, everything else is MIT).

| | |
|---|---|
| `wifi.sh wl try "win ADDRESS WORDS"` | read registers and memory while Linux uses the chip |
| `scripts/speed`, `rates`, `bundles`, `watch`, `notes`, `crash` | data rate, counters, events and crashes of the running firmware |
| `scripts/better`, `live`, `compare` | does another register value receive better? Measured in turns, because the air changes by the minute |
| `scripts/ask`, `tune`, `listen`, `meter`, `busy`, `bursts` | the radio without a driver: `lab/`, `t/radio.c` |
| `scripts/heard`, `t/overhear.sh` | monitor mode: what is in a capture |
| `scripts/tweak.py` | sends with a certain rate and changed descriptors, see "Not understood yet" in `HARDWARE.md` |
| `scripts/image.py`, `dis.py`, `tables.py` | firmware containers, an Xtensa disassembler, the vendor's register tables |
| `test/run.sh` | tests on the PC: encryption against OpenSSL, checksums, two packets in one message, the order of frames with losses |
| `test/fuzz.sh` | random frames and messages against the firmware's code on the PC, see [Security](#security) |

## The laws of radio

This software controls a transmitter. It obeys the limits for channel and power that Linux gives it for your country, and does not send on channels where that is not allowed. If you change that, you are responsible for it.

## How it was made

By observing: registers read and recorded while the closed firmware runs, experiments, and descriptions of what functions do, from which new code was written. No code of the vendor is in this repository. The host's side is documented by `ath10k`, the MAC by
`ath9k` (both ISC). Most of it was written by an AI (Claude) at the request of and tested on the tablet of [ElDavoo](https://github.com/ElDavoo).

## See also

- [open-ath9k-htc-firmware](https://github.com/qca/open-ath9k-htc-firmware): Qualcomm's own open firmware for AR9271 and AR7010
- [open-exynos-gnss](https://github.com/ElDavoo/open-exynos-gnss), [open-exynos-gnss-firmware](https://github.com/ElDavoo/open-exynos-gnss-firmware), [open-exynos-mfc](https://github.com/ElDavoo/open-exynos-mfc): the other open firmwares for this tablet

MIT licence, see [`LICENSE`](LICENSE); `fw/bluetooth.c` follows a file of `ath9k` and keeps its ISC notice.
